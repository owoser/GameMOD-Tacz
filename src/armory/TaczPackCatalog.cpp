#include "armory/TaczPackCatalog.h"
#include "armory/PackJson.h"
#include "core/Logger.h"

#include "ll/api/data/Version.h"
#include "ll/api/mod/ModManagerRegistry.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace gamemod_tacz::TaczPackCatalog {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using TagMap = std::map<std::string, std::vector<std::string>, std::less<>>;
using Documents = std::map<std::string, Json, std::less<>>;
using Paths = std::map<std::string, fs::path, std::less<>>;
constexpr std::size_t kMaxFiles = 8192;
constexpr std::uintmax_t kMaxFileBytes = 2 * 1024 * 1024;
constexpr std::uintmax_t kMaxTotalBytes = 64 * 1024 * 1024;
constexpr std::size_t kMaxTagDepth = 64;
constexpr std::size_t kMaxTagEntries = 4096;

std::string genericUtf8(fs::path const& path) {
    auto const u8 = path.generic_u8string();
    return {reinterpret_cast<char const*>(u8.data()), u8.size()};
}

bool idChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

std::optional<AttachmentSlot> indexedSlot(std::string_view type, bool allowUppercase = false) {
    for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const slot = static_cast<AttachmentSlot>(i);
        if (type == toSlotName(slot) || (allowUppercase && type == toNbtKey(slot).substr(10))) return slot;
    }
    return std::nullopt;
}

std::string allowRoot(std::string_view gunId) {
    auto const colon = gunId.find(':');
    return std::string(gunId.substr(0, colon + 1)) + "allow_attachments/" + std::string(gunId.substr(colon + 1));
}

std::optional<std::string> ordinaryTag(std::string_view value) {
    if (!value.starts_with('#')) return std::nullopt;
    auto id = normalizeId(value.substr(1));
    if (id && std::string_view(*id).substr(id->find(':') + 1).starts_with("allow_attachments/")) return std::nullopt;
    return id;
}

bool containsExpanded(std::vector<std::string> const& entries, std::string_view wanted, TagMap const& tags) {
    std::set<std::string, std::less<>> visited;
    std::size_t examined = 0;
    bool matched = false;
    auto walk = [&](auto const& self, std::vector<std::string> const& values, std::size_t depth) -> bool {
        if (depth > kMaxTagDepth) return false;
        for (auto const& value : values) {
            if (++examined > kMaxTagEntries) return false;
            if (!value.starts_with('#')) {
                auto const id = normalizeId(value);
                matched |= id && *id == wanted;
            } else if (auto tag = ordinaryTag(value); tag && visited.insert(*tag).second) {
                if (auto const found = tags.find(*tag); found != tags.end() && !self(self, found->second, depth + 1)) {
                    return false;
                }
            }
        }
        return true;
    };
    return walk(walk, entries, 0) && matched;
}

Json readDocument(fs::path const& path, std::uintmax_t& totalBytes) {
    auto const size = fs::file_size(path);
    if (size > kMaxFileBytes || totalBytes > kMaxTotalBytes - size) {
        throw std::runtime_error("文件或数据包超过读取上限：" + genericUtf8(path));
    }
    totalBytes += size;
    std::ifstream input(path, std::ios::binary);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!input || !input.read(text.data(), static_cast<std::streamsize>(text.size())) || input.peek() != EOF) {
        throw std::runtime_error("无法完整读取枪包文件：" + genericUtf8(path));
    }
    auto doc = pack_detail::PackJsonReader::parse(text);
    if (!doc) {
        throw std::runtime_error("枪包 JSON 无法验证（语法、嵌套深度或同名键值冲突）：" + genericUtf8(path));
    }
    return std::move(*doc);
}

std::string literalField(Json const& object, char const* key) {
    auto const field = object.find(key);
    return field != object.end() && field->is_string() ? field->get<std::string>() : std::string{};
}

std::optional<int> integerValue(Json const& value, int min, int max) {
    if (value.is_number_unsigned()) {
        if (min < 0) min = 0;
        auto const v = value.get<std::uint64_t>();
        if (v >= static_cast<std::uint64_t>(min) && v <= static_cast<std::uint64_t>(max)) return static_cast<int>(v);
    } else if (value.is_number_integer()) {
        auto const v = value.get<std::int64_t>();
        if (v >= min && v <= max) return static_cast<int>(v);
    }
    return std::nullopt;
}

std::optional<int> integerField(Json const& object, char const* key, int fallback, int min, int max) {
    auto const field = object.find(key);
    return field == object.end() || field->is_null() ? std::optional{fallback} : integerValue(*field, min, max);
}

std::optional<std::vector<std::string>> stringList(Json const& value, bool allowNull = false) {
    if (!value.is_array() || value.size() > kMaxTagEntries) return std::nullopt;
    std::vector<std::string> out;
    for (auto const& entry : value) {
        if (entry.is_null() && allowNull) continue;
        if (!entry.is_string()) return std::nullopt;
        out.push_back(entry.get<std::string>());
    }
    return out;
}

struct Signature {
    fs::path path;
    std::uintmax_t size;
    fs::file_time_type mtime;
    bool operator==(Signature const&) const = default;
};

struct Source {
    std::vector<Signature> fingerprints;
    std::map<std::string, Paths, std::less<>> resources;
    std::vector<fs::path> metadata;
    std::set<fs::path> languageFiles;
    std::map<fs::path, fs::path> localizedRoots;
};

Source discover(fs::path const& root) {
    static constexpr std::string_view directories[] = {
        "index/guns", "data/guns", "index/attachments", "data/attachments", "index/ammo",
        "index/slot_adapters", "data/slot_adapters", "tacz_tags/attachments"
    };
    Source source;
    auto addFile = [&](fs::path const& file) {
        if (source.fingerprints.size() >= kMaxFiles) throw std::runtime_error("枪包索引文件过多");
        if (fs::is_symlink(file)) throw std::runtime_error("无法验证链接的枪包文件：" + genericUtf8(file));
        source.fingerprints.push_back({file, fs::file_size(file), fs::last_write_time(file)});
    };
    for (auto const& entry : fs::directory_iterator(root)) {
        auto const pack = entry.path();
        auto const extension = detail::toAsciiLower(genericUtf8(pack.extension()));
        if (entry.is_regular_file() && extension == ".zip") {
            throw std::runtime_error("不能验证 ZIP 枪包 " + genericUtf8(pack.filename())
                + " 的生效资源；请使用 TaCZ 支持的解压目录，移除同一 ZIP 后重启双方模组");
        }
        if (!entry.is_directory()) continue;
        auto const metadata = pack / "gunpack.meta.json";
        if (!fs::is_regular_file(metadata)) continue;
        if (entry.is_symlink()) throw std::runtime_error("无法验证链接的枪包目录：" + genericUtf8(pack));
        addFile(metadata);
        source.metadata.push_back(metadata);
        auto const assets = pack / "assets";
        if (fs::is_directory(assets) && !fs::is_symlink(assets)) for (auto const& ns : fs::directory_iterator(assets)) {
            auto const folder = ns.path() / "lang";
            if (!ns.is_directory() || ns.is_symlink() || !fs::is_directory(folder) || fs::is_symlink(folder)) continue;
            for (auto const* locale : {"zh_cn.json", "en_us.json"}) {
                auto const file = folder / locale;
                if (!fs::is_regular_file(file) || fs::is_symlink(file)) continue;
                addFile(file);
                source.languageFiles.insert(file);
            }
        }
        auto const data = pack / "data";
        if (!fs::is_directory(data)) continue;
        if (fs::is_symlink(data)) throw std::runtime_error("无法验证链接的枪包数据目录：" + genericUtf8(data));
        for (auto const& ns : fs::directory_iterator(data)) {
            if (!ns.is_directory()) continue;
            if (ns.is_symlink()) throw std::runtime_error("无法验证链接的资源命名空间：" + genericUtf8(ns.path()));
            for (auto directory : directories) {
                auto const folder = ns.path() / fs::path(directory);
                if (!fs::is_directory(folder)) continue;
                for (auto part = folder; part != ns.path(); part = part.parent_path()) {
                    if (fs::is_symlink(part)) throw std::runtime_error("无法验证链接的资源目录：" + genericUtf8(part));
                }
                for (auto const& resource : fs::recursive_directory_iterator(folder)) {
                    if (resource.is_symlink()) throw std::runtime_error("无法验证链接的枪包资源：" + genericUtf8(resource.path()));
                    if (!resource.is_regular_file() || resource.path().extension() != ".json") continue;
                    auto relative = resource.path().lexically_relative(folder);
                    relative.replace_extension();
                    auto id = normalizeId(genericUtf8(ns.path().filename()) + ':' + genericUtf8(relative));
                    if (!id) continue;
                    addFile(resource.path());
                    auto& paths = source.resources[std::string(directory)];
                    auto const key = *id;
                    // TaCZ gives these formats distinct precedence; never pick an
                    // arbitrary winner if more than one pack defines a resource.
                    if (!paths.try_emplace(key, resource.path()).second) {
                        throw std::runtime_error("枪包资源重叠，无法验证生效版本：" + std::string(directory) + '/' + key);
                    }
                    if (directory == "index/guns" || directory == "index/attachments") {
                        source.localizedRoots.emplace(resource.path(), pack / "assets" / ns.path().filename() / "lang");
                    }
                }
            }
        }
    }
    std::ranges::sort(source.fingerprints, {}, &Signature::path);
    if (source.metadata.empty()) throw std::runtime_error("未找到包含 gunpack.meta.json 的 TaCZ 枪包目录");
    return source;
}

std::shared_ptr<ll::mod::Mod> taczMod(std::string& outError) {
    auto mod = ll::mod::ModManagerRegistry::getInstance().getMod("tacz");
    if (!mod || !mod->isEnabled()) {
        outError = "TaCZ 服务端模组尚未启用";
        return {};
    }
    // The manifest version is already parsed by LeviLamina (numeric SemVer ordering).
    static ll::data::Version const minimum{"1.2.0-beta.2"};
    auto const& version = mod->getManifest().version;
    if (!version || *version < minimum) {
        outError = "TaCZ 枪包校验需要 1.2.0-beta.2 或更高版本";
        return {};
    }
    return mod;
}

struct RuntimeCache {
    std::mutex mutex;
    fs::path root;
    std::weak_ptr<ll::mod::Mod> owner;
    std::shared_ptr<Catalog const> catalog;
    std::vector<Signature> fingerprints;
    std::string error;
};
RuntimeCache& cache() { static RuntimeCache instance; return instance; }
} // namespace

namespace {

std::string labelFromSlug(std::string_view id) {
    auto const last = id.find_last_of(":/");
    if (last != std::string_view::npos) id.remove_prefix(last + 1);
    std::string name;
    bool newWord = true;
    for (char ch : id) {
        if (ch == '_' || ch == '-' || ch == '.') {
            if (!name.empty() && name.back() != ' ') name.push_back(' ');
            newWord = true;
            continue;
        }
        if (newWord && ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        name.push_back(ch);
        newWord = false;
    }
    if (!name.empty() && name.back() == ' ') name.pop_back();
    return name.empty() ? std::string(id) : name;
}

} // namespace

std::optional<std::string> normalizeId(std::string_view text) {
    if (text.empty() || text.size() > 256) return std::nullopt;
    auto const colon = text.find(':');
    auto const ns = colon == std::string_view::npos ? std::string_view("minecraft") : text.substr(0, colon);
    auto const path = colon == std::string_view::npos ? text : text.substr(colon + 1);
    if (ns.empty() || path.empty() || !std::ranges::all_of(ns, idChar)
        || !std::ranges::all_of(path, [](char c) { return c == '/' || idChar(c); })) return std::nullopt;
    return std::string(ns) + ':' + std::string(path);
}

struct Loader {
    static std::shared_ptr<Catalog const> load(Source const& source) {
        auto result = std::make_shared<Catalog>();
        std::uintmax_t total = 0;
        for (auto const& metadata : source.metadata) {
            auto const doc = readDocument(metadata, total);
            auto const dependency = doc.find("dependencies");
            if (!doc.is_object() || (dependency != doc.end() && !dependency->is_null()
                && (!dependency->is_object() || !std::ranges::all_of(*dependency, [](auto const& v) { return v.is_string(); })))) {
                throw std::runtime_error("枪包元数据无效：" + genericUtf8(metadata));
            }
        }
        std::map<fs::path, Json> languages;
        std::uintmax_t languageBytes = 0;
        for (auto const& path : source.languageFiles) {
            // Cosmetic data cannot disable an otherwise valid compatibility catalog.
            try {
                auto doc = readDocument(path, languageBytes);
                if (doc.is_object()) languages.emplace(path, std::move(doc));
            } catch (std::exception const&) {}
        }
        auto nameFor = [&](char const* kind, std::string const& id, Json const& index) {
            auto const key = literalField(index, "name");
            if (key.empty()) return labelFromSlug(id);
            auto const& path = source.resources.at(kind).at(id);
            auto const& localized = source.localizedRoots.at(path);
            for (auto const* locale : {"zh_cn.json", "en_us.json"}) {
                auto const lang = languages.find(localized / locale);
                if (lang == languages.end()) continue;
                auto const label = literalField(lang->second, key.c_str());
                if (!label.empty()) return label;
            }
            return labelFromSlug(id);
        };
        auto get = [&](std::string_view directory) {
            Documents docs;
            auto const found = source.resources.find(directory);
            if (found != source.resources.end()) {
                for (auto const& [id, path] : found->second) docs.emplace(id, readDocument(path, total));
            }
            return docs;
        };
        for (auto const& [id, doc] : get("tacz_tags/attachments")) {
            auto entries = stringList(doc);
            if (!entries) throw std::runtime_error("配件标签格式无效：" + id);
            result->mTags.emplace(id, std::move(*entries));
        }
        for (auto const& [id, doc] : get("index/ammo")) {
            if (!doc.is_object()) continue;
            auto const size = integerField(doc, "stack_size", 0, -1000000, 1000000);
            if (size) result->mAmmo.emplace(id, *size <= 0 ? 64 : std::clamp(*size, 1, 64));
        }
        auto const attachmentData = get("data/attachments");
        for (auto const& [id, index] : get("index/attachments")) {
            auto const slot = indexedSlot(literalField(index, "type"));
            auto const data = attachmentData.find(normalizeId(literalField(index, "data")).value_or(""));
            if (!slot || data == attachmentData.end() || !data->second.is_object()) continue;
            // TaCZ's raw modifier only uses integer extended_mag_level.
            auto const level = integerField(data->second, "extended_mag_level", 0, -1000000, 1000000);
            if (level) result->mAttachments.emplace(id, Catalog::Attachment{*slot, std::clamp(*level, 0, 3), nameFor("index/attachments", id, index)});
        }
        auto const adapterData = get("data/slot_adapters");
        for (auto const& [id, index] : get("index/slot_adapters")) {
            auto const slot = indexedSlot(literalField(index, "slot"), true);
            auto const data = adapterData.find(normalizeId(literalField(index, "data")).value_or(""));
            auto const values = index.find("allowed_attachments");
            auto allowed = values == index.end() ? std::optional{std::vector<std::string>{}} : stringList(*values, true);
            if (slot && data != adapterData.end() && data->second.is_object() && allowed
                && normalizeId(literalField(index, "display"))) {
                result->mAdapters.emplace(id, Catalog::Adapter{*slot, std::move(*allowed)});
            }
        }
        auto const gunData = get("data/guns");
        for (auto const& [id, index] : get("index/guns")) {
            Gun gun;
            gun.setIndexedType(literalField(index, "type"));
            if (gun.gunType.empty()) continue;
            auto const data = gunData.find(normalizeId(literalField(index, "data")).value_or(""));
            if (data == gunData.end() || !data->second.is_object()) continue;
            auto const& doc = data->second;
            auto ammo = normalizeId(literalField(doc, "ammo"));
            auto capacity = integerField(doc, "ammo_amount", 30, 1, 1000000);
            auto rpm = integerField(doc, "rpm", 300, 1, 1000000);
            auto const bolt = doc.contains("bolt") ? literalField(doc, "bolt") : "open_bolt";
            if (!ammo || !result->mAmmo.contains(*ammo) || !capacity || !rpm
                || (bolt != "open_bolt" && bolt != "closed_bolt" && bolt != "manual_action")) continue;
            if (auto reload = doc.find("reload"); reload != doc.end() && !reload->is_null()) {
                if (!reload->is_object()) continue;
                if (reload->contains("type")) {
                    auto const feed = literalField(*reload, "type");
                    if (feed != "magazine" && feed != "manual" && feed != "fuel" && feed != "inventory") continue;
                }
            }
            gun.ammoId = std::move(*ammo);
            gun.magazineCapacity = *capacity;
            gun.chambersRound = bolt != "open_bolt";
            if (auto const modes = doc.find("fire_mode"); modes != doc.end()) {
                if (auto entries = stringList(*modes); entries && std::ranges::all_of(*entries, [](auto const& m) {
                        return m == "auto" || m == "semi" || m == "burst";
                    })) {
                    for (auto const& mode : *entries) gun.fireModes.push_back(mode == "auto" ? "AUTO" : mode == "semi" ? "SEMI" : "BURST");
                }
            }
            if (gun.fireModes.empty()) continue;
            if (auto const types = doc.find("allow_attachment_types"); types != doc.end() && !types->is_null()) {
                if (!types->is_array() || !std::ranges::all_of(*types, [](auto const& type) {
                        return type.is_string() || type.is_null() || type.is_number();
                    })) continue;
                for (auto const& type : *types) {
                    if (type.is_string()) if (auto slot = indexedSlot(type.get_ref<std::string const&>(), true)) {
                        gun.slots[static_cast<std::size_t>(*slot)] = true;
                    }
                }
            }
            if (auto const extended = doc.find("extended_mag_ammo_amount"); extended != doc.end() && !extended->is_null()) {
                if (!extended->is_array() || extended->size() < 3) continue;
                for (auto const& value : *extended) {
                    auto const num = integerValue(value, 1, 1000000);
                    if (!num) break;
                    gun.extendedCapacities.push_back(*num);
                }
                if (gun.extendedCapacities.size() != extended->size()) continue;
            }
            if (auto const exclusives = doc.find("exclusive_attachments"); exclusives != doc.end() && exclusives->is_object()) {
                for (auto const& [attachment, value] : exclusives->items()) if (value.is_object()) {
                    int const level = integerField(value, "extended_mag_level", 0, -1000000, 1000000).value_or(0);
                    gun.exclusiveMagazineLevels.emplace(attachment, std::clamp(level, 0, 3));
                }
            }
            gun.displayName = nameFor("index/guns", id, index);
            result->mGuns.emplace(id, std::move(gun));
        }
        if (result->mGuns.empty()) throw std::runtime_error("枪包没有可验证的枪械及弹药元数据");
        return result;
    }
};

Gun const* Catalog::gun(std::string_view gunId) const {
    auto const it = mGuns.find(gunId);
    return it == mGuns.end() ? nullptr : &it->second;
}

std::optional<AttachmentSlot> Catalog::attachmentSlot(std::string_view attachmentId) const {
    auto const it = mAttachments.find(attachmentId);
    return it == mAttachments.end() ? std::nullopt : std::optional(it->second.slot);
}

std::string_view Catalog::displayName(std::string_view id, bool attachment) const {
    if (attachment) {
        auto const it = mAttachments.find(id);
        return it == mAttachments.end() ? std::string_view{} : std::string_view(it->second.displayName);
    }
    auto const* row = gun(id);
    return row ? std::string_view(row->displayName) : std::string_view{};
}

std::string displayNameForId(std::string_view id, bool attachment) {
    if (id.empty()) return {};
    std::string error;
    if (auto const catalog = runtime(error)) {
        auto const label = catalog->displayName(id, attachment);
        if (!label.empty()) return std::string(label);
    }
    return labelFromSlug(id);
}

bool Catalog::adapterOffered(std::string_view gunId, AttachmentSlot slot, std::string_view adapterId) const {
    auto const adapter = mAdapters.find(adapterId);
    auto const root = mTags.find(allowRoot(gunId));
    if (adapter == mAdapters.end() || adapter->second.slot != slot || root == mTags.end()) return false;
    std::vector<std::string> adapterRoots;
    for (auto const& entry : root->second) {
        if (auto const tag = ordinaryTag(entry); tag && std::string_view(*tag).substr(tag->find(':') + 1).starts_with("adapter/")) {
            adapterRoots.push_back(entry);
        }
    }
    return containsExpanded(adapterRoots, adapterId, mTags);
}

bool Catalog::allows(std::string_view gunId, AttachmentSlot slot, std::string_view attachmentId, std::string_view adapterId) const {
    auto const* data = gun(gunId);
    auto const at = static_cast<std::size_t>(slot);
    if (!data || at >= data->slots.size() || !data->slots[at] || attachmentSlot(attachmentId) != slot) return false;
    if (!adapterId.empty() && adapterOffered(gunId, slot, adapterId)) {
        return containsExpanded(mAdapters.find(adapterId)->second.allowed, attachmentId, mTags);
    }
    // A stored but unknown adapter might be valid in a pack we cannot parse.
    // Do not silently grant via the gun list when an explicit adapter is present.
    if (!adapterId.empty()) return false;
    auto const root = mTags.find(allowRoot(gunId));
    return root != mTags.end() && containsExpanded(root->second, attachmentId, mTags);
}

bool Catalog::hasAmmo(std::string_view ammoId) const { return mAmmo.contains(ammoId); }
int Catalog::ammoStackLimit(std::string_view ammoId) const {
    auto const it = mAmmo.find(ammoId);
    return it == mAmmo.end() ? 0 : it->second;
}

int Catalog::magazineCapacity(std::string_view gunId, std::string_view magazineId) const {
    auto const* data = gun(gunId);
    if (!data) return 0;
    int level = 0;
    if (auto const attachment = mAttachments.find(magazineId); attachment != mAttachments.end()
        && attachment->second.slot == AttachmentSlot::ExtendedMag) {
        auto const exclusive = data->exclusiveMagazineLevels.find(magazineId);
        level = exclusive == data->exclusiveMagazineLevels.end() ? attachment->second.magazineLevel : exclusive->second;
    }
    return level > 0 && static_cast<std::size_t>(level) <= data->extendedCapacities.size()
        ? data->extendedCapacities[static_cast<std::size_t>(level - 1)] : data->magazineCapacity;
}

std::shared_ptr<Catalog const> runtime(std::string& outError) {
    outError.clear();
    auto const owner = taczMod(outError);
    if (!owner) return {};
    auto const root = owner->getModDir() / "gunpacks";
    auto& state = cache();
    std::lock_guard lock(state.mutex);
    if (state.root.empty()) {
        state.root = root;
        state.owner = owner;
        try {
            auto const source = discover(root);
            state.catalog = Loader::load(source);
            state.fingerprints = source.fingerprints;
        } catch (std::exception const& error) {
            state.error = std::string("TaCZ 枪包兼容性不可用：") + error.what();
            logger().warn("{}", state.error);
        }
    }
    if (state.root != root || state.owner.lock().get() != owner.get()) {
        outError = "TaCZ 已重新加载，无法确认内存枪包与索引一致；请重启服务端";
        return {};
    }
    outError = state.error;
    return state.catalog;
}

void checkForPackChanges() {
    auto& state = cache();
    std::lock_guard lock(state.mutex);
    if (!state.catalog) return;
    try {
        if (discover(state.root).fingerprints == state.fingerprints) return;
        state.error = "TaCZ 枪包文件已更改，无法确认与当前 TaCZ 内存数据一致；请重启服务端";
    } catch (std::exception const& error) {
        state.error = std::string("TaCZ 枪包已无法验证：") + error.what();
    }
    state.catalog.reset();
}

} // namespace gamemod_tacz::TaczPackCatalog

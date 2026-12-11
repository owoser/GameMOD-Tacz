#include "integration/ClientTaczGateway.h"

#include "ll/api/mod/Mod.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/registry/ItemRegistryManager.h"
#include "mc/world/item/registry/ItemRegistryRef.h"
#include "mc/world/level/Level.h"
#include "tacz/api/DefaultAssets.h"
#include "tacz/api/TimelessAPI.h"
#include "tacz/api/entity/IGunOperator.h"
#include "tacz/api/item/IGun.h"
#include "tacz/api/item/builder/GunItemBuilder.h"
#include "tacz/api/modifier/AttachmentCacheProperty.h"
#include "tacz/api/modifier/AttachmentPropertyManager.h"

#include <Windows.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

namespace gamemod_tacz::client {
namespace {
namespace api = tacz::api;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using api::item::AttachmentType;
using Attachments = std::vector<std::pair<std::string, std::string>>;

HMODULE taczModule() {
    return GetModuleHandleW(L"tacz.dll");
}

// Use the actual beta.2 symbol from the official client import library. Not
// binding this one export at load/link time lets an SDK without it fall back.
using ComputeSnapshot = api::modifier::GunModifierSnapshot (*)(ItemStackBase const&);
ComputeSnapshot resolveSnapshot() {
    auto h = taczModule();
    if (!h) return nullptr;
    constexpr char symbol[] = "?computeGunSnapshot@AttachmentPropertyManager@modifier@api@tacz@@SA?"
                              "AUGunModifierSnapshot@234@AEBVItemStackBase@@@Z";
    return reinterpret_cast<ComputeSnapshot>(GetProcAddress(h, symbol));
}

constexpr std::array<std::string_view, 6> slotNames{"scope", "muzzle", "grip", "stock", "extended_mag", "laser"};

std::string_view slotName(std::string_view slot) {
    if (slot.starts_with("slot_")) slot.remove_prefix(5);
    auto const type = api::item::attachmentTypeFromName(slot);
    return api::item::attachmentTypeToName(type);
}

Json const& member(Json const& object, std::string_view key) {
    static Json const missing;
    auto const it = object.find(key);
    return it == object.end() ? missing : *it;
}
std::string_view text(Json const& value) {
    auto p = value.get_ptr<std::string const*>();
    return p ? std::string_view(*p) : std::string_view{};
}
double number(Json const& value, double fallback) {
    if (!value.is_number()) return fallback;
    double v = value.get<double>();
    return std::isfinite(v) ? v : fallback;
}
bool flag(Json const& value) {
    return value.is_boolean() && value.get<bool>();
}

Json readJson(fs::path const& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return {};
    auto const size = fs::file_size(path, ec);
    if (ec || size > 512 * 1024) return {};
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    auto data = Json::parse(
        input,
        [](int depth, Json::parse_event_t event, Json&) {
            if (depth > 48 &&
                (event == Json::parse_event_t::object_start || event == Json::parse_event_t::array_start)) {
                throw std::length_error("TaCZ gunpack JSON nesting limit");
            }
            return true;
        },
        false, true);
    return data.is_object() ? std::move(data) : Json{};
}

struct PackData {
    std::string category;
    Json doc;
};
struct PackPresentation {
    std::string name;
    fs::path texture;
};
struct PackCache {
    std::mutex mutex;
    bool scanned = false;
    std::vector<fs::path> packs;
    std::map<std::pair<std::string, std::string>, PackData> documents;
    std::map<std::pair<std::string, std::string>, PackPresentation> presentation;
    std::map<fs::path, Json> languages;
};
PackCache& cache() {
    static PackCache instance;
    return instance;
}

// Only read bounded files below actual local, extracted packs. Server IDs are
// never used as paths without validating both namespace and all path segments.
std::optional<std::pair<std::string, std::string>> splitId(std::string_view id, std::string_view defaultNs = "tacz") {
    if (id.empty() || id.size() > 256) return std::nullopt;
    auto const colon = id.find(':');
    auto const ns = colon == std::string_view::npos ? defaultNs : id.substr(0, colon);
    auto const path = colon == std::string_view::npos ? id : id.substr(colon + 1);
    auto validSegment = [](std::string_view value) {
        return !value.empty() && value != "." && value != ".." && value.back() != '.' &&
               std::ranges::all_of(value, [](char c) {
                   return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
               });
    };
    if (!validSegment(ns)) return std::nullopt;
    auto remaining = path;
    while (true) {
        auto const slash = remaining.find('/');
        if (!validSegment(remaining.substr(0, slash))) return std::nullopt;
        if (slash == std::string_view::npos) break;
        remaining.remove_prefix(slash + 1);
    }
    return std::pair{std::string(ns), std::string(path)};
}

void scanPacks(PackCache& storage) {
    if (storage.scanned) return;
    auto const root = ll::mod::getModsRoot() / "tacz" / "gunpacks";
    std::error_code ec;
    if (fs::is_directory(root, ec)) {
        storage.packs.push_back(root);
        std::vector<fs::path> children;
        for (fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            std::error_code statError;
            if (it->is_directory(statError) && !it->is_symlink(statError)) children.push_back(it->path());
            if (children.size() >= 128) break;
        }
        std::ranges::sort(children);
        storage.packs.insert(storage.packs.end(), children.begin(), children.end());
    }
    storage.scanned = true;
}

PackData packData(std::string_view kind, std::string_view id) {
    auto const parsed = splitId(id);
    if (!parsed) return {};
    auto& storage = cache();
    std::lock_guard lock(storage.mutex);
    scanPacks(storage);
    auto const& [ns, leaf] = *parsed;
    auto key = std::pair{std::string(kind), ns + ":" + leaf};
    if (auto found = storage.documents.find(key); found != storage.documents.end()) return found->second;
    PackData result;
    for (auto const& pack : storage.packs) {
        auto const index = readJson(pack / "data" / ns / "index" / kind / (leaf + ".json"));
        if (!index.is_object()) continue;
        auto const target = splitId(text(member(index, "data")), ns);
        if (!target) continue;
        auto data = readJson(pack / "data" / target->first / "data" / kind / (target->second + ".json"));
        if (!data.is_object()) continue;
        result = {std::string(text(member(index, "type"))), std::move(data)};
        break;
    }
    if (storage.documents.size() < 1024) storage.documents.emplace(std::move(key), result);
    return result;
}

fs::path packFile(fs::path const& pack, fs::path const& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || ec) return {};
    auto const root = fs::canonical(pack, ec);
    if (ec) return {};
    auto resolved = fs::canonical(file, ec);
    if (ec) return {};
    auto const relative = resolved.lexically_relative(root);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") return {};
    return resolved;
}

Json readPackPresentationFile(fs::path const& pack, fs::path const& file) {
    try {
        return readJson(packFile(pack, file));
    } catch (std::length_error const&) {
        return {}; // An oversized nesting tree cannot suppress other local assets.
    }
}

std::string presentationName(PackCache& storage, fs::path const& pack, std::string const& ns, std::string_view key) {
    if (key.empty()) return {};
    for (auto const* language : {"zh_cn.json", "en_us.json"}) {
        auto const path = pack / "assets" / ns / "lang" / language;
        if (auto found = storage.languages.find(path); found != storage.languages.end()) {
            if (auto name = text(member(found->second, key)); !name.empty()) return std::string(name);
        } else {
            auto translations = readPackPresentationFile(pack, path);
            auto const name = std::string(text(member(translations, key)));
            if (storage.languages.size() < 256) storage.languages.emplace(path, std::move(translations));
            if (!name.empty()) return name;
        }
    }
    // Some packs put a literal title in the index instead of a locale key.
    if (key.find('.') == std::string_view::npos && !key.starts_with("item.tacz:")) return std::string(key);
    return {};
}

PackPresentation packPresentation(std::string_view kind, std::string_view id) {
    auto const parsed = splitId(id);
    if (!parsed) return {};
    auto& storage = cache();
    std::lock_guard lock(storage.mutex);
    scanPacks(storage);
    auto const& [ns, leaf] = *parsed;
    auto key = std::pair{std::string(kind), ns + ':' + leaf};
    if (auto found = storage.presentation.find(key); found != storage.presentation.end()) return found->second;
    PackPresentation result;
    for (auto const& pack : storage.packs) {
        auto const index = readPackPresentationFile(pack, pack / "data" / ns / "index" / kind / (leaf + ".json"));
        if (index.is_object()) result.name = presentationName(storage, pack, ns, text(member(index, "name")));
        auto displayId = splitId(text(member(index, "display")), ns);
        auto const readDisplay = [&](std::string const& displayNs, std::string const& displayPath) {
            return readPackPresentationFile(pack, pack / "assets" / displayNs / "display" / kind / (displayPath + ".json"));
        };
        auto display = displayId ? readDisplay(displayId->first, displayId->second) : Json{};
        if (!display.is_object()) {
            display = readDisplay(ns, leaf + "_display");
            displayId.reset();
        }
        auto const texture = [&](std::string_view field) -> fs::path {
            auto const ref = splitId(text(member(display, field)), displayId ? displayId->first : ns);
            if (!ref) return {};
            auto const png = ref->second.ends_with(".png") ? ref->second : ref->second + ".png";
            return packFile(pack, pack / "assets" / ref->first / "textures" / png);
        };
        result.texture = texture("slot");
        if (result.texture.empty() && kind == "guns") result.texture = texture("hud");
        if (index.is_object() || !result.texture.empty()) break;
    }
    if (storage.presentation.size() < 4096) storage.presentation.emplace(std::move(key), result);
    return result;
}

struct Modifiers {
    double add = 0.0, pct = 0.0, mult = 1.0;
    void take(Json const& mod) {
        add += number(member(mod, "addend"), 0.0);
        pct += number(member(mod, "percent"), 0.0);
        mult *= number(member(mod, "multiplier"), 1.0);
    }
    double eval(double base) const {
        auto const value = (base + add) * (1.0 + pct) * mult;
        return std::isfinite(value) ? value : base;
    }
};

float limited(double value, double minimum = 0.0, double maximum = 1e6) {
    return static_cast<float>(std::clamp(value, minimum, maximum));
}

GunStatsPreview evaluatePack(std::string_view gunId, Attachments const& attachments) {
    auto const data = packData("guns", gunId).doc;
    if (!data.is_object()) return {};
    auto const& bullet = member(data, "bullet");
    auto const& extra = member(bullet, "extra_damage");
    auto const& damageTable = member(extra, "damage_adjust");
    double damage = number(member(bullet, "damage"), 0.0);
    if (damageTable.is_array() && !damageTable.empty())
        damage = number(member(damageTable.front(), "damage"), damage);
    double range = 0.0;
    for (auto const& row : damageTable)
        range = std::max(range, number(member(row, "distance"), 0.0));
    range = number(member(data, "effective_range"),
                   range > 0.0 ? range : number(member(bullet, "life"), 0.0) * number(member(bullet, "speed"), 0.0));
    auto const& fireSound = member(data, "fire_sound");
    enum Stat { Rpm, Damage, Range, Head, Armor, Speed, Aim, Weight, Silence, Capacity, Count };
    constexpr std::array<std::string_view, Count> keys{
        "rpm",        "damage", "effective_range", "head_shot", "armor_ignore",
        "ammo_speed", "ads",    "weight",          "silence",   "ammo_amount"};
    std::array<Modifiers, Count> mods{};
    bool silenced = flag(member(data, "use_silence_sound"));
    int magLevel = 0;
    for (auto slot : slotNames) {
        std::string_view id;
        auto found = std::ranges::find_if(attachments, [&](auto const& a) { return slotName(a.first) == slot; });
        if (found != attachments.end())
            id = found->second;
        else
            id = text(member(member(member(data, "builtin_attachments"), slot), "default_attached"));
        if (id.empty()) continue;
        auto const attachment = packData("attachments", id).doc;
        if (!attachment.is_object()) continue;
        auto const& overrides = member(member(data, "exclusive_attachments"), id);
        auto field = [&](std::string_view name) -> Json const& {
            auto const& v = member(overrides, name);
            return v.is_null() ? member(attachment, name) : v;
        };
        for (std::size_t i = 0; i < keys.size(); ++i)
            mods[i].take(field(keys[i]));
        mods[Weight].add += number(field("weight"), 0.0);
        mods[Silence].add += number(member(field("silence"), "distance_addend"), 0.0);
        if (slot == "muzzle") silenced |= flag(member(field("silence"), "use_silence_sound"));
        if (slot == "extended_mag")
            magLevel = static_cast<int>(limited(number(field("extended_mag_level"), 0.0), 0, 3));
    }
    double magSize = number(member(data, "ammo_amount"), 0.0);
    auto const& capacity = member(data, "extended_mag_ammo_amount");
    if (magLevel > 0 && capacity.is_array() && static_cast<std::size_t>(magLevel) <= capacity.size()) {
        magSize = number(capacity[static_cast<std::size_t>(magLevel - 1)], magSize);
    }
    auto const baseSound = number(member(data, "silence_distance"), 64.0) *
                           number(member(fireSound, silenced ? "silence_multiplier" : "fire_multiplier"), 1.0);
    GunStatsPreview out;
    out.valid = true;
    out.rpm = static_cast<int>(limited(mods[Rpm].eval(number(member(data, "rpm"), 300)), 1, 1200));
    out.damage = limited(mods[Damage].eval(damage));
    out.effectiveRange = limited(mods[Range].eval(range));
    out.headshotMultiplier = limited(mods[Head].eval(number(member(extra, "head_shot_multiplier"), 1.0)));
    out.armorIgnore = limited(mods[Armor].eval(number(member(extra, "armor_ignore"), 0.0)), 0, 1);
    out.ammoSpeed = limited(mods[Speed].eval(number(member(bullet, "speed"), 0.0)));
    out.aimTime = limited(mods[Aim].eval(number(member(data, "aim_time"), 0.2)));
    out.weight = limited(mods[Weight].eval(number(member(data, "weight"), 0.0)));
    out.silenceDistance = static_cast<int>(limited(mods[Silence].eval(baseSound)));
    out.useSilenceSound = silenced;
    out.maxAmmoCount = static_cast<int>(limited(mods[Capacity].eval(magSize)));
    return out;
}

std::string_view iconForCategory(std::string_view category) {
    if (category == "smg") return "weapon_smg.png";
    if (category == "sniper" || category == "dmr") return "weapon_sniper.png";
    if (category == "shotgun") return "weapon_shotgun.png";
    if (category == "mg" || category == "lmg") return "weapon_lmg.png";
    if (category == "pistol") return "weapon_pistol.png";
    if (category == "melee" || category == "knife") return "weapon_melee.png";
    return "weapon_rifle.png";
}
} // namespace

ClientTaczGateway& ClientTaczGateway::getInstance() {
    static ClientTaczGateway instance;
    return instance;
}

bool ClientTaczGateway::available() const {
    return taczModule() != nullptr;
}

bool ClientTaczGateway::isGunItem(ItemStackBase const& stack) const {
    return available() && api::item::IGun::isGun(stack);
}

bool ClientTaczGateway::hasAttachmentLock(ItemStackBase const& stack) const {
    return isGunItem(stack) && api::item::IGun::hasAttachmentLock(stack);
}

std::string ClientTaczGateway::getGunId(ItemStackBase const& stack) const {
    if (!isGunItem(stack)) return {};
    auto const id = api::item::IGun::getGunId(stack);
    return id && *id != api::DefaultAssets::emptyGunId() ? id->toString() : std::string{};
}

GunStatsPreview ClientTaczGateway::previewGunStats(ItemStackBase const& gun) const {
    if (auto compute = resolveSnapshot()) {
        auto const s = compute(gun);
        if (s.valid)
            return {true,        s.rpm,     s.damage, s.effectiveRange,  s.headshotMultiplier, s.armorIgnore,
                    s.ammoSpeed, s.aimTime, s.weight, s.silenceDistance, s.useSilenceSound,    s.maxAmmoCount};
    }
    auto id = getGunId(gun);
    if (id.empty()) return {};
    Attachments attachments;
    for (auto slot : slotNames) {
        auto attachment = api::item::IGun::getAttachmentId(gun, api::item::attachmentTypeFromName(slot));
        if (attachment) attachments.emplace_back(slot, attachment->toString());
    }
    return evaluatePack(id, attachments);
}

GunStatsPreview ClientTaczGateway::previewGunConfig(std::string_view gunId, Attachments const& attachments) const {
    if (!splitId(gunId)) return {};
    try {
        if (auto compute = resolveSnapshot()) {
            auto ci = ll::service::bedrock::getClientInstance();
            auto* player = ci ? ci->getLocalPlayer() : nullptr;
            auto const gun = api::ResourceLocation::parse(gunId);
            if (player && gun) {
                std::weak_ptr<ItemRegistry> registry = player->getLevel().getItemRegistry().mWeakRegistry;
                if (!registry.expired()) {
                    ItemRegistryManager::ScopedItemRegistry scope{registry};
                    auto builder = api::item::builder::GunItemBuilder::create().setId(*gun);
                    for (auto const& [slot, id] : attachments) {
                        auto const type = api::item::attachmentTypeFromName(slotName(slot));
                        auto const parsed = api::ResourceLocation::parse(id);
                        if (type != AttachmentType::NONE && parsed && !id.empty())
                            builder.putAttachment(type, *parsed);
                    }
                    // Builder prepares the official attachment tags, including OEM parts.
                    // Initialize the stack used for evaluation without ItemStack::fromTag.
                    auto const tagged = builder.build();
                    if (!tagged.isNull() && tagged.mUserData) {
                        ItemStack stack;
                        stack.reinit("tacz:modern_kinetic_gun", 1, 0);
                        stack.setUserData(tagged.mUserData->clone());
                        auto const s = compute(stack);
                        if (s.valid)
                            return {true,
                                    s.rpm,
                                    s.damage,
                                    s.effectiveRange,
                                    s.headshotMultiplier,
                                    s.armorIgnore,
                                    s.ammoSpeed,
                                    s.aimTime,
                                    s.weight,
                                    s.silenceDistance,
                                    s.useSilenceSound,
                                    s.maxAmmoCount};
                    }
                }
            }
        }
        return evaluatePack(gunId, attachments);
    } catch (std::exception const&) {
        return {};
    }
}

std::optional<GunStatsPreview> ClientTaczGateway::readHeldGunStats(Actor& localPlayer,
                                                                   ItemStackBase const& heldGun) const {
    if (!isGunItem(heldGun)) return std::nullopt;
    auto const op = api::entity::IGunOperator::fromLivingEntity(localPlayer);
    auto const s = op.getCacheProperty();
    if (!s) return std::nullopt;
    GunStatsPreview v;
    v.valid = true;
    v.rpm = std::clamp(s->rpm, 1, 1200);
    v.damage = s->damage.empty() ? 0.0f : std::max(0.0f, s->damage.front().damage);
    v.effectiveRange = std::max(0.0f, s->effectiveRange);
    v.headshotMultiplier = std::max(0.0f, s->headShot);
    v.armorIgnore = std::clamp(s->armorIgnore, 0.0f, 1.0f);
    v.ammoSpeed = std::max(0.0f, s->ammoSpeed);
    v.aimTime = std::max(0.0f, s->ads);
    v.weight = std::max(0.0f, s->weight);
    v.silenceDistance = std::max(0, s->silence.first);
    v.useSilenceSound = s->silence.second;
    v.maxAmmoCount = std::max(0, api::item::IGun::getMaxAmmoCount(heldGun));
    v.hasRecoil = true;
    v.recoilPitch = s->recoil.left().eval(s->recoil.left().getDefaultValue());
    v.recoilYaw = s->recoil.right().eval(s->recoil.right().getDefaultValue());
    v.hasMoveSpeed = true;
    v.moveSpeedMult = 1.0f + s->moveSpeed.baseMultiplier;
    return v;
}

std::string ClientTaczGateway::classifyWeaponType(std::string_view gunId) const {
    try {
        auto category = packData("guns", gunId).category;
        for (auto& c : category)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        constexpr std::array<std::string_view, 7> types{"rifle", "smg", "sniper", "mg", "shotgun", "pistol", "rpg"};
        return std::ranges::find(types, category) != types.end() ? category : std::string{};
    } catch (std::exception const&) {
        return {}; // Missing or malformed optional pack.
    }
}

std::string_view ClientTaczGateway::classifyWeaponIcon(std::string_view gunId) const {
    if (gunId.empty()) return "weapon_melee.png";
    if (available()) {
        if (auto id = api::ResourceLocation::parse(gunId)) {
            if (auto gun = api::TimelessAPI::getCommonGunIndex(*id); gun) return iconForCategory(gun->type);
        }
    }
    try {
        if (auto fromPack = packData("guns", gunId).category; !fromPack.empty()) return iconForCategory(fromPack);
    } catch (std::exception const&) { /* Missing or malformed optional pack. */
    }
    if (gunId.find("knife") != std::string_view::npos || gunId.find("melee") != std::string_view::npos ||
        gunId.ends_with("_sword"))
        return "weapon_melee.png";
    return "weapon_rifle.png";
}

std::string ClientTaczGateway::resolveDisplayName(std::string_view entityId, std::string_view fallbackName) const {
    auto const rawItemLabel = [](std::string_view name) { return name.starts_with("item.tacz:"); };
    if (!fallbackName.empty() && !rawItemLabel(fallbackName)) return std::string(fallbackName);
    try {
        for (auto const* kind : {"guns", "attachments"}) {
            auto name = packPresentation(kind, entityId).name;
            if (!name.empty() && !rawItemLabel(name)) return name;
        }
    } catch (std::exception const&) { /* Missing or malformed optional pack. */ }
    auto const id = splitId(entityId);
    if (!id) return "未知物品";
    auto const slash = id->second.find_last_of('/');
    auto name = slash == std::string::npos ? id->second : id->second.substr(slash + 1);
    bool upper = true;
    for (auto& ch : name) {
        if (ch == '_' || ch == '-') {
            ch = ' ';
            upper = true;
        } else {
            if (upper && ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
            upper = false;
        }
    }
    return name;
}

fs::path ClientTaczGateway::resolveGunTexturePath(std::string_view gunId) const {
    try { return packPresentation("guns", gunId).texture; }
    catch (std::exception const&) { return {}; }
}

fs::path ClientTaczGateway::resolveAttachmentTexturePath(std::string_view attachmentId) const {
    try { return packPresentation("attachments", attachmentId).texture; }
    catch (std::exception const&) { return {}; }
}

void ClientTaczGateway::clearPackCache() {
    auto& p = cache();
    std::lock_guard lock(p.mutex);
    p.scanned = false;
    p.packs.clear();
    p.documents.clear();
    p.presentation.clear();
    p.languages.clear();
}

} // namespace gamemod_tacz::client

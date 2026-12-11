#include "arena/TemplateStore.h"

#include "arena/SgpkTemplateCodec.h"
#include "mc/world/level/BlockPos.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/DataDrivenBlockContainer.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/component/ContainerBlockActorComponent.h"
#include "mc/world/level/block/actor/component/IVanillaMainBlockActorComponent.h"
#include "mc/world/level/dimension/DimensionType.h"

#include <fstream>
#include <stdexcept>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace gamemod_tacz {
namespace {
namespace fs = std::filesystem;

void replaceFile(fs::path const& from, fs::path const& to) {
#ifdef _WIN32
    if (!::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw fs::filesystem_error("cannot replace template file", from, to,
                                   {static_cast<int>(::GetLastError()), std::system_category()});
    }
#else
    fs::rename(from, to);
#endif
}

bool report(std::string* error, std::string message) {
    if (error != nullptr) *error = std::move(message);
    return false;
}

// On Windows filename equality is case-insensitive. Use the on-disk spelling for actual paths.
std::string idKey(std::string_view id) {
    std::string key(id);
    for (auto& c : key) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return key;
}

void requirePlain(fs::path const& path, fs::file_type type) {
    if (fs::symlink_status(path).type() != type) {
        throw std::runtime_error("unexpected template path type: " + path.string());
    }
}

void writeMeta(fs::path const& path, ArenaTemplateMeta const& meta) {
    auto tmp = path;
    tmp += ".tmp";
    if (fs::exists(fs::symlink_status(tmp))) throw std::runtime_error("template metadata staging file already exists");
    try {
        std::ofstream file(tmp, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file << nlohmann::json(meta).dump(2) << '\n';
        file.close();
        replaceFile(tmp, path);
    } catch (...) {
        std::error_code ignored;
        fs::remove(tmp, ignored);
        throw;
    }
}

sgpk::PaletteItem paletteItem(Block const& block) {
    sgpk::PaletteItem result{block.getTypeName(), {}};
    auto const& tag = block.mSerializationId.get();
    if (!tag.contains("states")) return result;
    for (auto const& [key, value] : tag.at("states").get<CompoundTag>()) {
        switch (value.get().getId()) {
        case Tag::Type::Byte:   result.states.push_back({key, std::to_string(static_cast<std::int8_t>(value)), 1}); break;
        case Tag::Type::Int:    result.states.push_back({key, std::to_string(static_cast<int>(value)), 3}); break;
        case Tag::Type::String: result.states.push_back({key, std::string(static_cast<std::string_view>(value)), 8}); break;
        default: throw std::runtime_error("unsupported SGPK block-state type in " + result.name + ": " + key);
        }
    }
    return result;
}

int toBlockCoord(float value) {
    double const floor = std::floor(static_cast<double>(value));
    if (!std::isfinite(floor) || floor < (std::numeric_limits<int>::min)()
        || floor > (std::numeric_limits<int>::max)()) {
        throw std::invalid_argument("invalid world coordinate in template selection");
    }
    return static_cast<int>(floor);
}

int span(int lo, int hi) {
    auto const result = static_cast<std::int64_t>(hi) - lo + 1;
    if (result > (std::numeric_limits<int>::max)()) throw std::invalid_argument("template selection span is too large");
    return static_cast<int>(result);
}

} // namespace

bool TemplateStore::loadAll(fs::path const& templatesDir, std::string* outError) {
    if (outError) outError->clear();
    std::lock_guard writer(mWriterMutex);
    try {
        if (templatesDir.empty()) throw std::invalid_argument("template directory is empty");
        auto directory = fs::absolute(templatesDir).lexically_normal();
        decltype(mTemplates) parsed;
        std::string errors;
        if (fs::exists(fs::symlink_status(directory))) {
            requirePlain(directory, fs::file_type::directory);
            std::vector<fs::path> entries;
            for (auto const& entry : fs::directory_iterator(directory)) entries.push_back(entry.path());
            auto const revisions = directory / ".room-revisions";
            // loadAll runs before room runtime starts; orphaned pins from a crash are not world data.
            if (fs::symlink_status(revisions).type() == fs::file_type::directory) {
                for (auto const& file : fs::directory_iterator(revisions)) {
                    auto const stem = file.path().stem().string();
                    if (file.symlink_status().type() == fs::file_type::regular && file.path().extension() == ".sgpk"
                        && stem.size() == 36 && arena_detail::isTemplateId(stem)) {
                        std::error_code ignored;
                        fs::remove(file.path(), ignored);
                    }
                }
            }
            for (auto const& entry : entries) {
                auto id = entry.filename().string();
                auto candidate = entry;
                bool const previous = id.starts_with('.') && id.ends_with(".previous");
                if (previous) {
                    id = id.substr(1, id.size() - sizeof(".previous"));
                    if (!arena_detail::isTemplateId(id)) continue;
                    candidate = directory / id;
                    if (fs::exists(fs::symlink_status(candidate))) continue;
                }
                if (!arena_detail::isTemplateId(id)) continue;
                try {
                    requirePlain(entry, fs::file_type::directory);
                    auto const path = entry / "template.json";
                    requirePlain(path, fs::file_type::regular);
                    requirePlain(entry / (id + ".sgpk"), fs::file_type::regular);
                    std::ifstream file(path, std::ios::binary);
                    auto meta = nlohmann::json::parse(file).get<ArenaTemplateMeta>();
                    file.close();
                    if (previous && meta.id == id) fs::rename(entry, candidate);
                    if (meta.id != id || !parsed.try_emplace(idKey(id), std::move(meta)).second) {
                        throw std::runtime_error("template ID does not match its directory or is a duplicate");
                    }
                } catch (std::exception const& ex) {
                    if (!errors.empty()) errors += '\n';
                    errors += id + ": " + ex.what();
                }
            }
        }
        std::lock_guard lock(mMutex);
        mTemplates.swap(parsed);
        mDirectory = std::move(directory);
        return errors.empty() || report(outError, std::move(errors));
    } catch (std::exception const& ex) {
        return report(outError, ex.what());
    }
}

std::vector<ArenaTemplateMeta> TemplateStore::listTemplates() const {
    std::lock_guard lock(mMutex);
    std::vector<ArenaTemplateMeta> result;
    result.reserve(mTemplates.size());
    for (auto const& [_, meta] : mTemplates) result.push_back(meta);
    return result;
}

std::optional<ArenaTemplateMeta> TemplateStore::getTemplate(std::string_view id) const {
    std::lock_guard lock(mMutex);
    auto const it = mTemplates.find(idKey(id));
    if (it == mTemplates.end()) return std::nullopt;
    return it->second;
}

std::optional<fs::path> TemplateStore::sgpkPath(std::string_view id) const {
    std::lock_guard lock(mMutex);
    auto const it = mTemplates.find(idKey(id));
    if (it == mTemplates.end()) return std::nullopt;
    return mDirectory / it->second.id / (it->second.id + ".sgpk");
}

bool TemplateStore::saveTemplateMeta(ArenaTemplateMeta const& meta, std::string* outError) {
    if (!meta.validate(outError)) return false;
    std::lock_guard writer(mWriterMutex);
    std::lock_guard lock(mMutex);
    try {
        auto const it = mTemplates.find(idKey(meta.id));
        if (it == mTemplates.end() || it->second.id != meta.id) {
            throw std::invalid_argument("capture a template before saving its metadata");
        }
        auto const& old = it->second;
        if (old.sizeX != meta.sizeX || old.sizeY != meta.sizeY || old.sizeZ != meta.sizeZ
            || old.containerRelPositions != meta.containerRelPositions) {
            throw std::invalid_argument("template dimensions and container index can only be changed by recapture");
        }
        auto updated = meta;
        auto const directory = mDirectory / meta.id;
        requirePlain(directory, fs::file_type::directory);
        requirePlain(directory / (meta.id + ".sgpk"), fs::file_type::regular);
        writeMeta(directory / "template.json", updated);
        it->second = std::move(updated);
        return true;
    } catch (std::exception const& ex) {
        return report(outError, ex.what());
    }
}

bool TemplateStore::setMaintenance(std::string const& id, bool maintenance, std::string& error) {
    std::lock_guard writer(mWriterMutex);
    std::lock_guard lock(mMutex);
    auto const it = mTemplates.find(idKey(id));
    if (it == mTemplates.end()) return report(&error, "unknown template ID");
    try {
        auto updated = it->second;
        updated.maintenance = maintenance;
        auto const directory = mDirectory / updated.id;
        requirePlain(directory, fs::file_type::directory);
        writeMeta(directory / "template.json", updated);
        it->second = std::move(updated);
        return true;
    } catch (std::exception const& ex) {
        return report(&error, ex.what());
    }
}

std::optional<fs::path> TemplateStore::pinRevision(std::string_view id, std::string_view roomId, ArenaTemplateMeta& meta, std::string& error) const {
    std::lock_guard lock(mMutex); // Excludes the directory rename during publication.
    try {
        auto const it = mTemplates.find(idKey(id));
        if (it == mTemplates.end() || !arena_detail::isTemplateId(roomId)) throw std::invalid_argument("invalid map revision identity");
        meta = it->second;
        auto const& actual = meta.id;
        auto const source = mDirectory / actual / (actual + ".sgpk");
        requirePlain(source, fs::file_type::regular);
        auto const revisions = mDirectory / ".room-revisions";
        fs::create_directory(revisions);
        requirePlain(revisions, fs::file_type::directory);
        auto const pinned = revisions / (std::string(roomId) + ".sgpk");
        std::error_code linkError;
        fs::create_hard_link(source, pinned, linkError);
        if (linkError) fs::copy_file(source, pinned); // No overwrite if a name is unexpectedly in use.
        return pinned;
    } catch (std::exception const& ex) {
        error = ex.what();
        return std::nullopt;
    }
}

std::optional<TemplateStore::Capture> TemplateStore::captureWorldRegion(
    BlockSource& source, ArenaBounds const& bounds, ArenaTemplateMeta const& meta, std::string& outError
) {
    outError.clear();
    try {
        if (!bounds.enabled || static_cast<int>(source.getDimensionId()) != bounds.dimension) {
            throw std::invalid_argument("template selection must be enabled and in the supplied dimension");
        }
        BlockPos lo{toBlockCoord(bounds.minX), toBlockCoord(bounds.minY), toBlockCoord(bounds.minZ)};
        BlockPos hi{toBlockCoord(bounds.maxX), toBlockCoord(bounds.maxY), toBlockCoord(bounds.maxZ)};
        if (lo.x > hi.x) std::swap(lo.x, hi.x);
        if (lo.y > hi.y) std::swap(lo.y, hi.y);
        if (lo.z > hi.z) std::swap(lo.z, hi.z);
        auto captured = meta;
        captured.sizeX = span(lo.x, hi.x);
        captured.sizeY = span(lo.y, hi.y);
        captured.sizeZ = span(lo.z, hi.z);
        captured.containerRelPositions.clear();
        if (!captured.validate(&outError)) return std::nullopt;
        if (lo.y < source.getMinHeight() || hi.y >= source.getMaxHeight() || !source.areChunksFullyLoaded(lo, hi)) {
            throw std::runtime_error("template bounds exceed build height or contain unloaded chunks");
        }

        sgpk::StructureInput input;
        input.name = captured.id;
        input.size[0] = captured.sizeX;
        input.size[1] = captured.sizeY;
        input.size[2] = captured.sizeZ;
        constexpr auto maxCells = (std::numeric_limits<std::uint32_t>::max)();
        auto const plane = static_cast<std::uint64_t>(captured.sizeY) * captured.sizeZ;
        if (plane > maxCells / static_cast<unsigned>(captured.sizeX)) {
            throw std::invalid_argument("selection exceeds the SGPK auxiliary cell-index limit");
        }
        input.grid.assign(static_cast<std::size_t>(input.volume()), -1);
        input.palette.push_back({"minecraft:air", {}});
        std::unordered_map<Block const*, std::int32_t> paletteIds;
        auto const resolve = [&](Block const& block) {
            auto const it = paletteIds.find(&block);
            if (it != paletteIds.end()) return it->second;
            if (input.palette.size() >= (std::numeric_limits<std::uint16_t>::max)()) {
                throw std::runtime_error("too many distinct block states for SGPK");
            }
            auto const id = static_cast<std::int32_t>(input.palette.size());
            input.palette.push_back(paletteItem(block));
            paletteIds.emplace(&block, id);
            return id;
        };
        SaveContext const save{SaveContext::SaveUseCase::SaveToDisk};
        for (int x = 0; x < captured.sizeX; ++x) {
            for (int y = 0; y < captured.sizeY; ++y) {
                for (int z = 0; z < captured.sizeZ; ++z) {
                    BlockPos const pos{lo.x + x, lo.y + y, lo.z + z};
                    auto const cell = zyxIndex(x, y, z, captured.sizeY, captured.sizeZ);
                    if (auto const& block = source.getBlock(pos); !block.isAir()) input.grid[cell] = resolve(block);
                    if (auto const& liquid = source.getExtraBlock(pos); !liquid.isAir()) {
                        input.liquids.push_back({static_cast<std::uint32_t>(cell), static_cast<std::uint32_t>(resolve(liquid))});
                    }
                    if (auto const* actor = std::as_const(source).getBlockEntity(pos)) {
                        auto const* main = actor->_getMainComponent();
                        if ((main && main->getContainer()) || (actor->mContainer.get() && actor->mContainer->mContainer.get())) {
                            captured.containerRelPositions.push_back({x, y, z});
                        }
                        CompoundTag nbt;
                        if (!actor->save(nbt, save)) throw std::runtime_error("cannot capture a block actor's NBT");
                        auto const bytes = nbt.toBinaryNbt(true);
                        input.blockEntities.push_back({cell, {bytes.begin(), bytes.end()}});
                    }
                }
            }
        }

        return Capture{std::move(captured), std::move(input)};
    } catch (std::exception const& ex) {
        report(&outError, ex.what());
        return std::nullopt;
    }
}

bool TemplateStore::captureWorldRegionToTemplate(
    BlockSource& source, ArenaBounds const& bounds, ArenaTemplateMeta const& meta, std::string& outError
) {
    auto capture = captureWorldRegion(source, bounds, meta, outError);
    return capture && saveCapture(std::move(*capture), outError);
}

bool TemplateStore::saveCapture(Capture capture, std::string& outError) {
    auto& captured = capture.meta;
    auto const& input = capture.structure;
    if (!captured.validate(&outError)) return false;
    try {
        if (input.name != captured.id || input.size[0] != captured.sizeX || input.size[1] != captured.sizeY
            || input.size[2] != captured.sizeZ) {
            throw std::invalid_argument("captured SGPK dimensions or identity differ from its metadata");
        }
        std::lock_guard writer(mWriterMutex);
        if (mDirectory.empty()) throw std::logic_error("loadAll must configure the template directory first");
        auto const key = idKey(captured.id);
        auto const old = mTemplates.find(key);
        if (old != mTemplates.end()) {
            if (old->second.id != captured.id) throw std::invalid_argument("template ID differs only by case from an existing template");
            captured.maintenance = old->second.maintenance;
            captured.allowExplosionDestroy = old->second.allowExplosionDestroy;
            captured.allowGlassBreak = old->second.allowGlassBreak;
        }
        auto const directory = mDirectory / captured.id;
        auto const staging = mDirectory / ("." + captured.id + ".capture");
        fs::create_directories(mDirectory);
        requirePlain(mDirectory, fs::file_type::directory);
        bool const replacing = fs::exists(fs::symlink_status(directory));
        if (replacing) requirePlain(directory, fs::file_type::directory);
        if (!fs::create_directory(staging)) throw std::runtime_error("template capture staging path already exists");
        auto const name = captured.id + ".sgpk";
        try {
            if (!saveTemplateSgpk(staging / name, input, &outError)) throw std::runtime_error(outError);
            writeMeta(staging / "template.json", captured);
            std::lock_guard lock(mMutex);
            if (replacing) {
                // Stage and preserve the old pair until activation succeeds. A detached .previous directory is
                // retained if rollback itself is prevented by external filesystem interference.
                auto const previous = mDirectory / ("." + captured.id + ".previous");
                fs::rename(directory, previous);
                try {
                    fs::rename(staging, directory);
                } catch (...) {
                    fs::rename(previous, directory);
                    throw;
                }
                std::error_code ignored;
                fs::remove(previous / name, ignored);
                fs::remove(previous / "template.json", ignored);
                fs::remove(previous, ignored);
            } else {
                fs::rename(staging, directory);
            }
            mTemplates.insert_or_assign(key, std::move(captured));
        } catch (...) {
            std::error_code ignored;
            fs::remove_all(staging, ignored);
            throw;
        }
        return true;
    } catch (std::exception const& ex) {
        return report(&outError, ex.what());
    }
}

bool TemplateStore::deleteTemplate(std::string_view id, std::string* outError) {
    if (outError) outError->clear();
    std::lock_guard writer(mWriterMutex);
    std::lock_guard lock(mMutex);
    try {
        auto const it = mTemplates.find(idKey(id));
        if (it == mTemplates.end()) return report(outError, "unknown template ID");
        auto const actualId = it->second.id;
        auto const directory = mDirectory / actualId;
        auto const deleted = mDirectory / ("." + actualId + ".deleted");
        requirePlain(directory, fs::file_type::directory);
        fs::rename(directory, deleted);
        mTemplates.erase(it);
        // The rename commits the logical deletion. Preserve unexpected operator files in the hidden tombstone.
        std::error_code ignored;
        fs::remove(deleted / (actualId + ".sgpk"), ignored);
        fs::remove(deleted / "template.json", ignored);
        fs::remove(deleted, ignored);
        return true;
    } catch (std::exception const& ex) {
        return report(outError, ex.what());
    }
}

} // namespace gamemod_tacz

#pragma once

#include "arena/TemplateTypes.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace gamemod_tacz {

// Arena exports contain exactly one structure. These functions never touch the game world.
[[nodiscard]] std::shared_ptr<CompactBuildPlan const>
loadAndCompileBuildPlan(std::filesystem::path const& sgpkPath, std::string* outError = nullptr);

[[nodiscard]] bool saveTemplateSgpk(
    std::filesystem::path const& sgpkPath,
    sgpk::StructureInput const&  input,
    std::string*                 outError = nullptr
);

class TemplatePlanCache {
public:
    // Capacity 0 disables caching. Already returned plans remain valid after eviction.
    explicit TemplatePlanCache(std::size_t capacity = 8) noexcept : mCapacity(capacity) {}

    [[nodiscard]] std::shared_ptr<CompactBuildPlan const> getOrLoad(
        std::string_view             templateId,
        std::filesystem::path const& sgpkPath,
        std::string*                 outError = nullptr
    );
    void clear();
    [[nodiscard]] std::size_t size() const;

private:
    struct FileStamp {
        std::filesystem::file_time_type mtime;
        std::uintmax_t                   bytes{};
        bool operator==(FileStamp const&) const = default;
    };

    struct Entry {
        std::string                             templateId;
        std::filesystem::path                   path;
        FileStamp                               stamp;
        std::shared_ptr<CompactBuildPlan const> plan;
    };

    [[nodiscard]] static FileStamp statFile(std::filesystem::path const& path);

    std::size_t                                          mCapacity;
    mutable std::mutex                                  mMutex;
    std::list<Entry>                                    mLru;
    std::unordered_map<std::string, decltype(mLru)::iterator> mById;
    std::uint64_t                                       mGeneration{};
};

} // namespace gamemod_tacz

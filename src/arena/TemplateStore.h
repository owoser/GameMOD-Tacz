#pragma once

#include "arena/TemplateTypes.h"
#include "core/Types.h"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class BlockSource;

namespace gamemod_tacz {

class TemplateStore {
public:
    // Loads the valid entries even if an invalid entry is reported. The directory need not yet exist.
    [[nodiscard]] bool loadAll(std::filesystem::path const& templatesDir, std::string* outError = nullptr);
    [[nodiscard]] std::vector<ArenaTemplateMeta> listTemplates() const;
    [[nodiscard]] std::optional<ArenaTemplateMeta> getTemplate(std::string_view id) const;
    [[nodiscard]] std::optional<std::filesystem::path> sgpkPath(std::string_view id) const;
    [[nodiscard]] bool saveTemplateMeta(ArenaTemplateMeta const& meta, std::string* outError = nullptr);
    [[nodiscard]] bool setMaintenance(std::string const& id, bool maintenance, std::string& error);
    [[nodiscard]] std::optional<std::filesystem::path> pinRevision(std::string_view id, std::string_view roomId,
                                                                   ArenaTemplateMeta& meta, std::string& error) const;

    struct Capture {
        ArenaTemplateMeta meta;
        sgpk::StructureInput structure;
    };
    // Main-thread world access. Bounds are inclusive and must already be loaded. Input points are relative.
    [[nodiscard]] static std::optional<Capture> captureWorldRegion(
        BlockSource& source, ArenaBounds const& bounds, ArenaTemplateMeta const& meta, std::string& outError
    );
    // Pure encoding/filesystem work; the captured value can be moved to a background worker.
    [[nodiscard]] bool saveCapture(Capture capture, std::string& outError);
    // Synchronous convenience wrapper; use the split APIs to keep SGPK encoding off the tick thread.
    [[nodiscard]] bool captureWorldRegionToTemplate(
        BlockSource& source, ArenaBounds const& bounds, ArenaTemplateMeta const& meta, std::string& outError
    );
    [[nodiscard]] bool deleteTemplate(std::string_view id, std::string* outError = nullptr);

private:
    // Keep catalog reads independent of SGPK encoding on the capture worker.
    std::mutex mWriterMutex;
    mutable std::mutex mMutex;
    std::filesystem::path mDirectory;
    std::map<std::string, ArenaTemplateMeta, std::less<>> mTemplates;
};

} // namespace gamemod_tacz

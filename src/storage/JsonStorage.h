#pragma once

#include "armory/LoadoutTypes.h"
#include "room/RoomTypes.h"

#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gamemod_tacz::JsonStorage {

[[nodiscard]] std::filesystem::path utf8ToPath(std::string_view utf8);
[[nodiscard]] std::string           pathToUtf8(std::filesystem::path const& path);
[[nodiscard]] std::string           sanitizeFilename(std::string_view name);
[[nodiscard]] std::filesystem::path
getRoomFilePath(std::filesystem::path const& roomsDir, std::string_view roomId);

[[nodiscard]] bool writeJsonAtomic(
    std::filesystem::path const& path,
    nlohmann::json const&        data,
    std::string*                 outError = nullptr
);

[[nodiscard]] std::optional<nlohmann::json>
readJsonFile(std::filesystem::path const& path, std::string* outError = nullptr);

[[nodiscard]] std::vector<RoomConfig>
loadAllRooms(std::filesystem::path const& roomsDir, std::vector<std::string>* outErrors = nullptr);

[[nodiscard]] bool saveRoom(
    std::filesystem::path const& roomsDir,
    RoomConfig const&            room,
    std::string*                 outError = nullptr
);

[[nodiscard]] bool deleteRoomFile(
    std::filesystem::path const& roomsDir,
    std::string const&           roomId,
    std::string*                 outError = nullptr
);

[[nodiscard]] ArmoryData
loadArmory(std::filesystem::path const& path, std::string* outError = nullptr);

[[nodiscard]] bool saveArmory(
    std::filesystem::path const& path,
    ArmoryData const&            data,
    std::string*                 outError = nullptr
);

[[nodiscard]] KitsData
loadKits(std::filesystem::path const& path, std::string* outError = nullptr);

[[nodiscard]] bool saveKits(
    std::filesystem::path const& path,
    KitsData const&              data,
    std::string*                 outError = nullptr
);

} // namespace gamemod_tacz::JsonStorage

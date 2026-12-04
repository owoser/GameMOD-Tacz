#include "storage/JsonStorage.h"

#include "core/Types.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <system_error>

namespace gamemod_tacz::JsonStorage {

namespace {

void setError(std::string* outError, std::string msg) {
    if (outError != nullptr) {
        *outError = std::move(msg);
    }
}

[[nodiscard]] bool isForbiddenFilenameChar(unsigned char ch) noexcept {
    if (ch < 0x20u || ch == 0x7Fu) {
        return true;
    }
    switch (ch) {
    case '<':
    case '>':
    case ':':
    case '"':
    case '/':
    case '\\':
    case '|':
    case '?':
    case '*':
        return true;
    default:
        return false;
    }
}

[[nodiscard]] bool isWindowsReservedDeviceName(std::string_view stem) {
    auto const lower = detail::toAsciiLower(stem);
    static constexpr std::array<std::string_view, 22> kReserved{
        "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
        "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    };
    return std::find(kReserved.begin(), kReserved.end(), lower) != kReserved.end();
}

} // namespace

std::filesystem::path utf8ToPath(std::string_view utf8) {
    std::u8string u8(utf8.size(), u8'\0');
    if (!utf8.empty()) {
        std::memcpy(u8.data(), utf8.data(), utf8.size());
    }
    return std::filesystem::path(u8);
}

std::string pathToUtf8(std::filesystem::path const& path) {
    auto const u8 = path.u8string();
    return std::string(reinterpret_cast<char const*>(u8.data()), u8.size());
}

std::string sanitizeFilename(std::string_view name) {
    std::string out;
    out.reserve(name.size());

    for (char const ch : name) {
        auto const uch = static_cast<unsigned char>(ch);
        if (isForbiddenFilenameChar(uch)) {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }

    // Trim leading spaces/tabs and trailing spaces/dots (Windows forbids trailing dots or spaces).
    while (!out.empty() && (out.front() == ' ' || out.front() == '\t')) {
        out.erase(out.begin());
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t' || out.back() == '.')) {
        out.pop_back();
    }

    if (out.empty() || out == "." || out == "..") {
        return "room";
    }

    size_t const           dotPos = out.find('.');
    std::string_view const stem   = (dotPos == std::string::npos) ? std::string_view(out) : std::string_view(out).substr(0, dotPos);
    if (isWindowsReservedDeviceName(stem)) {
        out.insert(out.begin(), '_');
    }

    return out;
}

std::filesystem::path getRoomFilePath(std::filesystem::path const& roomsDir, std::string_view roomId) {
    std::string const safeName = sanitizeFilename(roomId) + ".json";
    return roomsDir / utf8ToPath(safeName);
}

bool writeJsonAtomic(std::filesystem::path const& path, nlohmann::json const& data, std::string* outError) {
    std::error_code ec;
    auto const      parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            setError(outError, "Failed to create directory '" + pathToUtf8(parent) + "': " + ec.message());
            return false;
        }
    }

    std::string payload;
    try {
        payload = data.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        payload.push_back('\n');
    } catch (std::exception const& ex) {
        setError(outError, std::string("Failed to serialize JSON: ") + ex.what());
        return false;
    }

    std::filesystem::path tmpPath = path;
    tmpPath += ".tmp";

    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            setError(outError, "Failed to open temporary file for writing: " + pathToUtf8(tmpPath));
            return false;
        }
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmpPath, ec);
            setError(outError, "Failed to write temporary JSON file: " + pathToUtf8(tmpPath));
            return false;
        }
        ofs.close();
        if (ofs.fail()) {
            std::filesystem::remove(tmpPath, ec);
            setError(outError, "Failed to close temporary JSON file: " + pathToUtf8(tmpPath));
            return false;
        }
    }

    ec.clear();
    std::filesystem::rename(tmpPath, path, ec);
    if (!ec) {
        return true;
    }

    // Fallback when target already exists on a filesystem where rename does not overwrite directly.
    std::error_code existsEc;
    bool const      targetExists = std::filesystem::exists(path, existsEc);
    if (!targetExists) {
        std::error_code cleanupEc;
        std::filesystem::remove(tmpPath, cleanupEc);
        setError(outError, "Failed to rename temp file to '" + pathToUtf8(path) + "': " + ec.message());
        return false;
    }

    std::filesystem::path bakPath = path;
    bakPath += ".bak";
    std::error_code bakEc;
    std::filesystem::remove(bakPath, bakEc);

    std::error_code moveOldEc;
    std::filesystem::rename(path, bakPath, moveOldEc);
    if (moveOldEc) {
        // Last-resort remove + rename.
        std::error_code rmEc;
        std::filesystem::remove(path, rmEc);
        if (rmEc) {
            std::error_code cleanupEc;
            std::filesystem::remove(tmpPath, cleanupEc);
            setError(outError, "Failed to replace '" + pathToUtf8(path) + "': " + rmEc.message());
            return false;
        }
        std::error_code retryEc;
        std::filesystem::rename(tmpPath, path, retryEc);
        if (retryEc) {
            std::error_code cleanupEc;
            std::filesystem::remove(tmpPath, cleanupEc);
            setError(outError, "Failed to rename temp file to '" + pathToUtf8(path) + "': " + retryEc.message());
            return false;
        }
        return true;
    }

    std::error_code replaceEc;
    std::filesystem::rename(tmpPath, path, replaceEc);
    if (replaceEc) {
        std::error_code restoreEc;
        std::filesystem::rename(bakPath, path, restoreEc);
        std::error_code cleanupEc;
        std::filesystem::remove(tmpPath, cleanupEc);
        setError(outError, "Failed to replace '" + pathToUtf8(path) + "': " + replaceEc.message());
        return false;
    }

    std::error_code removeBakEc;
    std::filesystem::remove(bakPath, removeBakEc);
    return true;
}

std::optional<nlohmann::json> readJsonFile(std::filesystem::path const& path, std::string* outError) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        setError(outError, "JSON file does not exist: " + pathToUtf8(path));
        return std::nullopt;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        setError(outError, "Failed to open JSON file: " + pathToUtf8(path));
        return std::nullopt;
    }

    nlohmann::json parsed = nlohmann::json::parse(ifs, nullptr, false, true);
    if (parsed.is_discarded()) {
        setError(outError, "Invalid JSON syntax in file: " + pathToUtf8(path));
        return std::nullopt;
    }

    return parsed;
}

std::vector<RoomConfig> loadAllRooms(std::filesystem::path const& roomsDir, std::vector<std::string>* outErrors) {
    std::vector<RoomConfig> rooms;
    std::error_code         ec;
    if (!std::filesystem::exists(roomsDir, ec) || !std::filesystem::is_directory(roomsDir, ec)) {
        return rooms;
    }

    for (auto const& entry : std::filesystem::directory_iterator(roomsDir, ec)) {
        if (ec) {
            if (outErrors != nullptr) {
                outErrors->push_back("Directory iteration error in '" + pathToUtf8(roomsDir) + "': " + ec.message());
            }
            break;
        }
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || fileEc) {
            continue;
        }

        auto const& filePath = entry.path();
        auto const  ext      = detail::toAsciiLower(pathToUtf8(filePath.extension()));
        if (ext != ".json") {
            continue;
        }

        std::string readErr;
        auto        jsonOpt = readJsonFile(filePath, &readErr);
        if (!jsonOpt.has_value()) {
            if (outErrors != nullptr) {
                outErrors->push_back(readErr);
            }
            continue;
        }
        if (!jsonOpt->is_object()) {
            if (outErrors != nullptr) {
                outErrors->push_back("Room JSON root is not an object: " + pathToUtf8(filePath));
            }
            continue;
        }

        RoomConfig cfg = jsonOpt->get<RoomConfig>();
        if (cfg.id.empty()) {
            cfg.id = pathToUtf8(filePath.stem());
        }
        if (cfg.displayName.empty()) {
            cfg.displayName = cfg.id;
        }
        rooms.push_back(std::move(cfg));
    }

    std::sort(rooms.begin(), rooms.end(), [](RoomConfig const& a, RoomConfig const& b) { return a.id < b.id; });
    return rooms;
}

bool saveRoom(std::filesystem::path const& roomsDir, RoomConfig const& room, std::string* outError) {
    if (room.id.empty()) {
        setError(outError, "Cannot save room with empty id");
        return false;
    }
    auto const     filePath = getRoomFilePath(roomsDir, room.id);
    nlohmann::json j        = room;
    return writeJsonAtomic(filePath, j, outError);
}

bool deleteRoomFile(std::filesystem::path const& roomsDir, std::string const& roomId, std::string* outError) {
    if (roomId.empty()) {
        setError(outError, "Cannot delete room with empty id");
        return false;
    }

    std::error_code ec;
    auto const      directPath = getRoomFilePath(roomsDir, roomId);
    if (std::filesystem::exists(directPath, ec) && !ec) {
        bool const removed = std::filesystem::remove(directPath, ec);
        if (ec) {
            setError(outError, "Failed to delete room file '" + pathToUtf8(directPath) + "': " + ec.message());
            return false;
        }
        return removed;
    }

    // Fallback scan in case the file was manually renamed on disk.
    ec.clear();
    if (std::filesystem::exists(roomsDir, ec) && std::filesystem::is_directory(roomsDir, ec)) {
        for (auto const& entry : std::filesystem::directory_iterator(roomsDir, ec)) {
            if (ec) {
                break;
            }
            std::error_code fileEc;
            if (!entry.is_regular_file(fileEc) || fileEc) {
                continue;
            }
            auto const& filePath = entry.path();
            if (detail::toAsciiLower(pathToUtf8(filePath.extension())) != ".json") {
                continue;
            }
            auto jsonOpt = readJsonFile(filePath, nullptr);
            if (!jsonOpt.has_value() || !jsonOpt->is_object()) {
                continue;
            }
            auto const it = jsonOpt->find("id");
            if (it != jsonOpt->end() && it->is_string() && it->get<std::string>() == roomId) {
                std::error_code rmEc;
                bool const      removed = std::filesystem::remove(filePath, rmEc);
                if (rmEc) {
                    setError(outError, "Failed to delete room file '" + pathToUtf8(filePath) + "': " + rmEc.message());
                    return false;
                }
                return removed;
            }
        }
    }

    setError(outError, "Room file not found for id: " + roomId);
    return false;
}

ArmoryData loadArmory(std::filesystem::path const& path, std::string* outError) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return ArmoryData{};
    }
    auto jsonOpt = readJsonFile(path, outError);
    if (!jsonOpt.has_value()) {
        return ArmoryData{};
    }
    if (!jsonOpt->is_object()) {
        setError(outError, "Armory JSON root is not an object: " + pathToUtf8(path));
        return ArmoryData{};
    }
    return jsonOpt->get<ArmoryData>();
}

bool saveArmory(std::filesystem::path const& path, ArmoryData const& data, std::string* outError) {
    nlohmann::json j = data;
    return writeJsonAtomic(path, j, outError);
}

KitsData loadKits(std::filesystem::path const& path, std::string* outError) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        return KitsData{};
    }
    auto jsonOpt = readJsonFile(path, outError);
    if (!jsonOpt.has_value()) {
        return KitsData{};
    }
    if (!jsonOpt->is_object()) {
        setError(outError, "Kits JSON root is not an object: " + pathToUtf8(path));
        return KitsData{};
    }
    return jsonOpt->get<KitsData>();
}

bool saveKits(std::filesystem::path const& path, KitsData const& data, std::string* outError) {
    nlohmann::json j = data;
    return writeJsonAtomic(path, j, outError);
}

} // namespace gamemod_tacz::JsonStorage

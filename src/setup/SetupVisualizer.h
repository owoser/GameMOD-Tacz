#pragma once

#include "room/RoomTypes.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

class SetupVisualizer {
public:
    static SetupVisualizer& getInstance();

    void refresh(std::string const& opUuid, std::string const& opName, RoomConfig const& draft);
    void clear(std::string const& opUuid);
    void clearAll();

private:
    SetupVisualizer() = default;

    struct RenderHandleSet {
        std::vector<int64_t> hologramIds;
        std::vector<int64_t> shapeIds;
    };

    std::unordered_map<std::string, RenderHandleSet> mHandles;
};

} // namespace gamemod_tacz

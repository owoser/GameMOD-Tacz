#pragma once

#include "room/RoomTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gamemod_tacz {

[[nodiscard]] std::string_view pointRoleLabel(PointRole role) noexcept;

class SetupVisualizer {
public:
    static SetupVisualizer& getInstance();

    void refresh(
        std::string const& opUuid,
        std::string const& opName,
        RoomConfig const& draft,
        std::optional<Location> const& cornerA,
        std::optional<Location> const& cornerB = std::nullopt
    );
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

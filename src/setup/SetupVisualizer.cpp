#include "setup/SetupVisualizer.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"

#include <array>
#include <cmath>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

struct RoleStyle {
    PointRole role;
    std::string_view label;
    std::string_view color;
    float r;
    float g;
    float b;
};

constexpr std::array kRoleStyles{
    RoleStyle{PointRole::RedSpawn,     "红队出生点", "§c", 0.95f, 0.2f,  0.2f},
    RoleStyle{PointRole::BlueSpawn,    "蓝队出生点", "§9", 0.2f,  0.45f, 1.0f},
    RoleStyle{PointRole::NeutralSpawn, "中立出生点", "§a", 0.2f,  0.95f, 0.4f},
    RoleStyle{PointRole::CaptureA,     "据点 A",     "§d", 0.95f, 0.3f,  0.95f},
    RoleStyle{PointRole::CaptureB,     "据点 B",     "§5", 0.65f, 0.3f,  0.95f},
    RoleStyle{PointRole::CaptureC,     "据点 C",     "§b", 0.3f,  0.85f, 1.0f},
    RoleStyle{PointRole::BombSiteA,    "爆破点 A",   "§6", 1.0f,  0.55f, 0.1f},
    RoleStyle{PointRole::BombSiteB,    "爆破点 B",   "§e", 1.0f,  0.85f, 0.15f},
};

void spawnPointMarker(
    std::string const&    opName,
    Location const&       loc,
    std::string const&    label,
    float                 r,
    float                 g,
    float                 b,
    std::vector<int64_t>& outHolos,
    std::vector<int64_t>& outShapes
) {
    auto& holo   = HologramLibFacade::getInstance();
    auto* texts  = holo.holograms();
    auto* shapes = holo.shapes();

    if (texts) {
        int64_t const hid = texts->create(loc.x, loc.y + 1.8f, loc.z);
        if (hid >= 0) {
            texts->setDimension(hid, loc.dimension);
            texts->addLine(hid, label);
            texts->setScale(hid, 1.0f);
            texts->setDepthTest(hid, false);
            texts->drawToPlayer(hid, opName);
            holo.trackHologram(hid);
            outHolos.push_back(hid);
        }
    }

    if (shapes) {
        // Ground marker box
        int64_t const boxId = shapes->createBox(
            loc.x - 0.4f,
            loc.y + 0.02f,
            loc.z - 0.4f,
            loc.x + 0.4f,
            loc.y + 0.15f,
            loc.z + 0.4f
        );
        if (boxId >= 0) {
            shapes->setDimension(boxId, loc.dimension);
            shapes->setColor(boxId, r, g, b, 0.9f);
            shapes->drawToPlayer(boxId, opName);
            holo.trackShape(boxId);
            outShapes.push_back(boxId);
        }

        // Facing arrow (Minecraft yaw: 0 = +Z, 90 = -X, 180 = -Z, -90 = +X)
        float const yawRad = loc.yaw * kDegToRad;
        float const dx     = -std::sin(yawRad) * 1.4f;
        float const dz     = std::cos(yawRad) * 1.4f;
        int64_t const arrowId = shapes->createArrow(
            loc.x,
            loc.y + 0.8f,
            loc.z,
            loc.x + dx,
            loc.y + 0.8f,
            loc.z + dz
        );
        if (arrowId >= 0) {
            shapes->setDimension(arrowId, loc.dimension);
            shapes->setColor(arrowId, r, g, b, 1.0f);
            shapes->drawToPlayer(arrowId, opName);
            holo.trackShape(arrowId);
            outShapes.push_back(arrowId);
        }
    }
}

void spawnCubeOutline(
    std::string const& opName,
    int dim,
    float minX, float minY, float minZ,
    float maxX, float maxY, float maxZ,
    float r, float g, float b, float a,
    std::vector<int64_t>& outShapes
) {
    auto& holo = HologramLibFacade::getInstance();
    auto* shapes = holo.shapes();
    if (!shapes) return;
    std::size_t const varyingAxes = (minX != maxX ? 1u : 0u) | (minY != maxY ? 2u : 0u)
                                  | (minZ != maxZ ? 4u : 0u);
    std::array<std::array<float, 3>, 8> vertices{};
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        vertices[i] = {
            i & 1 ? maxX : minX,
            i & 2 ? maxY : minY,
            i & 4 ? maxZ : minZ,
        };
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        if (i & ~varyingAxes) continue;
        auto const& [x1, y1, z1] = vertices[i];
        for (std::size_t axis : {1u, 2u, 4u}) {
            if ((i & axis) || !(varyingAxes & axis)) continue; // Draw each nonzero edge once.
            auto const& [x2, y2, z2] = vertices[i | axis];
            int64_t const id = shapes->createLine(x1, y1, z1, x2, y2, z2);
            if (id < 0) continue;
            shapes->setDimension(id, dim);
            shapes->setColor(id, r, g, b, a);
            shapes->drawToPlayer(id, opName);
            holo.trackShape(id);
            outShapes.push_back(id);
        }
    }
}

void spawnCornerBlockHighlight(
    std::string const& opName,
    Location const& corner,
    std::string const& tag,
    float r, float g, float b,
    std::vector<int64_t>& outHolos,
    std::vector<int64_t>& outShapes
) {
    float const bx = std::floor(corner.x);
    float const by = std::floor(corner.y);
    float const bz = std::floor(corner.z);
    spawnCubeOutline(opName, corner.dimension, bx, by, bz, bx + 1.0f, by + 1.0f, bz + 1.0f, r, g, b, 0.95f, outShapes);
    auto& holo = HologramLibFacade::getInstance();
    if (auto* texts = holo.holograms()) {
        int64_t const hid = texts->create(bx + 0.5f, by + 1.4f, bz + 0.5f);
        if (hid >= 0) {
            texts->setDimension(hid, corner.dimension);
            texts->addLine(hid, tag + " (" + std::to_string(static_cast<int>(bx)) + ", "
                + std::to_string(static_cast<int>(by)) + ", " + std::to_string(static_cast<int>(bz)) + ")");
            texts->setScale(hid, 1.0f);
            texts->setDepthTest(hid, false);
            texts->drawToPlayer(hid, opName);
            holo.trackHologram(hid);
            outHolos.push_back(hid);
        }
    }
}

void spawnBoundsOutline(
    std::string const& opName, ArenaBounds bounds, std::vector<int64_t>& outShapes
) {
    bounds.normalize();
    // Bounds are block-inclusive [min..max]; draw outer edges [min..max+1] so selected blocks are wrapped cleanly.
    spawnCubeOutline(
        opName, bounds.dimension,
        std::floor(bounds.minX), std::floor(bounds.minY), std::floor(bounds.minZ),
        std::floor(bounds.maxX) + 1.0f, std::floor(bounds.maxY) + 1.0f, std::floor(bounds.maxZ) + 1.0f,
        0.2f, 0.9f, 0.85f, 0.8f, outShapes
    );
}

} // namespace

std::string_view pointRoleLabel(PointRole role) noexcept {
    if (role == PointRole::Gather) return "集结区";
    for (auto const& style : kRoleStyles) {
        if (style.role == role) return style.label;
    }
    return "未知点位";
}

SetupVisualizer& SetupVisualizer::getInstance() {
    static SetupVisualizer instance;
    return instance;
}

void SetupVisualizer::refresh(
    std::string const& opUuid,
    std::string const& opName,
    RoomConfig const& draft,
    std::optional<Location> const& cornerA,
    std::optional<Location> const& cornerB
) {
    clear(opUuid);

    if (!ConfigManager::getInstance().get().hologramLib.enableSetupVisuals) return;
    auto& holo = HologramLibFacade::getInstance();
    if (!holo.isAvailable()) return;

    RenderHandleSet set{};

    if (draft.gatherPoint.has_value()) {
        spawnPointMarker(
            opName,
            *draft.gatherPoint,
            "§e[集结区] §f" + draft.displayName,
            1.0f,
            0.85f,
            0.15f,
            set.hologramIds,
            set.shapeIds
        );
    }

    for (auto const& style : kRoleStyles) {
        auto const& points = draft.getRolePoints(style.role);
        bool const numbered = points.size() > 1 || style.role == PointRole::RedSpawn || style.role == PointRole::BlueSpawn
                           || style.role == PointRole::NeutralSpawn;
        for (std::size_t i = 0; i < points.size(); ++i) {
            std::string label(style.color);
            label += '[';
            label += style.label;
            if (numbered) label += " #" + std::to_string(i + 1);
            label += ']';
            spawnPointMarker(opName, points[i], label, style.r, style.g, style.b, set.hologramIds, set.shapeIds);
        }
    }

    if (cornerA) {
        spawnCornerBlockHighlight(opName, *cornerA, "§6[角点 A]", 1.0f, 0.55f, 0.1f, set.hologramIds, set.shapeIds);
    }
    if (cornerB) {
        spawnCornerBlockHighlight(opName, *cornerB, "§b[角点 B]", 0.2f, 0.85f, 1.0f, set.hologramIds, set.shapeIds);
    }
    if (draft.bounds.enabled) spawnBoundsOutline(opName, draft.bounds, set.shapeIds);

    mHandles[opUuid] = std::move(set);
}

void SetupVisualizer::clear(std::string const& opUuid) {
    auto it = mHandles.find(opUuid);
    if (it == mHandles.end()) return;

    auto& holo = HologramLibFacade::getInstance();
    for (int64_t hid : it->second.hologramIds) {
        (void)holo.destroyTrackedHologram(hid);
    }
    for (int64_t sid : it->second.shapeIds) {
        (void)holo.destroyTrackedShape(sid);
    }
    mHandles.erase(it);
}

void SetupVisualizer::clearAll() {
    auto& holo = HologramLibFacade::getInstance();
    for (auto& [uuid, set] : mHandles) {
        for (int64_t hid : set.hologramIds) {
            (void)holo.destroyTrackedHologram(hid);
        }
        for (int64_t sid : set.shapeIds) {
            (void)holo.destroyTrackedShape(sid);
        }
    }
    mHandles.clear();
}

} // namespace gamemod_tacz

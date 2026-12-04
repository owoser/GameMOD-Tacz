#include "setup/SetupVisualizer.h"

#include "core/Config.h"
#include "integration/HologramLibFacade.h"

#include <cmath>

namespace gamemod_tacz {
namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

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

} // namespace

SetupVisualizer& SetupVisualizer::getInstance() {
    static SetupVisualizer instance;
    return instance;
}

void SetupVisualizer::refresh(std::string const& opUuid, std::string const& opName, RoomConfig const& draft) {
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

    auto const& redSpawns = draft.getRolePoints(PointRole::RedSpawn);
    for (size_t i = 0; i < redSpawns.size(); ++i) {
        spawnPointMarker(
            opName,
            redSpawns[i],
            "§c[红队出生点 #" + std::to_string(i + 1) + "]",
            0.95f,
            0.2f,
            0.2f,
            set.hologramIds,
            set.shapeIds
        );
    }

    auto const& blueSpawns = draft.getRolePoints(PointRole::BlueSpawn);
    for (size_t i = 0; i < blueSpawns.size(); ++i) {
        spawnPointMarker(
            opName,
            blueSpawns[i],
            "§9[蓝队出生点 #" + std::to_string(i + 1) + "]",
            0.2f,
            0.45f,
            1.0f,
            set.hologramIds,
            set.shapeIds
        );
    }

    auto const& neutralSpawns = draft.getRolePoints(PointRole::NeutralSpawn);
    for (size_t i = 0; i < neutralSpawns.size(); ++i) {
        spawnPointMarker(
            opName,
            neutralSpawns[i],
            "§a[中立出生点 #" + std::to_string(i + 1) + "]",
            0.2f,
            0.95f,
            0.4f,
            set.hologramIds,
            set.shapeIds
        );
    }

    if (draft.bounds.enabled) {
        if (auto* shapes = holo.shapes()) {
            int64_t const boundsId = shapes->createBox(
                draft.bounds.minX,
                draft.bounds.minY,
                draft.bounds.minZ,
                draft.bounds.maxX,
                draft.bounds.maxY,
                draft.bounds.maxZ
            );
            if (boundsId >= 0) {
                shapes->setDimension(boundsId, draft.bounds.dimension);
                shapes->setColor(boundsId, 0.2f, 0.9f, 0.85f, 0.7f);
                shapes->drawToPlayer(boundsId, opName);
                holo.trackShape(boundsId);
                set.shapeIds.push_back(boundsId);
            }
        }
    }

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

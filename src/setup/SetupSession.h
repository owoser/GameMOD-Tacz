#pragma once

#include "room/RoomTypes.h"
#include "ui/UiTypes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class BlockPos;
class Player;

namespace gamemod_tacz {

struct SetupUndoState {
    RoomConfig              draft;
    std::optional<Location> pendingBoundsCorner1;
};

struct SetupDraftSession {
    std::string                opUuid;
    std::string                opName;
    bool                       isEditingExisting = false;
    RoomConfig                 draft;
    std::vector<SetupUndoState> undoStack;
    std::optional<Location>    pendingBoundsCorner1;
    std::optional<uint64_t>     lastToolUseTick;
    std::size_t                 objectiveIndex = 0;
    uint64_t                    paramsFormToken = 0;
};

class SetupSessionManager {
public:
    static SetupSessionManager& getInstance();

    [[nodiscard]] bool isInSetup(std::string const& opUuid) const;
    [[nodiscard]] bool isRoomBeingEdited(std::string const& roomId) const;
    [[nodiscard]] std::optional<RoomConfig> getDraft(std::string const& opUuid) const;

    bool startNew(
        Player&            op,
        GameModeType       mode,
        std::string const& roomName,
        int                maxPlayers,
        int                minPlayers,
        int                countdownSec,
        int                waitTimeoutSec,
        std::string&       outError
    );

    bool startEdit(Player& op, RoomConfig const& existing, std::string& outError);

    // Returns true if the event was consumed by SetupSessionManager.
    bool handleBlockInteract(Player& op, BlockPos const& blockPos, uint64_t currentTick);
    // For a cancellable block attack event (not a completed block break).
    bool handleBlockAttack(Player& op, BlockPos const& blockPos, uint64_t currentTick);
    bool handleItemUse(Player& op, uint64_t currentTick);

    bool setPointManual(Player& op, PointRole role, Location const& loc, std::string& outError);
    bool undo(Player& op, std::string& outError);
    // Only the current setup form can apply its parameters. Legacy unscoped callbacks are rejected.
    bool applyParamsEdit(Player& op, RoomParamsEditVm const& vm, std::string& outError, uint64_t formToken = 0);

    bool save(
        Player&                                                  op,
        std::function<bool(RoomConfig const&, std::string&)> const& commitRoom,
        std::string&                                             outError,
        std::vector<std::string>&                                outWarnings
    );

    bool cancel(Player& op, std::string& outError);
    void onPlayerDisconnect(std::string const& opUuid);
    void clearAll();

private:
    SetupSessionManager() = default;

    void equipSetupToolbar(Player& op, GameModeType mode) const;
    bool handleToolAction(Player& op, BlockPos const* clickedBlock, uint64_t currentTick, bool leftClick = false);
    void openSettingsForm(Player& op, SetupDraftSession& sess);
    void pushUndo(SetupDraftSession& sess);
    void refreshVisuals(SetupDraftSession const& sess);

    std::unordered_map<std::string, SetupDraftSession> mSessions;
    uint64_t                                          mNextParamsFormToken = 0;
};

} // namespace gamemod_tacz

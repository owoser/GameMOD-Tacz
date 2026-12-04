#include "ui/GameUi.h"

#include "armory/ArmoryManager.h"
#include "armory/GunsmithSandbox.h"
#include "armory/WeaponProgression.h"
#include "core/Config.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"
#include "ui/DeviceDetector.h"
#include "ui/UiRouter.h"

#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Player.h"

#include <algorithm>
#include <utility>

namespace gamemod_tacz {
namespace {

std::string uuid(Player const& player) { return player.getUuid().asString(); }
RoomManager& rooms() { return RoomManager::getInstance(); }
ArmoryManager& armory() { return ArmoryManager::getInstance(); }
UiRouter& ui() { return UiRouter::getInstance(); }

void feedback(Player& player, std::string const& text, bool ok = false) {
    player.sendMessage((ok ? "§a[Game] §f" : "§c[Game] §f") + text);
}

bool waiting(RoomState state) {
    return state == RoomState::Waiting || state == RoomState::Preparing;
}

bool editAllowed(Player& player) {
    const auto id = uuid(player);
    if (SetupSessionManager::getInstance().isInSetup(id)
        || GunsmithSandbox::getInstance().isInSandbox(id)) {
        feedback(player, "请先退出当前编辑会话。");
        return false;
    }
    auto* room = rooms().findPlayerRoom(id);
    if (room && !waiting(room->state())) {
        feedback(player, "当前阶段不可编辑配装。");
        return false;
    }
    return true;
}

std::string weaponName(std::optional<CustomizedWeaponSpec> const& spec) {
    if (!spec || spec->empty()) return {};
    if (auto item = armory().findItem(spec->baseArmoryId)) return item->displayName;
    return spec->gunId.empty() ? "预设武器" : spec->gunId;
}

std::vector<CustomSlotSummaryVm> slotSummaries(std::string const& id, std::string const& selection) {
    const auto loadouts = armory().getPlayerLoadouts(id);
    std::vector<CustomSlotSummaryVm> result;
    const int count = ConfigManager::getInstance().get().loadout.maxCustomSlotsPerPlayer;
    for (int i = 1; i <= count; ++i) {
        CustomSlotSummaryVm slot;
        slot.slotIndex = i;
        slot.name = "方案 " + std::to_string(i);
        slot.selected = selection == "custom:" + std::to_string(i);
        const auto found = std::ranges::find(loadouts, i, &PlayerCustomLoadout::slotIndex);
        if (found != loadouts.end()) {
            slot.name = found->name;
            slot.source = found->source;
            slot.primaryName = weaponName(found->primary);
            slot.secondaryName = weaponName(found->secondary);
            slot.configured = !slot.primaryName.empty() || !slot.secondaryName.empty();
            for (auto const* spec : {&found->primary, &found->secondary}) {
                if (*spec) {
                    slot.attachmentCount += static_cast<int>(std::ranges::count_if(
                        (*spec)->attachments, [](auto const& att) { return !att.empty(); }
                    ));
                }
            }
        }
        result.push_back(std::move(slot));
    }
    return result;
}

bool isRespawning(Room const& room, RoomPlayer const& member) {
    return room.state() == RoomState::InGame && !member.alive;
}

void showLoadout(Player& player, bool requireRespawn) {
    const auto id = uuid(player);
    auto* room = rooms().findPlayerRoom(id);
    auto* member = room ? room->findPlayer(id) : nullptr;
    const bool respawn = member && isRespawning(*room, *member);
    if (requireRespawn ? !respawn : (!respawn && !editAllowed(player))) return;

    LoadoutCenterVm vm;
    vm.isRespawnSwitch = respawn;
    if (member) {
        vm.activeLoadoutRef = respawn && !member->pendingRespawnLoadout.empty()
            ? member->pendingRespawnLoadout : member->activeLoadoutRef;
    }
    const bool allowPreview = !respawn && ConfigManager::getInstance().get().hologramLib.enableContainerPreview;
    for (auto const& kit : armory().getEnabledKits()) {
        vm.presets.push_back({kit.id, kit.displayName, kit.description, kit.iconItemId, kit.isDefault,
                              !respawn && kit.allowCustomizeBase, vm.activeLoadoutRef == "kit:" + kit.id,
                              allowPreview ? kit.previewChestLoc : std::nullopt});
    }
    vm.customSlots = slotSummaries(id, vm.activeLoadoutRef);
    if (respawn) ui().showRespawnLoadoutQuickSwitch(player, vm);
    else ui().showLoadoutCenter(player, vm);
}

void selectLoadout(Player& player, std::string ref, bool respawn) {
    const auto id = uuid(player);
    auto* room = rooms().findPlayerRoom(id);
    if (!room) {
        feedback(player, "已保存的方案在进房后可设为出战装备；请先加入房间。");
        return;
    }
    auto* member = room->findPlayer(id);
    if (!member || (respawn ? !isRespawning(*room, *member) : !editAllowed(player))) return;
    std::string error;
    if (!room->selectLoadout(player, ref, respawn, error)) {
        feedback(player, error);
        return;
    }
    feedback(player, respawn ? "下次复活时更换配装。" : "已选择出战配装。", true);
    if (respawn) ui().closeAllUi(player);
    else openGameMenu(player);
}

ArmoryPickerItemVm describe(ArmoryItem const& item, std::string const& selected) {
    return {item.id, item.displayName, item.subCategory, item.iconItemId, item.lore, item.isBareGun,
            item.allowModify, selected == item.id || selected == item.taczEntityId};
}

void openEditor(Player& player, int slot) {
    if (!editAllowed(player) || slot < 1 || slot > ConfigManager::getInstance().get().loadout.maxCustomSlotsPerPlayer) return;
    const auto id = uuid(player);
    CustomEditorVm vm;
    vm.slotIndex = slot;
    vm.name = "方案 " + std::to_string(slot);
    std::string sandboxError;
    vm.allowGunsmithSandbox = GunsmithSandbox::getInstance().canEnter(player, sandboxError);
    vm.allSlots = slotSummaries(id, {});
    if (auto loadout = armory().getPlayerLoadout(id, slot)) {
        vm.name = loadout->name;
        vm.source = loadout->source;
        vm.baseKitId = loadout->baseKitId;
        const auto fill = [](auto const& spec, auto& itemId, auto& name, auto& icon, bool& modifiable, auto& attachments) {
            if (!spec || spec->empty()) return;
            itemId = spec->baseArmoryId;
            name = weaponName(spec);
            if (auto item = armory().findItem(itemId)) {
                icon = item->iconItemId;
                modifiable = item->enabled && item->allowModify && !spec->gunId.empty();
            }
            for (std::size_t i = 0; i < attachments.size(); ++i) {
                auto const& attId = spec->attachments[i];
                if (attId.empty()) continue;
                auto item = armory().findItemByTaczEntityId(ArmoryCategory::Attachment, attId);
                attachments[i] = item ? item->displayName : attId;
            }
        };
        fill(loadout->primary, vm.primaryId, vm.primaryName, vm.primaryIcon, vm.primaryModifiable, vm.primaryAttNames);
        fill(loadout->secondary, vm.secondaryId, vm.secondaryName, vm.secondaryIcon, vm.secondaryModifiable, vm.secondaryAttNames);
        vm.meleeId = loadout->meleeArmoryId;
        if (auto item = armory().findItem(vm.meleeId)) vm.meleeName = item->displayName;
        for (auto const& tactical : loadout->tacticalArmoryIds) {
            if (auto item = armory().findItem(tactical)) vm.tacticalNames.push_back(item->displayName);
        }
    }
    ui().showCustomEditor(player, vm);
}

void openArmory(Player& player, int slot, ArmoryCategory category, bool primary, int page) {
    if (!editAllowed(player)) return;
    ArmoryPickerVm vm;
    vm.loadoutSlotIndex = slot;
    vm.category = category;
    vm.forPrimaryWeapon = primary;
    vm.title = "选择" + std::string(toDisplayName(category));
    vm.page = page;
    auto const id = uuid(player);
    for (auto const& item : armory().getEnabledItems(category)) {
        auto entry = describe(item, "");
        if (!WeaponProgression::getInstance().hasWeaponAccess(id, item)) {
            entry.lore.push_back("§e" + std::to_string(item.requiredKills) + " 击杀点解锁 · /game unlock " + item.id);
        }
        vm.items.push_back(std::move(entry));
    }
    ui().showArmoryPicker(player, vm);
}

void openAttachments(Player& player, int slot, bool primary, AttachmentSlot attachmentSlot, int page) {
    if (!editAllowed(player) || attachmentSlot == AttachmentSlot::Count) return;
    const auto loadout = armory().getPlayerLoadout(uuid(player), slot);
    if (!loadout) return;
    auto const& weapon = primary ? loadout->primary : loadout->secondary;
    if (!weapon) return;
    const auto base = armory().findItem(weapon->baseArmoryId);
    if (!base || !base->enabled || !base->allowModify || weapon->gunId.empty()) {
        feedback(player, "该武器未上架或不可改造。");
        return;
    }
    AttachmentPickerVm vm;
    vm.loadoutSlotIndex = slot;
    vm.forPrimaryWeapon = primary;
    vm.slot = attachmentSlot;
    vm.page = page;
    vm.currentAttachmentId = weapon->attachments[static_cast<std::size_t>(attachmentSlot)];
    vm.weaponDisplayName = base->displayName;
    auto const trusted = armory().trustedGunTemplateForLoadout(*loadout, primary);
    for (auto const& item : armory().getAttachmentsForSlot(attachmentSlot, base->id, trusted)) {
        vm.options.push_back(describe(item, vm.currentAttachmentId));
    }
    ui().showAttachmentPicker(player, vm);
}

} // namespace

void openGameMenu(Player& player) {
    const auto id = uuid(player);
    if (auto* room = rooms().findPlayerRoom(id)) {
        if (waiting(room->state()) || room->state() == RoomState::Countdown) {
            ui().showWaitingHub(player, room->toWaitingHubVm(player, rooms().currentTick()));
        } else {
            feedback(player, "正在进行对局。可用 /game quit 退出。");
        }
    } else if (editAllowed(player)) {
        ui().showRoomBrowser(player, rooms().buildRoomBrowserVm(player));
    }
}

void openGameLoadout(Player& player) { showLoadout(player, false); }

void openGameTeam(Player& player) {
    const auto id = uuid(player);
    if (auto* room = rooms().findPlayerRoom(id); room && waiting(room->state()) && editAllowed(player)) {
        if (!isTeamMode(room->config().mode)) {
            feedback(player, "个人死斗无需选择队伍。");
            return;
        }
        ui().showTeamSelect(player, room->toTeamSelectVm(id));
    } else {
        feedback(player, "请在房间等待阶段选择队伍。");
    }
}

void wireGameUi() {
    UiActionCallbacks callbacks;
    callbacks.onJoinRoom = [](Player& p, std::string const& id) {
        std::string error;
        if (rooms().joinRoom(p, id, error)) ui().closeAllUi(p);
        else feedback(p, error);
    };
    callbacks.onQuitRoom = [](Player& p) {
        std::string error;
        if (!rooms().quitRoom(p, error)) feedback(p, error);
    };
    callbacks.onSelectTeam = [](Player& p, TeamId team) {
        if (!editAllowed(p)) return;
        if (auto* room = rooms().findPlayerRoom(uuid(p))) {
            std::string error;
            if (!room->selectTeam(p, team, rooms().currentTick(), error)) feedback(p, error);
            else openGameMenu(p);
        }
    };
    callbacks.onToggleReady = [](Player& p) {
        if (auto* room = rooms().findPlayerRoom(uuid(p))) {
            std::string error;
            if (!room->toggleReady(p, rooms().currentTick(), error)) feedback(p, error);
            else if (ui().effectiveModeFor(p) == EffectiveUiMode::Form) openGameMenu(p);
        }
    };
    callbacks.onOpenRoomBrowser = [](Player& p, int page) {
        if (!rooms().findPlayerRoom(uuid(p)) && editAllowed(p)) ui().showRoomBrowser(p, rooms().buildRoomBrowserVm(p, page));
        else openGameMenu(p);
    };
    callbacks.onOpenWaitingHub = openGameMenu;
    callbacks.onOpenTeamSelect = openGameTeam;
    callbacks.onOpenLoadoutCenter = showLoadout;
    callbacks.onSelectPresetKit = [](Player& p, std::string const& id, bool respawn) {
        if (auto kit = armory().findKit(id); kit && kit->enabled) selectLoadout(p, "kit:" + id, respawn);
        else feedback(p, "该预设套装已下架。");
    };
    callbacks.onClonePresetToCustom = [](Player& p, std::string const& id, int slot) {
        if (!editAllowed(p)) return;
        std::string error;
        if (armory().clonePresetToCustomSlot(uuid(p), slot, id, {}, error)) openEditor(p, slot);
        else feedback(p, error);
    };
    callbacks.onSelectCustomSlotForMatch = [](Player& p, int slot, bool respawn) {
        auto spec = armory().getPlayerLoadout(uuid(p), slot);
        if (spec && ((!weaponName(spec->primary).empty()) || (!weaponName(spec->secondary).empty()))) {
            selectLoadout(p, "custom:" + std::to_string(slot), respawn);
        } else feedback(p, "请先配置该方案的武器。");
    };
    callbacks.onOpenCustomEditor = openEditor;
    callbacks.onOpenArmoryPicker = openArmory;
    callbacks.onPickArmoryItem = [](Player& p, int slot, ArmoryCategory category, bool primary, std::string const& item) {
        if (!editAllowed(p)) return;
        const auto id = uuid(p);
        std::string error;
        bool ok = false;
        switch (category) {
        case ArmoryCategory::Primary:
        case ArmoryCategory::Secondary: ok = armory().setCustomSlotWeapon(id, slot, primary, item, error); break;
        case ArmoryCategory::Melee: ok = armory().setCustomSlotMelee(id, slot, item, error); break;
        case ArmoryCategory::Tactical: ok = armory().toggleCustomSlotTactical(id, slot, item, error); break;
        case ArmoryCategory::Attachment: error = "请在相应武器的配件槽中操作。"; break;
        }
        if (ok) openEditor(p, slot);
        else feedback(p, error);
    };
    callbacks.onOpenAttachmentPicker = openAttachments;
    callbacks.onPickAttachment = [](Player& p, int slot, bool primary, AttachmentSlot attachment, std::string const& item) {
        if (!editAllowed(p)) return;
        std::string error;
        if (armory().setCustomSlotAttachment(uuid(p), slot, primary, attachment, item, error)) openEditor(p, slot);
        else feedback(p, error);
    };
    callbacks.onRenameCustomSlot = [](Player& p, int slot, std::string const& name) {
        if (!editAllowed(p)) return;
        std::string error;
        if (armory().renameCustomSlot(uuid(p), slot, name, error)) openEditor(p, slot);
        else feedback(p, error);
    };
    callbacks.onEnterGunsmithSandbox = [](Player& p, int slot, bool primary) {
        if (!editAllowed(p)) return;
        std::string error;
        if (GunsmithSandbox::getInstance().enter(p, slot, primary, rooms().currentTick(), error)) ui().closeAllUi(p);
        else feedback(p, error);
    };
    callbacks.onOpenSettings = [](Player& p) {
        if (editAllowed(p)) ui().showSettingsMenu(p, DeviceDetector::getInstance().makeSettingsVm(p));
    };
    callbacks.onChangeUiPreference = [](Player& p, UiStylePreference preference) {
        if (!editAllowed(p)) return;
        if (DeviceDetector::getInstance().setPreference(p, preference)) {
            ui().showSettingsMenu(p, DeviceDetector::getInstance().makeSettingsVm(p));
        } else feedback(p, "无法修改界面偏好，请检查服务器设置。");
    };
    callbacks.onSubmitRoomParamsEdit = [](Player& p, RoomParamsEditVm const& vm) {
        std::string error;
        auto& setup = SetupSessionManager::getInstance();
        const auto draft = setup.getDraft(uuid(p));
        if (!draft || draft->id != vm.roomId) return;
        if (setup.applyParamsEdit(p, vm, error)) feedback(p, "已更新草稿，使用 /game save 保存房间。", true);
        else feedback(p, error);
    };
    ui().setCallbacks(std::move(callbacks));
}

} // namespace gamemod_tacz

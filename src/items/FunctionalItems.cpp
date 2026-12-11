#include "FunctionalItems.h"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <ranges>
#include <utility>

#if !defined(GAMEMOD_UNIT_TEST) && __has_include("mc/world/item/ItemStack.h")
#define GAMEMOD_ITEMS_HAS_LL 1
#include "../core/I18n.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/platform/UUID.h"
#include "mc/safety/RedactableString.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemLockMode.h"
#include "mc/world/item/ItemStack.h"
#endif

namespace gamemod_tacz {
namespace {

using Kind = FunctionalItemKind;
constexpr auto dash = std::nullopt;

// IDs, labels, access, and slots mirror the item manifest and the companion RP.
constexpr std::array kSpecs{
    FunctionalItemSpec{Kind::LobbyHub, "bedrockops:lobby_hub", "战局终端", "Match Terminal", "ui.item_hint.lobby_hub", 5, dash, dash, dash},
    FunctionalItemSpec{Kind::GunsmithKit, "bedrockops:gunsmith_kit", "枪匠工具箱", "Gunsmith Toolkit", "ui.item_hint.gunsmith_kit", 6, dash, dash, dash},
    FunctionalItemSpec{Kind::ArmoryShop, "bedrockops:armory_shop", "军需补给卡", "Quartermaster Card", "ui.item_hint.armory_shop", 7, dash, dash, dash},
    FunctionalItemSpec{Kind::AdminPanel, "bedrockops:admin_panel", "管理员终端", "Admin Terminal", "ui.item_hint.admin_panel", 8, dash, dash, dash, true},
    FunctionalItemSpec{Kind::TeamSelector, "bedrockops:team_selector", "阵营徽章", "Team Badge", "ui.item_hint.team_selector", dash, 4, dash, dash},
    FunctionalItemSpec{Kind::LoadoutSelector, "bedrockops:loadout_selector", "战术配装板", "Tactical Loadout Board", "ui.item_hint.loadout_selector", dash, 5, dash, dash, false, false, false, 5},
    FunctionalItemSpec{Kind::ReadyToggle, "bedrockops:ready_toggle", "就绪开关", "Ready Switch", "ui.item_hint.ready_toggle", dash, 6, dash, dash},
    FunctionalItemSpec{Kind::HostConsole, "bedrockops:host_console", "房主控制台", "Host Console", "ui.item_hint.host_console", dash, 7, 7, dash, false, true, false, 7},
    FunctionalItemSpec{Kind::LeaveRoom, "bedrockops:leave_room", "撤离信标", "Extraction Beacon", "ui.item_hint.leave_room", dash, 8, 8, dash, false, false, true, 8},
    FunctionalItemSpec{Kind::WandBounds, "bedrockops:wand_bounds", "区域框选仪", "Region Selector", "ui.item_hint.wand_bounds", dash, dash, dash, 0, true},
    FunctionalItemSpec{Kind::MarkerGather, "bedrockops:marker_gather", "集结标定仪", "Rally Point Marker", "ui.item_hint.marker_gather", dash, dash, dash, 1, true},
    FunctionalItemSpec{Kind::MarkerRed, "bedrockops:marker_red", "红队标定仪", "Red Team Spawn Marker", "ui.item_hint.marker_red", dash, dash, dash, 2, true},
    FunctionalItemSpec{Kind::MarkerBlue, "bedrockops:marker_blue", "蓝队标定仪", "Blue Team Spawn Marker", "ui.item_hint.marker_blue", dash, dash, dash, 3, true},
    FunctionalItemSpec{Kind::MarkerObjective, "bedrockops:marker_objective", "目标标定仪", "Objective Marker", "ui.item_hint.marker_objective", dash, dash, dash, 4, true},
    FunctionalItemSpec{Kind::SetupUndo, "bedrockops:setup_undo", "撤销操作器", "Setup Undo Tool", "ui.item_hint.setup_undo", dash, dash, dash, 7, true},
    FunctionalItemSpec{Kind::SetupSave, "bedrockops:setup_save", "模板保存仪", "Template Save Tool", "ui.item_hint.setup_save", dash, dash, dash, 8, true},
};

static_assert(kSpecs.size() == 16);
static_assert([] {
    for (std::size_t i = 0; i < kSpecs.size(); ++i) {
        if (static_cast<std::size_t>(kSpecs[i].kind) != i) return false;
    }
    return true;
}());

FunctionalItemSpec const* findSpec(std::string_view id) noexcept {
    auto const it = std::ranges::find(kSpecs, id, &FunctionalItemSpec::itemId);
    return it == kSpecs.end() ? nullptr : std::to_address(it);
}

#ifdef GAMEMOD_ITEMS_HAS_LL
constexpr std::string_view kPlaceholderId = "minecraft:paper";
constexpr std::string_view kFunctionalTag = "gamemod_func_item";
constexpr std::string_view kItemLockTag   = "minecraft:item_lock";

bool isEnglish(std::string_view locale) {
    auto const language = locale.substr(0, locale.find_first_of("_-"));
    return language.size() == 2 && (language[0] == 'e' || language[0] == 'E')
        && (language[1] == 'n' || language[1] == 'N');
}

std::string translatedOr(std::string_view key, std::string_view locale, std::string_view zh, std::string_view en) {
    auto text = i18n::tr(key, locale);
    return text == key ? std::string(isEnglish(locale) ? en : zh) : std::move(text);
}

ItemStack makeItem(FunctionalItemSpec const& spec, std::string_view locale, std::optional<bool> ready = {}, bool lockInSlot = true) {
    ItemStack stack;
    stack.reinit(spec.itemId, 1, 0);
    auto const fallback = stack.isNull() || stack.getTypeName() != spec.itemId;
    if (fallback) {
        stack.reinit(kPlaceholderId, 1, 0);
        if (stack.isNull() || stack.getTypeName() != kPlaceholderId) return ItemStack::EMPTY_ITEM();
    }

    std::string label(isEnglish(locale) ? spec.labelEn : spec.labelZh);
    if (ready.has_value()) {
        auto const badge = *ready
            ? translatedOr("ui.waiting_hub.ready_badge", locale, "已准备", "Ready")
            : translatedOr("ui.waiting_hub.unready_badge", locale, "未准备", "Not Ready");
        label += " · " + badge;
    }
    stack.setCustomName(Bedrock::Safety::RedactableString(label));
    if (auto const hint = i18n::tr(spec.hintKey, locale); hint != spec.hintKey) stack.setCustomLore({hint});

    auto tags = stack.mUserData ? stack.mUserData->clone() : std::make_unique<CompoundTag>();
    if (fallback) tags->putString(std::string(kFunctionalTag), std::string(spec.itemId));
    // This SDK has no ItemStackBase::setItemLockMode; use the native byte tag.
    if (lockInSlot) tags->putByte(std::string(kItemLockTag), static_cast<uchar>(ItemLockMode::LockInSlot));
    stack.setUserData(std::move(tags));
    return stack;
}

using SlotRule = std::optional<int> FunctionalItemSpec::*;

void equipHotbar(
    Player& player, SlotRule slots, bool isOp, bool isHost, std::optional<bool> ready = {}, int firstSlot = 0, bool lockInSlot = true
) {
    constexpr int hotbarSize = 9;
    std::array<FunctionalItemSpec const*, hotbarSize> desired{};
    for (auto const& spec : kSpecs) {
        auto const slot = spec.*slots;
        if (slot && (!spec.opOnly || isOp) && (!spec.hostOnly || isHost)) desired[*slot] = &spec;
    }

    auto const locale  = i18n::playerLocale(player);
    auto&      inv     = player.getInventory();
    bool       changed = false;
    for (int slot = firstSlot; slot < hotbarSize; ++slot) {
        if (auto const* spec = desired[slot]) {
            auto const stack = makeItem(*spec, locale, spec->kind == Kind::ReadyToggle ? ready : std::nullopt, lockInSlot);
            if (!stack.isNull()) {
                inv.setItem(slot, stack);
                changed = true;
                continue;
            }
        }
        // Remove stale managed tools (e.g. former host), never unrelated gear in an unused slot.
        if (isFunctionalItem(inv.getItem(slot))) {
            inv.setItem(slot, ItemStack::EMPTY_ITEM());
            changed = true;
        }
    }
    if (changed) player.refreshInventory();
}

struct LeaveCopy {
    std::string_view key;
    std::string_view zh;
    std::string_view en;
};

LeaveCopy leaveCopy(LeaveConfirmPhase phase) {
    switch (phase) {
    case LeaveConfirmPhase::InGame:
    case LeaveConfirmPhase::RespawnWait:
        return {"ui.leave_confirm.in_game", "要中途退出当前对局并返回全局大厅吗？", "Leave the ongoing match and return to the main lobby?"};
    case LeaveConfirmPhase::Spectating:
        return {"ui.leave_confirm.spectating", "要结束观战并返回全局大厅吗？", "Stop spectating and return to the main lobby?"};
    default:
        return {"ui.leave_confirm.waiting", "要离开当前房间并返回全局大厅吗？", "Leave the current room and return to the main lobby?"};
    }
}
#endif

bool canConfirmLeave(LeaveConfirmPhase phase) {
    switch (phase) {
    case LeaveConfirmPhase::Waiting:
    case LeaveConfirmPhase::InGame:
    case LeaveConfirmPhase::Spectating:
    case LeaveConfirmPhase::RespawnWait: return true;
    default: return false;
    }
}

} // namespace

FunctionalItemSpec const& specOf(FunctionalItemKind kind) { return kSpecs.at(static_cast<std::size_t>(kind)); }

bool isFunctionalItemId(std::string_view itemId) noexcept { return findSpec(itemId) != nullptr; }

bool requiresLeaveConfirmation(FunctionalItemKind kind) noexcept {
    auto const index = static_cast<std::size_t>(kind);
    return index < kSpecs.size() && kSpecs[index].confirmOnUse;
}

#ifdef GAMEMOD_ITEMS_HAS_LL
std::optional<FunctionalItemKind> identifyFunctionalItem(ItemStackBase const& stack) {
    if (stack.isNull()) return std::nullopt;
    auto const type = stack.getTypeName();
    if (auto const* spec = findSpec(type)) return spec->kind;

    // A marker is valid only on our inert fallback item, never on unrelated gear.
    if (type == kPlaceholderId && stack.mUserData) {
        auto const& tags = *stack.mUserData;
        if (tags.contains(kFunctionalTag, Tag::String)) {
            auto const& id = static_cast<std::string const&>(tags[kFunctionalTag].get<StringTag>());
            if (auto const* spec = findSpec(id)) return spec->kind;
        }
    }
    return std::nullopt;
}

bool isFunctionalItem(ItemStackBase const& stack) { return identifyFunctionalItem(stack).has_value(); }

ItemStack createFunctionalItemStack(FunctionalItemKind kind, std::string_view locale) {
    return makeItem(specOf(kind), locale);
}

void equipLobbyHotbar(Player& player, bool isOp) {
    equipHotbar(player, &FunctionalItemSpec::lobbySlot, isOp, false, std::nullopt, 0, !isOp);
}

void equipWaitingHotbar(Player& player, bool isHost, bool isReady) {
    equipHotbar(player, &FunctionalItemSpec::waitingSlot, false, isHost, isReady);
}

void equipRespawnWaitingHotbar(Player& player, bool isHost) {
    // Reconcile all nine slots so pre-match tools cannot leak into deployment.
    equipHotbar(player, &FunctionalItemSpec::respawnWaitingSlot, false, isHost);
}

void equipInGameUtilitySlots(Player& player, bool isHost) {
    equipHotbar(player, &FunctionalItemSpec::inGameSlot, false, isHost, std::nullopt, 7);
}

void equipSetupHotbar(Player& player) {
    if (!player.isOperator() && player.getCommandPermissionLevel() < CommandPermissionLevel::GameDirectors) return;
    equipHotbar(player, &FunctionalItemSpec::setupSlot, true, false, std::nullopt, 0, false);
}
#endif

bool LeaveConfirmTracker::Pending::active(std::uint64_t nowTick) const noexcept {
    return nowTick >= startedTick && nowTick < expireTick;
}

LeaveConfirmResult LeaveConfirmTracker::onUse(
    std::string_view playerUuid, std::string_view roomId, LeaveConfirmPhase phase, std::uint64_t nowTick
) {
    if (playerUuid.empty() || roomId.empty() || !canConfirmLeave(phase)) {
        invalidate(playerUuid);
        return {};
    }
    if (auto const it = mPending.find(playerUuid); it != mPending.end()) {
        auto const& pending = it->second;
        if (pending.active(nowTick) && pending.roomId == roomId && pending.phase == phase) {
            // Interact and use callbacks may both be delivered for the same click.
            if (pending.startedTick == nowTick) return {};
            LeaveConfirmResult const result{LeaveConfirmAction::Confirmed, pending.promptId, pending.expireTick};
            mPending.erase(it);
            return result;
        }
        mPending.erase(it);
    }

    constexpr auto maxTick = std::numeric_limits<std::uint64_t>::max();
    if (nowTick == maxTick || mLastPromptId == maxTick) return {};
    auto const promptId   = ++mLastPromptId;
    auto const expireTick = nowTick + std::min(kWindowTicks, maxTick - nowTick);
    mPending.emplace(playerUuid, Pending{std::string(roomId), phase, nowTick, expireTick, promptId});
    return {LeaveConfirmAction::Prompt, promptId, expireTick};
}

bool LeaveConfirmTracker::onClientResponse(
    std::string_view  playerUuid,
    std::string_view  roomId,
    LeaveConfirmPhase phase,
    std::uint64_t     nowTick,
    std::uint64_t     promptId,
    bool              accepted
) {
    auto const it = mPending.find(playerUuid);
    if (it == mPending.end()) return false;
    auto const& pending = it->second;
    if (!pending.active(nowTick) || pending.roomId != roomId || pending.phase != phase) {
        mPending.erase(it);
        return false;
    }
    if (pending.promptId != promptId) return false;
    mPending.erase(it);
    return accepted;
}

void LeaveConfirmTracker::invalidate(std::string_view playerUuid) {
    if (auto const it = mPending.find(playerUuid); it != mPending.end()) mPending.erase(it);
}

void LeaveConfirmTracker::pruneExpired(std::uint64_t nowTick) {
    std::erase_if(mPending, [nowTick](auto const& entry) { return !entry.second.active(nowTick); });
}

#ifdef GAMEMOD_ITEMS_HAS_LL
LeaveConfirmAction handleLeaveBeaconUse(
    LeaveConfirmTracker&        tracker,
    Player&                     player,
    std::string_view            roomId,
    LeaveConfirmPhase           phase,
    std::uint64_t               nowTick,
    LeaveConfirmNotifier const& notifyClient
) {
    auto const result = tracker.onUse(player.getUuid().asString(), roomId, phase, nowTick);
    if (result.action != LeaveConfirmAction::Prompt) return result.action;

    auto const locale = i18n::playerLocale(player);
    auto const copy   = leaveCopy(phase);
    auto       body   = translatedOr(copy.key, locale, copy.zh, copy.en);
    player.sendMessage(body + (isEnglish(locale) ? " Use the beacon again within 5 seconds to confirm."
                                               : " 5 秒内再次使用撤离信标即可确认。"));
    if (notifyClient) {
        auto const spectating = phase == LeaveConfirmPhase::Spectating;
        LeaveConfirmPrompt const prompt{
            std::string(roomId),
            phase,
            result.promptId,
            result.expireTick,
            translatedOr("ui.leave_confirm.title", locale, "确认撤离？", "Confirm Extraction?"),
            std::move(body),
            translatedOr("ui.leave_confirm.confirm", locale, "确认撤离", "Confirm Extraction"),
            spectating ? translatedOr("ui.leave_confirm.spectating_cancel", locale, "继续观战", "Keep Watching")
                       : translatedOr("ui.leave_confirm.cancel", locale, "继续留在房间", "Stay in Room"),
        };
        notifyClient(player, prompt);
    }
    return result.action;
}
#endif

} // namespace gamemod_tacz

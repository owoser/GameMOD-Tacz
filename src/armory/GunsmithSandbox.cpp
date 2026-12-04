#include "armory/GunsmithSandbox.h"

#include "armory/ArmoryManager.h"
#include "armory/TaczNbtCodec.h"
#include "armory/WeaponProgression.h"
#include "armory/WhitelistAuditor.h"
#include "combat/ArenaProtector.h"
#include "core/Config.h"
#include "core/Logger.h"
#include "integration/TaczRuntimePolicy.h"
#include "room/Room.h"
#include "room/RoomManager.h"
#include "setup/SetupSession.h"
#include "storage/PlayerSnapshotStore.h"
#include "ui/UiRouter.h"

#include "../../compat/tacz/RefitPolicyAbi.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/Level.h"

#include <algorithm>
#include <array>
#include <exception>
#include <memory>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr int      kGunSlot        = 0;
constexpr int      kCancelSlot     = 7;
constexpr int      kSaveSlot       = 8;
constexpr int      kLastSeedSlot   = 27;
constexpr uint64_t kTicksPerSecond = 20;

// TaCZ RefitProtocol::typeOf uses a different order from AttachmentSlot.
constexpr std::array kRefitUnloadSlots = {
    AttachmentSlot::Scope, AttachmentSlot::Muzzle, AttachmentSlot::Stock,
    AttachmentSlot::Grip,  AttachmentSlot::Laser,  AttachmentSlot::ExtendedMag,
};

constexpr std::string_view kRoomSnapshot       = "room";
constexpr std::string_view kStandaloneSnapshot = "gunsmith";
constexpr std::string_view kSessionTag         = TACZ_REFIT_SESSION_TAG;
constexpr std::string_view kLegacySessionTag   = "gamemod_tacz_sandbox_session";
std::string const          kItemTag            = "gamemod_tacz_sandbox_item";
std::string const          kActionTag(TaczNbtCodec::kActionTagKey);
std::string const          kGunToken    = "gun";
std::string const          kCancelToken = "sandbox_cancel";
std::string const          kSaveToken   = "sandbox_save";
static_assert(TaczNbtCodec::kSandboxMarkerKey == std::string_view(TACZ_REFIT_SANDBOX_TAG));

constexpr std::array<SharedTypes::Legacy::ArmorSlot, 4> kArmorSlots = {
    SharedTypes::Legacy::ArmorSlot::Head,
    SharedTypes::Legacy::ArmorSlot::Torso,
    SharedTypes::Legacy::ArmorSlot::Legs,
    SharedTypes::Legacy::ArmorSlot::Feet,
};

[[nodiscard]] bool isWaitingForRefit(RoomState state) {
    return state == RoomState::Waiting || state == RoomState::Preparing;
}

// No lifecycle operation other than cleanup may cross into a different room, a
// match, or setup.
[[nodiscard]] bool refitContext(Player const& player, std::string const& uuid, Room*& room, std::string& outError) {
    auto& rooms = RoomManager::getInstance();
    room        = rooms.findPlayerRoom(uuid);
    if (uuid.empty() || player.getUuid() == mce::UUID::EMPTY() || player.isSimulatedPlayer() || !player.isAlive()
        || player.isDead() || player.isCreative() || player.isSpectator()
        || SetupSessionManager::getInstance().isInSetup(uuid)) {
        outError = "当前玩家状态不允许进行改枪";
        return false;
    }
    if (room ? room->config().id.empty() || !room->config().enabled || room->findPlayer(uuid) == nullptr
                   || !isWaitingForRefit(room->state())
             : !rooms.isPlayerInProtectedLobby(player)) {
        outError = "只能在全局大厅或房间等待、准备阶段进行改枪";
        return false;
    }
    return true;
}

[[nodiscard]] bool sessionExpired(uint64_t startedTick, uint64_t currentTick, int timeoutSec) {
    return currentTick < startedTick
           || (timeoutSec > 0 && currentTick - startedTick >= static_cast<uint64_t>(timeoutSec) * kTicksPerSecond);
}

[[nodiscard]] bool authorizePolicy(Player const& player, std::string& outError, bool requireIdleInventory = true) {
    if (!ConfigManager::getInstance().get().loadout.allowGunsmithSandbox) {
        outError = "服务器配置已禁用 3D 改枪沙盒";
        return false;
    }
    // This gate is separate from the armory's read/normalization capabilities. In
    // particular, merely being able to read TaCZ refit packets does NOT isolate
    // shooting, unloading or world/inventory use.
    auto const& policy = TaczRuntimePolicy::getInstance();
    auto const permission = requireIdleInventory ? policy.authorizeSandbox(player)
                                                 : policy.authorizeSandboxContinuation(player);
    if (!permission.allowed()) {
        outError.assign(permission.message());
        return false;
    }
    return true;
}

[[nodiscard]] bool ownsSnapshot(std::string const& uuid, std::string const& roomId, std::string& outError) {
    if (!PlayerSnapshotStore::getInstance().hasActiveSnapshotFor(
            uuid, roomId.empty() ? kStandaloneSnapshot : kRoomSnapshot, roomId, outError)) {
        if (outError.empty()) outError = "改枪沙盒缺少绑定的原背包快照";
        return false;
    }
    return true;
}

[[nodiscard]] bool validSessionToken(std::string_view token) {
    return token.size() == TACZ_REFIT_SESSION_BYTES && token.find_first_not_of('0') != std::string_view::npos
           && token.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

[[nodiscard]] std::string createSessionToken() {
    std::string token;
    for (char c : mce::UUID::random().asString()) {
        if (c == '-') continue;
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
        token.push_back(c);
    }
    return validSessionToken(token) ? token : std::string{};
}

[[nodiscard]] std::string_view readStringTag(CompoundTag const& data, std::string_view key) {
    if (!data.contains(key, Tag::String)) return {};
    return static_cast<std::string const&>(data[key].get<StringTag>());
}

[[nodiscard]] std::optional<bool> virtualOemTag(CompoundTag const& data) {
    constexpr std::string_view key = "VirtualOemAttachment";
    if (!data.contains(key)) return false;
    if (!data.contains(key, Tag::Byte)) return std::nullopt;
    return data[key].get<ByteTag>().data != 0;
}

void markIssuedData(CompoundTag& data, std::string const& sessionToken, std::string const& itemToken) {
    data.erase(kLegacySessionTag);
    data[TaczNbtCodec::kSandboxMarkerKey] = ByteTag{1};
    data[kSessionTag]                     = StringTag{sessionToken};
    data[kItemTag]                        = StringTag{itemToken};
}

void markIssued(ItemStack& item, std::string const& sessionToken, std::string const& itemToken, bool inertGun = false) {
    auto data = item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    markIssuedData(*data, sessionToken, itemToken);
    if (inertGun) {
        (*data)["GunCurrentAmmoCount"]      = IntTag{0};
        (*data)["HasBulletInBarrel"]        = ByteTag{0};
        (*data)[TaczNbtCodec::kItemLockKey] = ByteTag{1}; // Lock to the designated hotbar slot.
    }
    item.set(1);
    item.setUserData(std::move(data));
}

[[nodiscard]] bool hasTemporaryTag(CompoundTag const& data) {
    return data.contains(TaczNbtCodec::kSandboxMarkerKey) || data.contains(kSessionTag)
           || data.contains(kLegacySessionTag) || data.contains(kItemTag);
}

[[nodiscard]] bool isIssuedData(CompoundTag const& data, std::string const& sessionToken) {
    return data.contains(TaczNbtCodec::kSandboxMarkerKey, Tag::Byte)
           && data[TaczNbtCodec::kSandboxMarkerKey].get<ByteTag>().data == 1 && !data.contains(kLegacySessionTag)
           && readStringTag(data, kSessionTag) == sessionToken;
}

[[nodiscard]] bool isIssued(ItemStackBase const& item, std::string const& sessionToken) {
    return !item.isNull() && item.mCount == 1 && item.mUserData && isIssuedData(*item.mUserData, sessionToken);
}

[[nodiscard]] bool isControl(ItemStackBase const& item, std::string const& sessionToken, std::string const& itemToken,
                             std::string_view itemId) {
    return isIssued(item, sessionToken) && item.getTypeName() == itemId
           && TaczNbtCodec::readCustomTag(item, kItemTag) == itemToken
           && TaczNbtCodec::readCustomTag(item, kActionTag) == itemToken;
}

[[nodiscard]] bool hasTemporaryItems(Player const& player) {
    auto const& inv = player.getInventory();
    for (int slot = 0; slot < inv.getContainerSize(); ++slot) {
        if (GunsmithSandbox::isTemporaryItem(inv.getItem(slot))) return true;
    }
    return std::any_of(kArmorSlots.begin(), kArmorSlots.end(),
                       [&player](auto slot) { return GunsmithSandbox::isTemporaryItem(player.getArmor(slot)); })
           || GunsmithSandbox::isTemporaryItem(player.getOffhandSlot());
}

} // namespace

GunsmithSandbox& GunsmithSandbox::getInstance() {
    static GunsmithSandbox instance;
    return instance;
}

bool GunsmithSandbox::isInSandbox(std::string const& uuid) const {
    std::lock_guard lock(mMutex);
    return mSessions.contains(uuid);
}

std::optional<GunsmithSandbox::SandboxSession> GunsmithSandbox::getSession(std::string const& uuid) const {
    std::lock_guard lock(mMutex);
    auto const      it = mSessions.find(uuid);
    return it == mSessions.end() ? std::nullopt : std::optional{it->second};
}

bool GunsmithSandbox::inspectIssuedInventory(Player const& player, SandboxSession const& session, TaczConfig const& cfg,
                                             IssuedInventory& out) {
    auto const& inv = player.getInventory();
    if (inv.getContainerSize() != kNativeInventorySlots || cfg.gunItemId != "tacz:modern_kinetic_gun"
        || cfg.attachmentItemId != "tacz:attachment")
        return false;
    auto const& gun = inv.getItem(kGunSlot);
    if (!isIssued(gun, session.sessionToken) || gun.getTypeName() != cfg.gunItemId) return false;
    auto const& root = *gun.mUserData;
    if (readStringTag(root, kItemTag) != kGunToken || root.contains(kActionTag)
        || readStringTag(root, "GunId") != session.originalWeapon.gunId
        || !root.contains("GunCurrentAmmoCount", Tag::Int) || root["GunCurrentAmmoCount"].get<IntTag>().data != 0
        || !root.contains("HasBulletInBarrel", Tag::Byte) || root["HasBulletInBarrel"].get<ByteTag>().data != 0
        || !root.contains(TaczNbtCodec::kItemLockKey, Tag::Byte)
        || root[TaczNbtCodec::kItemLockKey].get<ByteTag>().data != 1)
        return false;
    if (!player.getOffhandSlot().isNull() || std::any_of(kArmorSlots.begin(), kArmorSlots.end(), [&player](auto slot) {
            return !player.getArmor(slot).isNull();
        }))
        return false;

    out.mounted.fill(-1);
    out.loose.fill(-1);
    std::array<bool, kNativeInventorySlots + kAttachmentSlotCount> found{};
    if (session.issuedAttachments.size() > found.size()) return false;
    auto acceptAttachment = [&](CompoundTag const& tags, std::optional<AttachmentSlot> mountedSlot, int& output) {
        if (!isIssuedData(tags, session.sessionToken) || tags.contains(kActionTag)) return false;
        auto const token      = readStringTag(tags, kItemTag);
        auto const id         = readStringTag(tags, "AttachmentId");
        auto const virtualOem = virtualOemTag(tags);
        if (token.empty() || id.empty() || !virtualOem || (!mountedSlot && *virtualOem)) return false;
        for (std::size_t i = 0; i < session.issuedAttachments.size(); ++i) {
            auto const& issued = session.issuedAttachments[i];
            if (issued.itemToken != token) continue;
            if (found[i] || issued.attachmentId != id || (mountedSlot && issued.slot != *mountedSlot)
                || issued.virtualOem != *virtualOem)
                return false;
            found[i] = true;
            output   = static_cast<int>(i);
            return true;
        }
        return false;
    };
    for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const slot = static_cast<AttachmentSlot>(i);
        auto const key  = toNbtKey(slot);
        if (!root.contains(key)) continue;
        if (!root.contains(key, Tag::Compound)) return false;
        auto const& entry = root[key].get<CompoundTag>();
        if (entry.empty()) continue;
        if (hasTemporaryTag(entry) || entry.contains(kActionTag) || !entry.contains("Count", Tag::Byte)) return false;
        auto const itemId = readStringTag(entry, "id");
        auto const count  = entry["Count"].get<ByteTag>().data;
        if (entry.contains("Name") && readStringTag(entry, "Name") != itemId) return false;
        if (itemId == "minecraft:air" && count == 0 && !entry.contains("tag")) continue;
        if (itemId != cfg.attachmentItemId || count != 1 || !entry.contains("tag", Tag::Compound)
            || !acceptAttachment(entry["tag"].get<CompoundTag>(), slot, out.mounted[i]))
            return false;
    }
    for (int slot = 1; slot < kNativeInventorySlots; ++slot) {
        auto const& item = inv.getItem(slot);
        if (slot == kCancelSlot || slot == kSaveSlot) {
            if (!(slot == kCancelSlot ? isControl(item, session.sessionToken, kCancelToken, "minecraft:barrier")
                                      : isControl(item, session.sessionToken, kSaveToken, "minecraft:emerald")))
                return false;
            continue;
        }
        if (item.isNull()) continue;
        if (item.mCount != 1 || !item.mUserData || item.getTypeName() != cfg.attachmentItemId
            || !acceptAttachment(*item.mUserData, std::nullopt, out.loose[static_cast<std::size_t>(slot)]))
            return false;
    }
    // Managed physical exchanges move issued tokens; they never create or discard them.
    return std::all_of(found.begin(), found.begin() + session.issuedAttachments.size(),
                       [](bool present) { return present; });
}

bool GunsmithSandbox::allowsNativeRefit(Player const& player, TaczRefitRequestV1 const& request) const noexcept try {
    if (request.size != sizeof(TaczRefitRequestV1) || request.player != std::addressof(player) || request.sequence == 0
        || request.gunSlot != kGunSlot || player.getSelectedItemSlot() != kGunSlot
        || (request.kind != TACZ_REFIT_INSTALL && request.kind != TACZ_REFIT_UNLOAD))
        return false;
    std::string_view const token(request.session, TACZ_REFIT_SESSION_BYTES);
    if (!validSessionToken(token)) return false;

    auto const& cfg = ConfigManager::getInstance().get();
    if (!cfg.loadout.allowGunsmithSandbox || ArenaProtector::hasOpenVanillaScreen(player)) return false;
    auto const  uuid = player.getUuid().asString();
    Room*       room = nullptr;
    std::string ignored;
    if (!refitContext(player, uuid, room, ignored)) return false;

    // Nothing under this mutex calls TaCZ, the UI, storage or pack discovery.
    std::lock_guard lock(mMutex);
    auto const      it = mSessions.find(uuid);
    if (it == mSessions.end()) return false;
    auto const& session = it->second;
    if (!session.issuedReady || session.closing || session.sessionToken != token
        || (room ? session.roomId != room->config().id || !room->findPlayer(uuid)->inGunsmithSandbox
                 : !session.roomId.empty()))
        return false;
    if (sessionExpired(session.startedTick, RoomManager::getInstance().currentTick(), cfg.loadout.sandboxTimeoutSec))
        return false;

    IssuedInventory issued;
    if (!inspectIssuedInventory(player, session, cfg.tacz, issued)) return false;
    auto const& gun      = player.getInventory().getItem(kGunSlot);
    auto const& selected = player.getSelectedItem();
    if (std::addressof(gun) != std::addressof(selected)
        && (selected.isNull() || selected.mCount != gun.mCount || selected.getTypeName() != gun.getTypeName()
            || selected.getAuxValue() != gun.getAuxValue() || !selected.hasSameUserData(gun)))
        return false;

    if (request.kind == TACZ_REFIT_INSTALL) {
        if (request.argument <= kGunSlot || request.argument >= kNativeInventorySlots) return false;
        auto const index = issued.loose[static_cast<std::size_t>(request.argument)];
        if (index < 0) return false;
        auto const slot = session.issuedAttachments[static_cast<std::size_t>(index)].slot;
        if (slot == AttachmentSlot::ExtendedMag) return false;
        auto const old = issued.mounted[static_cast<std::size_t>(slot)];
        return old < 0 || !session.issuedAttachments[static_cast<std::size_t>(old)].virtualOem;
    }
    if (request.argument < 0 || static_cast<std::size_t>(request.argument) >= kRefitUnloadSlots.size()) return false;
    auto const slot = kRefitUnloadSlots[static_cast<std::size_t>(request.argument)];
    if (slot == AttachmentSlot::ExtendedMag) return false;
    auto const index = issued.mounted[static_cast<std::size_t>(slot)];
    return index >= 0 && !session.issuedAttachments[static_cast<std::size_t>(index)].virtualOem;
} catch (...) {
    return false;
}

bool GunsmithSandbox::canEnter(Player const& player, std::string& outError) const try {
    outError.clear();
    if (!authorizePolicy(player, outError)) return false; // Stock TaCZ never passes this gate.
    if (ArenaProtector::hasOpenVanillaScreen(player)) {
        outError = "请先关闭原版容器或物品栏，并清空光标上的物品";
        return false;
    }
    if (player.getInventory().getContainerSize() != kNativeInventorySlots) {
        outError = "不支持当前玩家背包的槽位布局";
        return false;
    }
    auto const uuid = player.getUuid().asString();
    if (isInSandbox(uuid)) {
        outError = "你已在改枪沙盒中，或上次恢复仍未完成";
        return false;
    }
    Room* room = nullptr;
    if (!refitContext(player, uuid, room, outError)) return false;
    if (room) {
        if (room->findPlayer(uuid)->inGunsmithSandbox || !ownsSnapshot(uuid, room->config().id, outError)) {
            if (outError.empty()) outError = "房间改枪状态或原背包快照无效";
            return false;
        }
    } else if (PlayerSnapshotStore::getInstance().hasActiveSnapshot(uuid)) {
        outError = "原背包有未完成恢复，请重新登录后再试";
        return false;
    }
    if (hasTemporaryItems(player)) {
        outError = "背包中仍有未回收的沙盒物品，请重新登录后再试";
        return false;
    }
    return ArmoryManager::getInstance().refitCapabilityAvailable(outError);
} catch (...) {
    outError = "无法安全检查改枪沙盒的进入条件";
    return false;
}

bool GunsmithSandbox::enter(Player& player, int loadoutSlotIndex, bool editingPrimary, uint64_t currentTick,
                            std::string& outError) try {
    if (!canEnter(player, outError)) return false;
    auto const& cfg = ConfigManager::getInstance().get();
    if (loadoutSlotIndex < 1 || loadoutSlotIndex > cfg.loadout.maxCustomSlotsPerPlayer) {
        outError = "无效的自定义方案槽位";
        return false;
    }
    auto const uuid    = player.getUuid().asString();
    auto&      armory  = ArmoryManager::getInstance();
    auto const loadout = armory.getPlayerLoadout(uuid, loadoutSlotIndex);
    if (!loadout) {
        outError = "该自定义方案尚未初始化";
        return false;
    }
    auto const& weapon = editingPrimary ? loadout->primary : loadout->secondary;
    if (!weapon || weapon->empty() || weapon->baseArmoryId.empty() || weapon->gunId.empty()) {
        outError = "该槽位未选择有效的 TaCZ 武器";
        return false;
    }
    auto const base     = armory.findItem(weapon->baseArmoryId);
    auto const category = editingPrimary ? ArmoryCategory::Primary : ArmoryCategory::Secondary;
    if (!base || !base->enabled || !base->allowModify || base->category != category
        || base->taczEntityId != weapon->gunId) {
        outError = "基准 TaCZ 武器无效、已禁用或不允许改造";
        return false;
    }
    if (!WeaponProgression::getInstance().hasWeaponAccess(uuid, *base)) {
        outError = "尚未解锁该武器";
        return false;
    }

    // No legacy/baked player NBT can seed the test stack. Rebuild from
    // declarative attachment IDs and trusted templates.
    auto const sourceTemplate = armory.trustedGunTemplateForLoadout(*loadout, editingPrimary);
    auto const rebuilt =
        WhitelistAuditor::rebuildGunStack(*base, weapon->attachments, armory.getAllItems(), cfg.tacz, sourceTemplate);
    if (!rebuilt.ok || rebuilt.meta.gunId != base->taczEntityId) {
        outError = "无法从军械库重建试装武器: " + rebuilt.error;
        return false;
    }
    auto gun = TaczNbtCodec::decodeItemStack(rebuilt.bakedItemNbtB64);
    if (!gun || !TaczNbtCodec::isTaczGun(*gun, cfg.tacz)) {
        outError = "无法解码试装武器";
        return false;
    }

    SandboxSession session;
    session.sessionToken = createSessionToken();
    if (session.sessionToken.empty() || !gun->mUserData) {
        outError = "无法创建改枪会话标记";
        return false;
    }
    session.baseWeapon        = *base;
    session.originalWeapon    = *weapon;
    session.sourceTemplate    = sourceTemplate;
    session.trustedInitialGun = rebuilt.bakedItemNbtB64;
    session.loadoutSlotIndex  = loadoutSlotIndex;
    session.editingPrimary    = editingPrimary;
    session.startedTick       = currentTick;
    markIssued(*gun, session.sessionToken, kGunToken, true);
    // A stock attachment may be moved out of the gun during refit. Tag its actual
    // item NBT as well.
    auto gunData = gun->mUserData->clone();
    for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const& id = rebuilt.meta.attachmentIds[i];
        if (id.empty()) continue;
        auto const key = toNbtKey(static_cast<AttachmentSlot>(i));
        if (!gunData->contains(key, Tag::Compound)
            || !(*gunData)[key].get<CompoundTag>().contains("tag", Tag::Compound)) {
            outError = "标准武器缺少配件物品数据";
            return false;
        }
        auto&      data       = (*gunData)[key].get<CompoundTag>()["tag"].get<CompoundTag>();
        auto const virtualOem = virtualOemTag(data);
        if (!virtualOem) {
            outError = "标准武器的原厂配件来源无效";
            return false;
        }
        auto const token = "installed:" + std::to_string(i);
        markIssuedData(data, session.sessionToken, token);
        session.issuedAttachments.push_back({token, id, static_cast<AttachmentSlot>(i), *virtualOem});
    }
    gun->setUserData(std::move(gunData));

    auto  cancel = TaczNbtCodec::createTaggedUtilityItem("minecraft:barrier", "§c放弃并退出改枪沙盒",
                                                         {"§7不保存并恢复背包"}, kActionTag, kCancelToken);
    auto  save   = TaczNbtCodec::createTaggedUtilityItem("minecraft:emerald", "§a保存并退出改枪沙盒",
                                                         {"§7审核白名单并保存"}, kActionTag, kSaveToken);
    auto& inv    = player.getInventory();
    if (inv.getContainerSize() != kNativeInventorySlots || cancel.isNull() || save.isNull()) {
        outError = "无法创建改枪沙盒操作工具";
        return false;
    }
    markIssued(cancel, session.sessionToken, kCancelToken);
    markIssued(save, session.sessionToken, kSaveToken);

    std::vector<std::pair<int, ItemStack>> attachments;
    std::unordered_set<std::string>        offered;
    int                                    nextSlot = 1;
    int const                              lastSlot = std::min(inv.getContainerSize() - 1, kLastSeedSlot);
    for (std::size_t i = 0; i < kAttachmentSlotCount && nextSlot <= lastSlot; ++i) {
        auto const slot = static_cast<AttachmentSlot>(i);
        if (slot == AttachmentSlot::ExtendedMag) continue; // Managed physical magazine exchanges are unsupported.
        for (auto const& option : armory.getAttachmentsForSlot(slot, base->id, rebuilt.bakedItemNbtB64)) {
            if (nextSlot > lastSlot) break;
            auto item = TaczNbtCodec::decodeItemStack(option.rawItemNbtB64);
            if (!item || !TaczNbtCodec::isTaczAttachment(*item, cfg.tacz)) continue;
            auto const id = TaczNbtCodec::extractAttachmentId(*item);
            if (!id || id->empty() || *id != option.taczEntityId || virtualOemTag(*item->mUserData) != false
                || !offered.insert(*id).second)
                continue;
            auto const token = "attachment:" + std::to_string(nextSlot);
            markIssued(*item, session.sessionToken, token);
            session.issuedAttachments.push_back({token, *id, slot, false});
            attachments.emplace_back(nextSlot, *item);
            ++nextSlot;
            if (nextSlot == kCancelSlot) nextSlot = kSaveSlot + 1;
        }
    }

    // Close any plugin UI first; a supported runtime must also have settled real
    // containers/cursor and prevented any new untrusted inventory transaction
    // before granting the policy check below.
    UiRouter::getInstance().closeAllUi(player);
    Room* room = nullptr;
    if (!canEnter(player, outError) || !refitContext(player, uuid, room, outError)) return false;
    if (room) session.roomId = room->config().id;
    {
        std::lock_guard lock(mMutex);
        if (!mSessions.emplace(uuid, session).second) {
            outError = "改枪会话已存在";
            return false;
        }
    }
    bool mayHaveMutatedInventory = false;
    try {
        // Protect before mutation, but don't clear a single slot until the durable
        // snapshot is written.
        if (!room
            && !PlayerSnapshotStore::getInstance().captureAndSave(player, std::string(kStandaloneSnapshot), {},
                                                                  outError)) {
            std::lock_guard lock(mMutex);
            mSessions.erase(uuid);
            return false;
        }
        if (!ownsSnapshot(uuid, session.roomId, outError)) {
            std::lock_guard lock(mMutex);
            mSessions.erase(uuid);
            return false;
        }
        if (ArenaProtector::hasOpenVanillaScreen(player)) {
            outError = "背包界面尚未关闭，未发放试装物品；请关闭后重试或重新登录";
            if (room) {
                std::lock_guard lock(mMutex);
                mSessions.erase(uuid);
            } else {
                // The durable snapshot already exists; retain protection until
                // cleanup or rejoin instead of touching inventory with a cursor.
                std::lock_guard lock(mMutex);
                mSessions.at(uuid).closing = true;
            }
            return false;
        }
        mayHaveMutatedInventory = true;
        if (room) {
            auto& member             = *room->findPlayer(uuid);
            member.inGunsmithSandbox = true;
            member.ready             = false;
            member.lastActiveTick    = currentTick;
        }
        PlayerSnapshotStore::clearPlayerInventory(player);
        inv.setItem(kGunSlot, *gun);
        inv.setItem(kCancelSlot, cancel);
        inv.setItem(kSaveSlot, save);
        for (auto const& [slot, item] : attachments) inv.setItem(slot, item);
        player.refreshInventory();
        IssuedInventory issued;
        if (!inspectIssuedInventory(player, session, cfg.tacz, issued)) {
            outError = "试装武器或操作工具未成功发放";
            std::string cleanup;
            if (!finishSession(player, true, cleanup)) outError += "；" + cleanup;
            return false;
        }
        {
            std::lock_guard lock(mMutex);
            auto&           active = mSessions.at(uuid);
            if (active.closing) {
                outError = "改枪沙盒在发放时已进入回收状态";
                return false;
            }
            active.issuedReady = true;
        }
        return true;
    } catch (std::exception const& e) {
        outError = std::string("无法装备改枪沙盒: ") + e.what();
        if (mayHaveMutatedInventory) {
            std::string cleanup;
            if (!finishSession(player, true, cleanup)) outError += "；" + cleanup;
        } else {
            std::lock_guard lock(mMutex);
            mSessions.erase(uuid);
        }
        return false;
    }
} catch (std::exception const& e) {
    outError = std::string("无法准备改枪沙盒: ") + e.what();
    return false;
}

bool GunsmithSandbox::saveAndExit(Player& player, std::string& outError) {
    outError.clear();
    auto const uuid    = player.getUuid().asString();
    auto const session = getSession(uuid);
    if (!session) {
        outError = "当前未处于改枪沙盒中";
        return false;
    }
    if (!session->issuedReady || session->closing) {
        outError = "试装会话尚未准备或已结束，请放弃退出以重试恢复背包";
        return false;
    }
    auto fail = [&](std::string error) {
        std::string cleanup;
        if (!finishSession(player, true, cleanup)) error += "；" + cleanup;
        outError = std::move(error);
        return false;
    };
    try {
        if (ArenaProtector::hasOpenVanillaScreen(player)) {
            outError = "请先关闭原版容器或物品栏，并清空光标上的物品";
            return false;
        }
        Room* room = nullptr;
        if (!authorizePolicy(player, outError) || !refitContext(player, uuid, room, outError)) return fail(outError);
        if (session->roomId != (room ? room->config().id : std::string{})
            || (room && !room->findPlayer(uuid)->inGunsmithSandbox)) {
            return fail("改枪沙盒所属房间或成员状态已更改");
        }
        if (!ownsSnapshot(uuid, session->roomId, outError)) return fail(outError);
        auto const& cfg = ConfigManager::getInstance().get();
        if (sessionExpired(session->startedTick, RoomManager::getInstance().currentTick(),
                           cfg.loadout.sandboxTimeoutSec))
            return fail("试装会话已超时");
        if (session->loadoutSlotIndex < 1 || session->loadoutSlotIndex > cfg.loadout.maxCustomSlotsPerPlayer) {
            return fail("原自定义方案槽位已停用");
        }
        auto& armory = ArmoryManager::getInstance();
        if (!armory.refitCapabilityAvailable(outError)) return fail(outError);
        auto const base = armory.findItem(session->baseWeapon.id);
        if (!base || *base != session->baseWeapon || !base->enabled || !base->allowModify
            || !WeaponProgression::getInstance().hasWeaponAccess(uuid, *base)) {
            return fail("基准武器或解锁状态在改枪期间已更改，请重新打开改枪界面");
        }
        auto const loadout = armory.getPlayerLoadout(uuid, session->loadoutSlotIndex);
        if (!loadout || (session->editingPrimary ? loadout->primary : loadout->secondary) != session->originalWeapon
            || armory.trustedGunTemplateForLoadout(*loadout, session->editingPrimary) != session->sourceTemplate) {
            return fail("目标自定义武器在改枪期间已更改，请重新打开改枪界面");
        }

        IssuedInventory issued;
        if (!inspectIssuedInventory(player, *session, cfg.tacz, issued)) {
            return fail("改枪沙盒的武器、配件或操作工具与本次发放不一致");
        }
        auto const& gun   = player.getInventory().getItem(kGunSlot);
        auto const  audit = WhitelistAuditor::auditGunStack(gun, *base, armory.getAllItems(), cfg.tacz, true,
                                                            session->trustedInitialGun);
        if (!audit.ok || audit.meta.gunId != session->originalWeapon.gunId || audit.bakedItemNbtB64.empty()) {
            return fail("白名单审核未通过: " + audit.error);
        }
        auto const canonical = TaczNbtCodec::decodeItemStack(audit.bakedItemNbtB64);
        if (!canonical || canonical->mCount != 1 || isTemporaryItem(*canonical)
            || TaczNbtCodec::readCustomTag(*canonical, kActionTag)) {
            return fail("白名单审核未生成独立的标准武器");
        }
        if (!authorizePolicy(player, outError)) return fail(outError);
        CustomizedWeaponSpec spec;
        spec.baseArmoryId    = base->id;
        spec.gunId           = audit.meta.gunId;
        spec.fireMode        = audit.meta.fireMode;
        spec.attachments     = audit.meta.attachmentIds;
        spec.bakedItemNbtB64 = audit.bakedItemNbtB64;
        if (!armory.saveAuditedWeaponToCustomSlot(uuid, session->loadoutSlotIndex, session->editingPrimary, spec,
                                                  outError)) {
            return fail(outError.empty() ? "无法保存自定义方案" : outError);
        }
    } catch (std::exception const& e) {
        return fail(std::string("改枪沙盒审核或保存失败: ") + e.what());
    }
    if (!finishSession(player, true, outError)) {
        outError = "改枪方案已保存；" + outError;
        return false;
    }
    return true;
}

bool GunsmithSandbox::finishSession(Player& player, bool restoreWaitingToolbar, std::string& outError) {
    outError.clear();
    auto const  uuid = player.getUuid().asString();
    std::string roomId;
    {
        std::lock_guard lock(mMutex);
        auto const      it = mSessions.find(uuid);
        if (it == mSessions.end()) {
            outError = "当前未处于改枪沙盒中";
            return false;
        }
        it->second.closing = true; // Protection stays active, and save cannot be attempted again.
        roomId             = it->second.roomId;
    }

    try {
        UiRouter::getInstance().closeAllUi(player);
        if (ArenaProtector::hasOpenVanillaScreen(player)) {
            outError = "请先关闭原版容器或物品栏，并清空光标上的物品，再重试恢复背包";
            return false;
        }
        auto* room   = RoomManager::getInstance().findPlayerRoom(uuid);
        auto* member = room && room->config().id == roomId ? room->findPlayer(uuid) : nullptr;
        if (!ownsSnapshot(uuid, roomId, outError)) {
            // No verified recovery record: never destroy unrelated inventory.
            purgeSandboxItems(player);
            outError = "原背包恢复未完成，请重试或重新登录: " + outError;
            return false;
        }
        if (roomId.empty() ? room != nullptr : member == nullptr) {
            // A stale session cannot clear inventory owned by a different context.
            purgeSandboxItems(player);
            outError = "原背包所属场景已更改，请重新登录以恢复背包";
            return false;
        }
        if (player.isDead()) {
            purgeSandboxItems(player);
            outError = "玩家已死亡，请复活后重试或重新登录以恢复背包";
            return false;
        }
        PlayerSnapshotStore::clearPlayerInventory(player);
        if (hasTemporaryItems(player)) {
            outError = "沙盒物品回收未完成，请重新登录以恢复背包";
            return false;
        }
        if (roomId.empty()) {
            auto& snapshots = PlayerSnapshotStore::getInstance();
            if (!snapshots.restoreSnapshot(player, false, ConfigManager::getInstance().get().globalLobby, outError)) {
                outError = "原背包恢复未完成，请重试或重新登录: " + outError;
                return false;
            }
        } else {
            if (restoreWaitingToolbar && isWaitingForRefit(room->state())) room->giveWaitingToolbar(player, *member);
            member->inGunsmithSandbox = false;
        }
    } catch (std::exception const& e) {
        outError = std::string("沙盒回收未完成，请重试或重新登录: ") + e.what();
        return false;
    }

    std::lock_guard lock(mMutex);
    mSessions.erase(uuid);
    return true;
}

bool GunsmithSandbox::cancelAndExit(Player& player, std::string& outError) {
    return finishSession(player, true, outError);
}

bool GunsmithSandbox::forceAbortByUuid(std::string const& uuid, Player* onlinePlayer, std::string* outError) {
    if (outError) outError->clear();
    if (onlinePlayer && onlinePlayer->getUuid().asString() != uuid) {
        if (outError) *outError = "改枪沙盒回收时玩家 UUID 不匹配";
        return false;
    }
    if (!isInSandbox(uuid)) {
        if (onlinePlayer && hasTemporaryItems(*onlinePlayer)) {
            if (ArenaProtector::hasOpenVanillaScreen(*onlinePlayer)) {
                if (outError) *outError = "请先关闭原版容器或物品栏，再回收沙盒物品";
                return false;
            }
            purgeSandboxItems(*onlinePlayer);
        }
        return true;
    }
    if (!onlinePlayer) {
        // A disconnected player can only be restored from the existing ACTIVE
        // snapshot at the next join.
        std::lock_guard lock(mMutex);
        mSessions.erase(uuid);
        return true;
    }
    std::string error;
    bool const  ok = finishSession(*onlinePlayer, false, error);
    if (outError) *outError = std::move(error);
    return ok;
}

void GunsmithSandbox::onPlayerDisconnect(Player& player) {
    auto const uuid    = player.getUuid().asString();
    auto const session = getSession(uuid);
    // Disconnect does not consume the durable snapshot. The join path retries
    // recovery, even if the server saved the player's temporary inventory before
    // (or crashed during) this callback.
    try {
        if (session) UiRouter::getInstance().closeAllUi(player);
    } catch (std::exception const& e) {
        logger().warn("改枪玩家 {} 断线时未能关闭界面: {}", uuid, e.what());
    }
    try {
        // An active screen/cursor cannot be purged safely. Join recovery runs
        // before gameplay resumes and retains the durable original snapshot.
        if (!ArenaProtector::hasOpenVanillaScreen(player)) purgeSandboxItems(player);
    } catch (std::exception const& e) {
        logger().warn("改枪玩家 {} 断线时未能回收试装物品，将在重连时重试: {}", uuid, e.what());
    }
    if (session) {
        if (!session->roomId.empty()) {
            if (auto* room = RoomManager::getInstance().findPlayerRoom(uuid);
                room && room->config().id == session->roomId) {
                if (auto* member = room->findPlayer(uuid)) member->inGunsmithSandbox = false;
            }
        }
        std::lock_guard lock(mMutex);
        mSessions.erase(uuid);
    }
}

void GunsmithSandbox::tickTimeouts(Level& level, uint64_t currentTick, int timeoutSec) {
    struct ActiveSession {
        std::string uuid;
        std::string roomId;
        uint64_t    startedTick;
    };
    std::vector<ActiveSession> sessions;
    {
        std::lock_guard lock(mMutex);
        sessions.reserve(mSessions.size());
        for (auto const& [uuid, session] : mSessions) {
            // Notify once; an incomplete restore is retried by cancel or rejoin.
            if (!session.closing) sessions.push_back({uuid, session.roomId, session.startedTick});
        }
    }
    for (auto const& session : sessions) {
        auto const parsedUuid = mce::UUID::tryFromString(session.uuid);
        auto*      player     = parsedUuid ? level.getPlayer(*parsedUuid) : nullptr;
        if (!player) continue;
        std::string cause;
        Room*       room = nullptr;
        if (sessionExpired(session.startedTick, currentTick, timeoutSec)) {
            cause = "试装会话已超时";
        } else if (authorizePolicy(*player, cause, false) && refitContext(*player, session.uuid, room, cause)) {
            if (session.roomId == (room ? room->config().id : std::string{})
                && (!room || room->findPlayer(session.uuid)->inGunsmithSandbox))
                continue;
            cause = "试装会话所在区域已更改";
        }
        std::string cleanup;
        if (finishSession(*player, true, cleanup))
            player->sendMessage("§e[改枪沙盒] " + cause + "，已放弃并退出。");
        else
            player->sendMessage("§c[改枪沙盒] " + cause + "；" + cleanup);
    }
}

bool GunsmithSandbox::handleUtilityAction(Player& player, ItemStackBase const& item) {
    auto const session = getSession(player.getUuid().asString());
    if (!session) return isTemporaryItem(item);

    auto const  slot     = player.getSelectedItemSlot();
    auto const& selected = player.getSelectedItem();
    bool const cancel = slot == kCancelSlot && isControl(item, session->sessionToken, kCancelToken, "minecraft:barrier")
                        && isControl(selected, session->sessionToken, kCancelToken, "minecraft:barrier");
    bool const save   = slot == kSaveSlot && isControl(item, session->sessionToken, kSaveToken, "minecraft:emerald")
                        && isControl(selected, session->sessionToken, kSaveToken, "minecraft:emerald");
    if (save || cancel) {
        std::string error;
        bool const  ok = cancel ? cancelAndExit(player, error) : saveAndExit(player, error);
        if (!ok)
            player.sendMessage("§c[改枪沙盒] " + error);
        else
            player.sendMessage(cancel ? "§e[改枪沙盒] 已放弃并退出。" : "§a[改枪沙盒] 已保存并退出。");
    }
    return true; // Never send any sandbox item use to the world.
}

bool GunsmithSandbox::isTemporaryItem(ItemStackBase const& item) {
    if (item.isNull() || !item.mUserData) return false;
    auto const& data = *item.mUserData;
    if (hasTemporaryTag(data)) return true;
    for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const key = toNbtKey(static_cast<AttachmentSlot>(i));
        if (!data.contains(key, Tag::Compound)) continue;
        auto const& entry = data[key].get<CompoundTag>();
        if (hasTemporaryTag(entry)
            || (entry.contains("tag", Tag::Compound) && hasTemporaryTag(entry["tag"].get<CompoundTag>()))) {
            return true;
        }
    }
    return false;
}

void GunsmithSandbox::purgeSandboxItems(Player& player) {
    auto&       inv     = player.getInventory();
    bool        changed = false;
    auto const& empty   = ItemStack::EMPTY_ITEM();
    for (int slot = 0; slot < inv.getContainerSize(); ++slot) {
        if (!isTemporaryItem(inv.getItem(slot))) continue;
        inv.setItem(slot, empty);
        changed = true;
    }
    for (auto slot : kArmorSlots) {
        if (!isTemporaryItem(player.getArmor(slot))) continue;
        player.setArmor(slot, empty);
        changed = true;
    }
    if (isTemporaryItem(player.getOffhandSlot())) {
        player.setOffhandSlot(empty);
        changed = true;
    }
    if (changed) player.refreshInventory();
}

} // namespace gamemod_tacz

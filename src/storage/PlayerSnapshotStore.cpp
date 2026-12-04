#include "storage/PlayerSnapshotStore.h"

#include "combat/ArenaProtector.h"
#include "core/Logger.h"

#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/platform/UUID.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include "mc/world/attribute/BaseAttributeMap.h"
#include "mc/world/attribute/SharedAttributes.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/item/SaveContextFactory.h"
#include "mc/world/level/GameType.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/storage/LevelStorage.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace gamemod_tacz {
namespace {

constexpr std::array<SharedTypes::Legacy::ArmorSlot, 4> kArmorSlots = {
    SharedTypes::Legacy::ArmorSlot::Head,
    SharedTypes::Legacy::ArmorSlot::Torso,
    SharedTypes::Legacy::ArmorSlot::Legs,
    SharedTypes::Legacy::ArmorSlot::Feet,
};

int64_t nowEpochSec() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::vector<uint8_t> toBytes(std::string const& s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::string_view fromBytes(std::vector<uint8_t> const& v) {
    return std::string_view(reinterpret_cast<char const*>(v.data()), v.size());
}

float readAttributeValue(Player const& player, Attribute const& attr, float fallback) {
    auto ref = player.getAttribute(attr);
    if (AttributeInstance const* ptr = ref.mPtr; ptr != nullptr) {
        return static_cast<float>(ptr->mCurrentValue);
    }
    return fallback;
}

std::vector<uint8_t> serializeInventory(Player const& player) {
    auto ctx  = SaveContextFactory::createCloneSaveContext();
    auto root = std::make_unique<CompoundTag>();

    auto&     inv  = player.getInventory();
    int const size = inv.getContainerSize();
    for (int i = 0; i < size; ++i) {
        ItemStack const& stack = inv.getItem(i);
        if (stack.isNull()) continue;
        auto saved = stack.save(*ctx);
        if (!saved) throw std::runtime_error("Failed to encode occupied snapshot slot");
        (*root)[std::to_string(i)] = std::move(*saved);
    }
    return toBytes(root->toBinaryNbt(true));
}

std::vector<uint8_t> serializeArmor(Player const& player) {
    auto ctx  = SaveContextFactory::createCloneSaveContext();
    auto root = std::make_unique<CompoundTag>();

    for (size_t i = 0; i < kArmorSlots.size(); ++i) {
        ItemStack const& stack = player.getArmor(kArmorSlots[i]);
        if (stack.isNull()) continue;
        auto saved = stack.save(*ctx);
        if (!saved) throw std::runtime_error("Failed to encode occupied snapshot slot");
        (*root)[std::to_string(i)] = std::move(*saved);
    }
    return toBytes(root->toBinaryNbt(true));
}

std::vector<uint8_t> serializeOffhand(Player const& player) {
    auto ctx  = SaveContextFactory::createCloneSaveContext();
    auto root = std::make_unique<CompoundTag>();

    ItemStack const& stack = player.getOffhandSlot();
    if (!stack.isNull()) {
        auto saved = stack.save(*ctx);
        if (!saved) throw std::runtime_error("Failed to encode occupied snapshot offhand");
        (*root)["0"] = std::move(*saved);
    }
    return toBytes(root->toBinaryNbt(true));
}

using SavedSlots = std::vector<std::pair<int, ItemStack>>;

SavedSlots decodeSlots(std::vector<uint8_t> const& data, int slotCount) {
    if (data.empty()) throw std::runtime_error("Snapshot NBT is empty");
    auto parsed = CompoundTag::fromBinaryNbt(fromBytes(data), true);
    if (!parsed) throw std::runtime_error("Snapshot NBT is invalid");

    SavedSlots slots;
    for (int i = 0; i < slotCount; ++i) {
        auto const key = std::to_string(i);
        if (!parsed->contains(key)) continue;
        if (!parsed->contains(key, Tag::Compound)) throw std::runtime_error("Invalid item tag in snapshot");
        auto const& tag = (*parsed)[key].get<CompoundTag>();
        auto stack = ItemStack::fromTag(tag);
        if (stack.isNull()) throw std::runtime_error("Snapshot item is not available on this server");
        slots.emplace_back(i, std::move(stack));
    }
    if (slots.size() != parsed->size()) throw std::runtime_error("Snapshot contains out-of-range slots");
    return slots;
}

} // namespace

PlayerSnapshotStore& PlayerSnapshotStore::getInstance() {
    static PlayerSnapshotStore instance;
    return instance;
}

void PlayerSnapshotStore::initialize(SqliteDb* db) { mDb = db; }

bool PlayerSnapshotStore::hasActiveSnapshot(std::string_view uuid) const {
    if (!mDb || !mDb->isOpen()) return true;
    std::string error;
    auto const row = mDb->getActiveSnapshot(uuid, &error);
    return row.has_value() || !error.empty();
}

bool PlayerSnapshotStore::hasActiveSnapshotFor(
    std::string_view uuid, std::string_view contextType, std::string_view roomId, std::string& outError
) const {
    outError.clear();
    if (!mDb || !mDb->isOpen()) {
        outError = "快照数据库未初始化";
        return false;
    }
    auto const row = mDb->getActiveSnapshot(uuid, &outError);
    if (!outError.empty()) return false;
    if (!row) {
        outError = "未找到待恢复的背包快照";
        return false;
    }
    if (row->contextType != contextType || row->roomId != roomId) {
        outError = "待恢复的快照不属于当前会话";
        return false;
    }
    return true;
}

bool PlayerSnapshotStore::captureAndSave(
    Player const&      player,
    std::string const& contextType,
    std::string const& roomId,
    std::string&       outError
) {
    outError.clear();
    if (!mDb || !mDb->isOpen()) {
        outError = "快照数据库未初始化";
        return false;
    }

    if (ArenaProtector::hasOpenVanillaScreen(player)) {
        outError = "请先关闭原版容器/物品栏并放下光标上的物品，再进入游戏会话。";
        return false;
    }
    auto const uuid = player.getUuid().asString();
    // No new context may proceed while an earlier inventory is pending recovery.
    if (mDb->getActiveSnapshot(uuid, &outError)) {
        outError = "仍有待恢复的背包快照；请重新连接或联系管理员。";
        return false;
    }
    if (!outError.empty()) return false;

    PlayerSnapshotRecord rec{};
    rec.uuid         = uuid;
    rec.xuid         = player.getXuid();
    rec.playerName   = player.getRealName();
    rec.contextType  = contextType;
    rec.roomId       = roomId;
    rec.state        = "ACTIVE";
    try {
        rec.inventoryNbt = serializeInventory(player);
        rec.armorNbt     = serializeArmor(player);
        rec.offhandNbt   = serializeOffhand(player);
    } catch (std::exception const& error) {
        outError = std::string("无法保存原背包: ") + error.what();
        return false;
    }
    rec.health       = static_cast<float>(std::max(1, player.getHealth()));
    rec.food         = static_cast<int>(std::lround(readAttributeValue(player, Player::HUNGER(), 20.0f)));
    rec.xpLevel      = static_cast<int>(std::lround(readAttributeValue(player, Player::LEVEL(), 0.0f)));
    rec.gamemode     = static_cast<int>(player.getPlayerGameType());
    rec.origin       = getPlayerLocation(player);
    rec.createdAt    = nowEpochSec();

    if (!mDb->saveActiveSnapshot(rec)) {
        outError = "保存原背包快照失败: " + mDb->lastError();
        return false;
    }
    return true;
}

bool PlayerSnapshotStore::restoreSnapshot(
    Player&                  player,
    bool                     teleportToGlobalLobby,
    GlobalLobbyConfig const& lobby,
    std::string&             outError
) {
    outError.clear();
    if (!mDb || !mDb->isOpen()) {
        outError = "快照数据库未初始化";
        return false;
    }

    auto const uuid = player.getUuid().asString();
    auto       opt  = mDb->getActiveSnapshot(uuid, &outError);
    if (!outError.empty()) return false;
    if (!opt) {
        if (teleportToGlobalLobby && lobby.configured) {
            teleportPlayer(player, lobby.spawn);
            if (lobby.healOnReturn) {
                healAndFeed(player);
            }
        }
        return true;
    }

    PlayerSnapshotRecord const& rec = *opt;

    // Decode and validate everything before mutating the live inventory. Keep the
    // ACTIVE snapshot if a missing mod or corrupt payload prevents recovery.
    auto& inv = player.getInventory();
    SavedSlots inventory, armor, offhand;
    try {
        inventory = decodeSlots(rec.inventoryNbt, inv.getContainerSize());
        armor = decodeSlots(rec.armorNbt, static_cast<int>(kArmorSlots.size()));
        offhand = decodeSlots(rec.offhandNbt, 1);
    } catch (std::exception const& error) {
        outError = std::string("无法读取原背包: ") + error.what();
        return false;
    }

    clearPlayerInventory(player);
    for (auto const& [slot, stack] : inventory) inv.setItem(slot, stack);
    for (auto const& [slot, stack] : armor) player.setArmor(kArmorSlots[static_cast<std::size_t>(slot)], stack);
    for (auto const& entry : offhand) player.setOffhandSlot(entry.second);
    player.refreshInventory();

    // 3. Restore attributes, XP, gamemode
    player.removeAllEffects();
    player.setPlayerGameType(static_cast<GameType>(rec.gamemode));
    player.resetPlayerLevel();
    if (rec.xpLevel > 0) {
        player.addLevels(rec.xpLevel);
    }

    // The server exposes only the const getter, though this live owner's map is mutable.
    auto* attrs = const_cast<BaseAttributeMap*>(player.getAttributes().get());
    if (attrs) {
        float const maxHp = static_cast<float>(std::max(1, player.getMaxHealth()));
        (void)attrs->setCurrentValue(SharedAttributes::HEALTH(), std::clamp(rec.health, 1.0f, maxHp));
        (void)attrs->setCurrentValue(Player::HUNGER(), static_cast<float>(std::clamp(rec.food, 0, 20)));
        (void)attrs->setCurrentValue(Player::SATURATION(), 5.0f);
        (void)attrs->setCurrentValue(Player::EXHAUSTION(), 0.0f);
    }

    // 4. Teleport destination
    if (teleportToGlobalLobby) {
        if (lobby.configured) {
            teleportPlayer(player, lobby.spawn);
        } else {
            logger().warn("全局大厅尚未配置 (/game setlobby)，将玩家 {} 兜底传回原坐标", player.getRealName());
            teleportPlayer(player, rec.origin);
        }
        if (lobby.healOnReturn) {
            healAndFeed(player);
        }
    } else {
        teleportPlayer(player, rec.origin);
    }

    // Persist the restored player before deleting the recovery record; otherwise
    // a BDS crash before the next autosave could leave only its temporary kit on disk.
    auto& storage = player.getLevel().getLevelStorage();
    storage.save(player);
    storage.flushToPermanentStorage();
    if (!mDb->markSnapshotRestoredAndDelete(uuid)) {
        outError = "清理已还原快照失败: " + mDb->lastError();
        return false;
    }

    return true;
}

bool PlayerSnapshotStore::recoverIfActiveOnJoin(Player& player, GlobalLobbyConfig const& lobby) {
    auto const uuid = player.getUuid().asString();
    if (!hasActiveSnapshot(uuid)) {
        return false;
    }
    std::string err;
    bool const  ok = restoreSnapshot(player, true, lobby, err);
    if (ok) {
        logger().info("已为异常断线/重连玩家 {} 自动恢复原背包并返回全局大厅", player.getRealName());
        player.sendMessage("§a[GameMOD] §f检测到你上次异常退出对局，已自动还原原背包并传送回全局大厅。");
    } else {
        logger().error("恢复玩家 {} 快照失败: {}", player.getRealName(), err);
    }
    return ok;
}

void PlayerSnapshotStore::clearPlayerInventory(Player& player) {
    auto& inv = player.getInventory();
    inv.clearInventory(-1);
    ItemStack const& empty = ItemStack::EMPTY_ITEM();
    for (auto slot : kArmorSlots) {
        player.setArmor(slot, empty);
    }
    player.setOffhandSlot(empty);
    player.refreshInventory();
}

void PlayerSnapshotStore::healAndFeed(Player& player) {
    player.removeAllEffects();
    // The server exposes only the const getter, though this live owner's map is mutable.
    auto* attrs = const_cast<BaseAttributeMap*>(player.getAttributes().get());
    if (attrs) {
        float const maxHp = static_cast<float>(std::max(1, player.getMaxHealth()));
        (void)attrs->setCurrentValue(SharedAttributes::HEALTH(), maxHp);
        (void)attrs->setCurrentValue(Player::HUNGER(), 20.0f);
        (void)attrs->setCurrentValue(Player::SATURATION(), 20.0f);
        (void)attrs->setCurrentValue(Player::EXHAUSTION(), 0.0f);
    }
}

Location PlayerSnapshotStore::getPlayerLocation(Player const& player) {
    Vec3 const& pos = player.getPosition();
    Vec2 const& rot = player.getRotation();
    Location    loc{};
    loc.dimension = static_cast<int>(player.getDimensionId());
    loc.x         = pos.x;
    loc.y         = pos.y;
    loc.z         = pos.z;
    loc.pitch     = rot.x;
    loc.yaw       = rot.y;
    return loc;
}

void PlayerSnapshotStore::teleportPlayer(Player& player, Location const& loc) {
    player.teleport(Vec3{loc.x, loc.y, loc.z}, DimensionType{loc.dimension}, Vec2{loc.pitch, loc.yaw});
}

} // namespace gamemod_tacz

#include "armory/WhitelistAuditor.h"

#include "armory/TaczNbtCodec.h"
#include "core/Types.h"

#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/world/item/ItemStack.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace gamemod_tacz::WhitelistAuditor {

namespace {

[[nodiscard]] std::string extractInstalledAttachmentId(CompoundTag const& attCompound) {
    if (attCompound.contains("tag", Tag::Compound)) {
        CompoundTag const& subTag = attCompound["tag"].get<CompoundTag>();
        if (subTag.contains("AttachmentId", Tag::String)) {
            return static_cast<std::string const&>(subTag["AttachmentId"].get<StringTag>());
        }
    }
    if (attCompound.contains("AttachmentId", Tag::String)) {
        return static_cast<std::string const&>(attCompound["AttachmentId"].get<StringTag>());
    }
    return {};
}

[[nodiscard]] bool containsId(std::vector<std::string> const& list, std::string const& value) noexcept {
    if (value.empty()) {
        return false;
    }
    return std::find(list.begin(), list.end(), value) != list.end();
}

} // namespace

bool isAttachmentAllowedForWeapon(
    std::string const&             attachmentId,
    AttachmentSlot                 slot,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory
) {
    if (attachmentId.empty()) {
        return true;
    }

    ArmoryItem const* matched = nullptr;
    for (auto const& item : allArmory) {
        if (!item.enabled || item.category != ArmoryCategory::Attachment) {
            continue;
        }
        if (item.taczEntityId != attachmentId && item.id != attachmentId) {
            continue;
        }
        if (item.attachmentSlot.has_value() && *item.attachmentSlot != slot) {
            continue;
        }
        matched = &item;
        break;
    }

    if (matched == nullptr) {
        return false;
    }

    if (!baseWeapon.allowedAttachmentIds.empty()) {
        bool const whitelisted = containsId(baseWeapon.allowedAttachmentIds, attachmentId)
                              || containsId(baseWeapon.allowedAttachmentIds, matched->id)
                              || containsId(baseWeapon.allowedAttachmentIds, matched->taczEntityId);
        if (!whitelisted) {
            return false;
        }
    }

    return true;
}

AuditResult auditGunStack(
    ItemStack const&               stack,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory,
    TaczConfig const&              taczCfg,
    bool                           strictWhitelist
) {
    AuditResult result;

    if (stack.isNull()) {
        result.error = "待校验武器物品为空";
        return result;
    }

    ItemStack sanitized = stack.clone();
    if (sanitized.isNull()) {
        result.error = "无法克隆待校验武器";
        return result;
    }

    bool const isTacz = TaczNbtCodec::isTaczGun(sanitized, taczCfg);
    if (!isTacz) {
        // Non-TaCZ fallback testing path when baseWeapon itself is a vanilla/non-TaCZ item.
        if (!baseWeapon.taczEntityId.empty()) {
            result.error = "物品不是有效的 TaCZ 枪械 (" + taczCfg.gunItemId + ")";
            return result;
        }

        std::string expectedType;
        if (!baseWeapon.rawItemNbtB64.empty()) {
            if (auto baseStack = TaczNbtCodec::decodeItemStack(baseWeapon.rawItemNbtB64);
                baseStack && !baseStack->isNull()) {
                expectedType = baseStack->getTypeName();
            }
        }
        if (expectedType.empty()) {
            expectedType = baseWeapon.iconItemId;
        }
        if (!expectedType.empty()
            && detail::toAsciiLower(sanitized.getTypeName()) != detail::toAsciiLower(expectedType)) {
            result.error = "武器物品类型与基准武器不一致";
            return result;
        }

        TaczNbtCodec::clearSandboxMarker(sanitized);
        if (sanitized.mUserData && sanitized.mUserData->contains(TaczNbtCodec::kItemLockKey)) {
            auto userData = sanitized.mUserData->clone();
            userData->erase(TaczNbtCodec::kItemLockKey);
            sanitized.setUserData(std::move(userData));
        }
        sanitized.set(1);

        result.bakedItemNbtB64 = TaczNbtCodec::encodeItemStack(sanitized);
        if (result.bakedItemNbtB64.empty()) {
            result.error = "编码审核后武器 NBT 失败";
            return result;
        }
        result.ok = true;
        return result;
    }

    auto initialMeta = TaczNbtCodec::extractGunMeta(sanitized);
    if (!initialMeta) {
        result.error = "无法读取枪械 GunId 元数据";
        return result;
    }

    if (!baseWeapon.taczEntityId.empty() && initialMeta->gunId != baseWeapon.taczEntityId) {
        result.error = "枪械 GunId (" + initialMeta->gunId + ") 与基准武器 (" + baseWeapon.taczEntityId + ") 不一致";
        return result;
    }

    auto userData = sanitized.mUserData ? sanitized.mUserData->clone() : std::make_unique<CompoundTag>();

    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const slot   = static_cast<AttachmentSlot>(i);
        auto const nbtKey = toNbtKey(slot);

        if (!userData->contains(nbtKey)) {
            continue;
        }
        if (!userData->contains(nbtKey, Tag::Compound)) {
            if (strictWhitelist) {
                result.error = "枪械配件标签结构非法: " + std::string(nbtKey);
                return result;
            }
            userData->erase(nbtKey);
            continue;
        }

        CompoundTag& attCompound = (*userData)[nbtKey].get<CompoundTag>();
        std::string  attId       = extractInstalledAttachmentId(attCompound);
        if (attId.empty()) {
            userData->erase(nbtKey);
            continue;
        }

        if (!isAttachmentAllowedForWeapon(attId, slot, baseWeapon, allArmory)) {
            if (strictWhitelist) {
                result.error = "配件不在允许白名单中: " + attId + " (" + std::string(toDisplayName(slot)) + ")";
                return result;
            }
            userData->erase(nbtKey);
            continue;
        }

        // Anti-duplication: enforce Count = 1b and strip sandbox/lock markers from attachment sub-compound.
        attCompound["Count"] = ByteTag{1};
        attCompound.erase(TaczNbtCodec::kSandboxMarkerKey);
        attCompound.erase(TaczNbtCodec::kItemLockKey);
        if (attCompound.contains("tag", Tag::Compound)) {
            CompoundTag& subTag = attCompound["tag"].get<CompoundTag>();
            subTag.erase(TaczNbtCodec::kSandboxMarkerKey);
            subTag.erase(TaczNbtCodec::kItemLockKey);
        }
    }

    userData->erase(TaczNbtCodec::kSandboxMarkerKey);
    userData->erase(TaczNbtCodec::kItemLockKey);
    if (!userData->contains("HasBulletInBarrel", Tag::Byte)) {
        (*userData)["HasBulletInBarrel"] = ByteTag{1};
    }

    sanitized.setUserData(std::move(userData));
    sanitized.set(1);

    auto cleanMeta = TaczNbtCodec::extractGunMeta(sanitized);
    if (!cleanMeta) {
        result.error = "审核后枪械元数据校验失败";
        return result;
    }

    result.bakedItemNbtB64 = TaczNbtCodec::encodeItemStack(sanitized);
    if (result.bakedItemNbtB64.empty()) {
        result.error = "编码审核后武器 NBT 失败";
        return result;
    }

    result.meta = std::move(*cleanMeta);
    result.ok   = true;
    return result;
}

} // namespace gamemod_tacz::WhitelistAuditor

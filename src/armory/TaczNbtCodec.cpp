#include "armory/TaczNbtCodec.h"

#include "core/Base64.h"
#include "core/Types.h"

#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/safety/RedactableString.h"
#include "mc/world/item/ItemStackBase.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/item/SaveContextFactory.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace gamemod_tacz::TaczNbtCodec {

namespace {

[[nodiscard]] CompoundTag const* resolveUserDataTag(CompoundTag const& tag) noexcept {
    // Saved ItemStack tags wrap mUserData inside "tag" alongside outer "Name"/"Count"/"Damage".
    if (tag.contains("tag", Tag::Compound) && tag.contains("Name", Tag::String)) {
        return &tag["tag"].get<CompoundTag>();
    }
    return &tag;
}

[[nodiscard]] std::string readStringOrEmpty(CompoundTag const& tag, std::string_view key) {
    if (!tag.contains(key, Tag::String)) {
        return {};
    }
    return static_cast<std::string const&>(tag[key].get<StringTag>());
}

[[nodiscard]] bool matchesItemType(ItemStackBase const& stack, std::string_view configuredId, std::string_view fallback) {
    if (stack.isNull()) {
        return false;
    }
    std::string_view const expected = configuredId.empty() ? fallback : configuredId;
    return detail::toAsciiLower(stack.getTypeName()) == detail::toAsciiLower(expected);
}

[[nodiscard]] std::unique_ptr<CompoundTag> cloneOrCreateUserData(ItemStackBase const& stack) {
    if (stack.mUserData) {
        return stack.mUserData->clone();
    }
    return std::make_unique<CompoundTag>();
}

[[nodiscard]] ArmoryItem const*
findAttachmentArmoryItem(std::vector<ArmoryItem> const& armoryItems, std::string const& idOrEntityId) noexcept {
    for (auto const& item : armoryItems) {
        if (item.category != ArmoryCategory::Attachment) {
            continue;
        }
        if (item.taczEntityId == idOrEntityId || item.id == idOrEntityId) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

std::vector<uint8_t> encodeItemStackBinary(ItemStack const& stack) {
    if (stack.isNull()) {
        return {};
    }
    auto ctx = SaveContextFactory::createCloneSaveContext();
    if (!ctx) {
        return {};
    }
    auto tag = stack.save(*ctx);
    if (!tag) {
        return {};
    }
    std::string const bin = tag->toBinaryNbt(true);
    return std::vector<uint8_t>(bin.begin(), bin.end());
}

std::optional<ItemStack> decodeItemStackBinary(std::vector<uint8_t> const& bin) {
    if (bin.empty()) {
        return std::nullopt;
    }
    std::string_view const view(reinterpret_cast<char const*>(bin.data()), bin.size());
    auto                   tag = CompoundTag::fromBinaryNbt(view, true);
    if (!tag) {
        return std::nullopt;
    }
    ItemStack stack = ItemStack::fromTag(*tag);
    if (stack.isNull()) {
        return std::nullopt;
    }
    return stack;
}

std::string encodeItemStack(ItemStack const& stack) {
    auto const bin = encodeItemStackBinary(stack);
    if (bin.empty()) {
        return {};
    }
    return base64EncodeBytes(bin);
}

std::optional<ItemStack> decodeItemStack(std::string const& b64) {
    if (b64.empty()) {
        return std::nullopt;
    }
    auto bin = base64DecodeBytes(b64);
    if (!bin || bin->empty()) {
        return std::nullopt;
    }
    return decodeItemStackBinary(*bin);
}

std::optional<TaczGunMeta> extractGunMeta(CompoundTag const& tag) {
    CompoundTag const* userData = resolveUserDataTag(tag);
    if (!userData) {
        return std::nullopt;
    }

    std::string gunId = readStringOrEmpty(*userData, "GunId");
    if (gunId.empty()) {
        return std::nullopt;
    }

    TaczGunMeta meta;
    meta.gunId    = std::move(gunId);
    meta.fireMode = readStringOrEmpty(*userData, "GunFireMode");
    if (userData->contains("GunCurrentAmmoCount", Tag::Int)) {
        meta.ammoCount = (*userData)["GunCurrentAmmoCount"].get<IntTag>().data;
    }
    if (userData->contains("HasBulletInBarrel", Tag::Byte)) {
        meta.hasBulletInBarrel = ((*userData)["HasBulletInBarrel"].get<ByteTag>().data != 0);
    }

    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const key = toNbtKey(static_cast<AttachmentSlot>(i));
        if (!userData->contains(key, Tag::Compound)) {
            continue;
        }
        CompoundTag const& attCompound = (*userData)[key].get<CompoundTag>();
        std::string        attId;
        if (attCompound.contains("tag", Tag::Compound)) {
            attId = readStringOrEmpty(attCompound["tag"].get<CompoundTag>(), "AttachmentId");
        } else {
            attId = readStringOrEmpty(attCompound, "AttachmentId");
        }
        if (!attId.empty()) {
            meta.attachmentIds[i] = std::move(attId);
        }
    }

    return meta;
}

std::optional<TaczGunMeta> extractGunMeta(ItemStackBase const& stack) {
    if (stack.isNull() || !stack.mUserData) {
        return std::nullopt;
    }
    return extractGunMeta(*stack.mUserData);
}

std::optional<std::string> extractAttachmentId(CompoundTag const& tag) {
    CompoundTag const* userData = resolveUserDataTag(tag);
    if (!userData) {
        return std::nullopt;
    }
    std::string attId = readStringOrEmpty(*userData, "AttachmentId");
    if (attId.empty()) {
        return std::nullopt;
    }
    return attId;
}

std::optional<std::string> extractAttachmentId(ItemStackBase const& stack) {
    if (stack.isNull() || !stack.mUserData) {
        return std::nullopt;
    }
    return extractAttachmentId(*stack.mUserData);
}

std::optional<std::string> extractAmmoId(CompoundTag const& tag) {
    CompoundTag const* userData = resolveUserDataTag(tag);
    if (!userData) {
        return std::nullopt;
    }
    std::string ammoId = readStringOrEmpty(*userData, "AmmoId");
    if (ammoId.empty()) {
        return std::nullopt;
    }
    return ammoId;
}

std::optional<std::string> extractAmmoId(ItemStackBase const& stack) {
    if (stack.isNull() || !stack.mUserData) {
        return std::nullopt;
    }
    return extractAmmoId(*stack.mUserData);
}

bool isTaczGun(ItemStackBase const& stack, TaczConfig const& cfg) {
    return matchesItemType(stack, cfg.gunItemId, "tacz:modern_kinetic_gun") && extractGunMeta(stack).has_value();
}

bool isTaczAttachment(ItemStackBase const& stack, TaczConfig const& cfg) {
    return matchesItemType(stack, cfg.attachmentItemId, "tacz:attachment") && extractAttachmentId(stack).has_value();
}

bool isTaczAmmo(ItemStackBase const& stack, TaczConfig const& cfg) {
    return matchesItemType(stack, cfg.ammoItemId, "tacz:ammo") && extractAmmoId(stack).has_value();
}

bool isTaczAmmoBox(ItemStackBase const& stack, TaczConfig const& cfg) {
    return matchesItemType(stack, cfg.ammoBoxItemId, "tacz:ammo_box");
}

std::optional<std::string> composeCustomizedGun(
    std::string const&                                   baseGunNbtB64,
    std::array<std::string, kAttachmentSlotCount> const& targetAttachmentIds,
    std::vector<ArmoryItem> const&                       armoryItems,
    std::string const&                                   fireModeOverride,
    std::string&                                         outError
) {
    outError.clear();

    auto stackOpt = decodeItemStack(baseGunNbtB64);
    if (!stackOpt || stackOpt->isNull()) {
        outError = "基础武器 NBT 解码失败";
        return std::nullopt;
    }

    auto              userData   = cloneOrCreateUserData(*stackOpt);
    TaczConfig const& taczCfg    = ConfigManager::getInstance().get().tacz;
    std::string const defAttType = taczCfg.attachmentItemId.empty() ? std::string("tacz:attachment")
                                                                    : taczCfg.attachmentItemId;

    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        auto const         slot     = static_cast<AttachmentSlot>(i);
        auto const         nbtKey   = toNbtKey(slot);
        std::string const& targetId = targetAttachmentIds[i];

        if (targetId.empty()) {
            userData->erase(nbtKey);
            continue;
        }

        ArmoryItem const* matched    = findAttachmentArmoryItem(armoryItems, targetId);
        std::string       attEntity  = (matched && !matched->taczEntityId.empty()) ? matched->taczEntityId : targetId;
        std::string       attItemId  = defAttType;
        CompoundTag       attSubTag;

        if (matched && !matched->rawItemNbtB64.empty()) {
            if (auto attStackOpt = decodeItemStack(matched->rawItemNbtB64); attStackOpt && !attStackOpt->isNull()) {
                if (std::string typeName = attStackOpt->getTypeName(); !typeName.empty()) {
                    attItemId = std::move(typeName);
                }
                if (attStackOpt->mUserData) {
                    attSubTag = *attStackOpt->mUserData;
                    attSubTag.erase(kSandboxMarkerKey);
                    attSubTag.erase(kItemLockKey);
                    if (matched->taczEntityId.empty()) {
                        if (auto extracted = extractAttachmentId(attSubTag); extracted && !extracted->empty()) {
                            attEntity = *extracted;
                        }
                    }
                }
            }
        }

        attSubTag["AttachmentId"] = StringTag{attEntity};

        CompoundTag attEntry;
        attEntry["id"]    = StringTag{attItemId};
        attEntry["Count"] = ByteTag{1};
        attEntry["tag"]   = std::move(attSubTag);

        (*userData)[nbtKey] = std::move(attEntry);
    }

    userData->erase(kSandboxMarkerKey);
    userData->erase(kItemLockKey);

    if (!fireModeOverride.empty()) {
        (*userData)["GunFireMode"] = StringTag{fireModeOverride};
    }
    (*userData)["HasBulletInBarrel"] = ByteTag{1};

    stackOpt->setUserData(std::move(userData));
    stackOpt->set(1);

    std::string encoded = encodeItemStack(*stackOpt);
    if (encoded.empty()) {
        outError = "合成武器 NBT 编码失败";
        return std::nullopt;
    }
    return encoded;
}

ItemStack createAmmoBox(std::string const& ammoId, int totalRounds, int level, TaczConfig const& cfg) {
    ItemStack         stack;
    std::string const itemId = cfg.ammoBoxItemId.empty() ? std::string("tacz:ammo_box") : cfg.ammoBoxItemId;
    stack.reinit(itemId, 1, 0);
    if (stack.isNull()) {
        return stack;
    }

    auto      userData      = cloneOrCreateUserData(stack);
    int const clampedLevel  = std::clamp(level, 0, 2);
    int const clampedRounds = std::max(0, totalRounds);
    if (!ammoId.empty()) {
        (*userData)["AmmoId"] = StringTag{ammoId};
    }
    (*userData)["AmmoCount"] = IntTag{clampedRounds};
    (*userData)["Level"]     = IntTag{clampedLevel};
    (*userData)["Creative"]  = ByteTag{0};
    stack.setUserData(std::move(userData));
    return stack;
}

ItemStack createAmmoStack(std::string const& ammoId, int count, TaczConfig const& cfg) {
    ItemStack         stack;
    std::string const itemId       = cfg.ammoItemId.empty() ? std::string("tacz:ammo") : cfg.ammoItemId;
    int const         clampedCount = std::clamp(count, 1, 64);
    stack.reinit(itemId, clampedCount, 0);
    if (stack.isNull()) {
        return stack;
    }

    auto userData = cloneOrCreateUserData(stack);
    if (!ammoId.empty()) {
        (*userData)["AmmoId"] = StringTag{ammoId};
    }
    stack.setUserData(std::move(userData));
    return stack;
}

ItemStack createTaggedUtilityItem(
    std::string const&              itemId,
    std::string const&              displayName,
    std::vector<std::string> const& lore,
    std::string const&              tagKey,
    std::string const&              tagValue,
    bool                            lockInSlot
) {
    ItemStack stack;
    stack.reinit(itemId, 1, 0);
    if (stack.isNull()) {
        return stack;
    }

    if (!displayName.empty()) {
        stack.setCustomName(Bedrock::Safety::RedactableString(displayName));
    }
    if (!lore.empty()) {
        stack.setCustomLore(lore);
    }

    auto userData = cloneOrCreateUserData(stack);
    if (!tagKey.empty()) {
        (*userData)[tagKey] = StringTag{tagValue};
    }
    if (lockInSlot) {
        (*userData)[kItemLockKey] = ByteTag{1};
    }
    stack.setUserData(std::move(userData));
    return stack;
}

std::optional<std::string> readCustomTag(ItemStackBase const& stack, std::string const& tagKey) {
    if (stack.isNull() || !stack.mUserData || tagKey.empty()) {
        return std::nullopt;
    }
    if (!stack.mUserData->contains(tagKey, Tag::String)) {
        return std::nullopt;
    }
    return static_cast<std::string const&>((*stack.mUserData)[tagKey].get<StringTag>());
}

void markSandboxItem(ItemStack& stack) {
    if (stack.isNull()) {
        return;
    }
    auto userData                = cloneOrCreateUserData(stack);
    (*userData)[kSandboxMarkerKey] = ByteTag{1};
    stack.setUserData(std::move(userData));
}

void clearSandboxMarker(ItemStack& stack) {
    if (stack.isNull() || !stack.mUserData || !stack.mUserData->contains(kSandboxMarkerKey)) {
        return;
    }
    auto userData = stack.mUserData->clone();
    userData->erase(kSandboxMarkerKey);
    stack.setUserData(std::move(userData));
}

bool isSandboxItem(ItemStackBase const& stack) {
    if (stack.isNull() || !stack.mUserData) {
        return false;
    }
    if (stack.mUserData->contains(kSandboxMarkerKey, Tag::Byte)) {
        return (*stack.mUserData)[kSandboxMarkerKey].get<ByteTag>().data != 0;
    }
    return stack.mUserData->contains(kSandboxMarkerKey);
}

ItemStack createTeamHelmet(TeamId team) {
    ItemStack stack;
    if (team != TeamId::Red && team != TeamId::Blue) {
        return stack;
    }

    stack.reinit("minecraft:leather_helmet", 1, 0);
    if (stack.isNull()) {
        return stack;
    }

    stack.setUnbreakable(true);
    std::string const displayName = (team == TeamId::Red) ? "§c红队战盔" : "§9蓝队战盔";
    stack.setCustomName(Bedrock::Safety::RedactableString(displayName));

    auto           userData = cloneOrCreateUserData(stack);
    uint32_t const colorU32 = (team == TeamId::Red) ? 0xFFCC2222u : 0xFF2266EEu;
    (*userData)["customColor"]  = IntTag{static_cast<int>(colorU32)};
    (*userData)[kItemLockKey]   = ByteTag{1};
    stack.setUserData(std::move(userData));
    return stack;
}

} // namespace gamemod_tacz::TaczNbtCodec

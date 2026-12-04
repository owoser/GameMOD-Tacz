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

int readAmmoBoxRounds(ItemStackBase const& stack) {
    if (stack.isNull() || !stack.mUserData) return 0;
    auto const& tag = *stack.mUserData;
    for (auto const* key : {"Creative", "AllTypeCreative"}) {
        if (tag.contains(key, Tag::Byte) && tag[key].get<ByteTag>().data != 0) return 1000000;
    }
    return tag.contains("AmmoCount", Tag::Int) ? std::clamp(tag["AmmoCount"].get<IntTag>().data, 0, 1000000) : 0;
}

bool isTaczItemType(ItemStackBase const& stack, TaczConfig const& cfg) {
    return matchesItemType(stack, cfg.gunItemId, "tacz:modern_kinetic_gun")
        || matchesItemType(stack, cfg.attachmentItemId, "tacz:attachment")
        || matchesItemType(stack, cfg.ammoItemId, "tacz:ammo")
        || matchesItemType(stack, cfg.ammoBoxItemId, "tacz:ammo_box");
}

std::unique_ptr<CompoundTag> serializeInstalledAttachment(ItemStack const& stack) {
    auto context = SaveContextFactory::createCloneSaveContext();
    if (stack.isNull() || !context) return {};
    auto saved = stack.save(*context);
    if (!saved || !saved->contains("tag", Tag::Compound)) return {};
    (*saved)["id"] = StringTag{stack.getTypeName()};
    (*saved)["Count"] = ByteTag{1};
    return saved;
}

std::string selectedAdapter(CompoundTag const& gunTag, AttachmentSlot slot) {
    auto const key = toNbtKey(slot);
    if (key.empty() || !gunTag.contains("SlotAdapters", Tag::Compound)) return {};
    return readStringOrEmpty(gunTag["SlotAdapters"].get<CompoundTag>(), key.substr(10));
}

void fillMagazine(ItemStack& stack, int capacity, bool chambered, std::string const& fireMode) {
    if (stack.isNull() || capacity <= 0) return;
    auto tag = cloneOrCreateUserData(stack);
    (*tag)["GunCurrentAmmoCount"] = IntTag{capacity};
    (*tag)["HasBulletInBarrel"] = ByteTag{static_cast<signed char>(chambered)};
    if (!fireMode.empty()) (*tag)["GunFireMode"] = StringTag{fireMode};
    tag->erase("HeatAmount");
    tag->erase("OverHeated");
    tag->erase("DummyAmmo");
    tag->erase("MaxDummyAmmo");
    tag->erase("TaczAttachmentRevision");
    stack.setUserData(std::move(tag));
    stack.set(1);
}

void clearInstalledAttachments(ItemStack& stack) {
    if (stack.isNull() || !stack.mUserData) return;
    auto tag = stack.mUserData->clone();
    for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) tag->erase(toNbtKey(static_cast<AttachmentSlot>(i)));
    tag->erase("SlotAdapters");
    tag->erase("TaczBuiltinZoomNumber");
    stack.setUserData(std::move(tag));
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

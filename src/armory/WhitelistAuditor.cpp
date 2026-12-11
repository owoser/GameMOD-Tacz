#include "armory/WhitelistAuditor.h"

#include "armory/TaczNbtCodec.h"
#include "armory/TaczPackCatalog.h"

#include "integration/TaczGateway.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/world/item/ItemStack.h"

#include <algorithm>
#include <utility>

namespace gamemod_tacz::WhitelistAuditor {
namespace {

std::string readString(CompoundTag const& data, std::string_view key) {
    return data.contains(key, Tag::String) ? static_cast<std::string const&>(data[key].get<StringTag>()) : std::string{};
}

void clearUtilityData(CompoundTag& tag) {
    // Strip obsolete markers from stored templates without depending on the retired ABI.
    tag.erase("gamemod_tacz_sandbox");
    tag.erase("gamemod_tacz_refit_session");
    tag.erase("gamemod_tacz_sandbox_session");
    tag.erase("gamemod_tacz_sandbox_item");
    tag.erase(TaczNbtCodec::kItemLockKey);
    tag.erase(TaczNbtCodec::kActionTagKey);
    tag.erase(TaczNbtCodec::kInspectTempKey);
}

bool allowedByArmory(ArmoryItem const& attachment, AttachmentSlot slot, ArmoryItem const& base) {
    if (!base.enabled || !attachment.enabled || attachment.category != ArmoryCategory::Attachment
        || attachment.taczEntityId.empty() || (attachment.attachmentSlot && *attachment.attachmentSlot != slot)) return false;
    return base.allowedAttachmentIds.empty()
        || std::ranges::find(base.allowedAttachmentIds, attachment.id) != base.allowedAttachmentIds.end()
        || std::ranges::find(base.allowedAttachmentIds, attachment.taczEntityId) != base.allowedAttachmentIds.end();
}

ArmoryItem const* resolveAttachment(std::string const& id, AttachmentSlot slot, ArmoryItem const& base,
                                   std::vector<ArmoryItem> const& allArmory) {
    ArmoryItem const* result = nullptr;
    for (auto const& item : allArmory) {
        if (item.taczEntityId != id && item.id != id) continue;
        if (!allowedByArmory(item, slot, base)) continue;
        if (result && (result->taczEntityId != item.taczEntityId || result->rawItemNbtB64 != item.rawItemNbtB64)) {
            return nullptr; // Do not guess when an alias or multiple differing templates collide.
        }
        result = &item;
    }
    return result;
}

bool isEnabledGun(ArmoryItem const& base) {
    return base.enabled && !base.taczEntityId.empty()
        && (base.category == ArmoryCategory::Primary || base.category == ArmoryCategory::Secondary);
}

bool matchesTrustedGun(ArmoryItem const& base, ItemStack const& stack, TaczConfig const& cfg) {
    if (TaczNbtCodec::isRetiredRefitItem(stack) || !TaczNbtCodec::isTaczGun(stack, cfg)) return false;
    auto const meta = TaczNbtCodec::extractGunMeta(stack);
    return meta && matchesTemplateGunIdentity(base.taczEntityId, TaczGateway::getGunId(stack), meta->gunId);
}

std::optional<ItemStack> trustedGun(ArmoryItem const& base, std::string const& trustedTemplateB64, TaczConfig const& cfg) {
    if (!isEnabledGun(base)) return std::nullopt;
    auto stack = TaczNbtCodec::decodeItemStack(trustedTemplateB64.empty() ? base.rawItemNbtB64 : trustedTemplateB64);
    if (!stack || !matchesTrustedGun(base, *stack, cfg)) return std::nullopt;
    // Audit a private copy: only issued stacks are locked against native modifications.
    TaczGateway::setAttachmentLock(*stack, false);
    return stack;
}

std::optional<ItemStack> factoryGun(ArmoryItem const& base, TaczConfig const& cfg) {
    if (!isEnabledGun(base)) return std::nullopt;
    auto stack = TaczGateway::buildGunStack(base.taczEntityId, 0, false);
    if (!matchesTrustedGun(base, stack, cfg)) return std::nullopt;
    return stack;
}

// nullopt denotes a malformed data shape, empty denotes a legitimately vacant slot.
std::optional<std::string> installedId(CompoundTag const& root, AttachmentSlot slot, std::string_view attachmentType) {
    auto const key = toNbtKey(slot);
    if (!root.contains(key)) return std::string{};
    if (!root.contains(key, Tag::Compound)) return std::nullopt;
    auto const& entry = root[key].get<CompoundTag>();
    if (entry.empty()) return std::string{};
    if (!entry.contains("id", Tag::String) || !entry.contains("Count", Tag::Byte)) return std::nullopt;
    auto const id = readString(entry, "id");
    auto const count = entry["Count"].get<ByteTag>().data;
    if (id == "minecraft:air" && count == 0) return std::string{};
    if (id != attachmentType || count != 1 || !entry.contains("tag", Tag::Compound)
        || (entry.contains("Name") && readString(entry, "Name") != id)) return std::nullopt;
    auto const attId = readString(entry["tag"].get<CompoundTag>(), "AttachmentId");
    return TaczPackCatalog::normalizeId(attId) == attId && attId != "tacz:empty" ? std::optional(attId) : std::nullopt;
}

std::string_view attachmentItemType(TaczConfig const& cfg) {
    return cfg.attachmentItemId.empty() ? std::string_view("tacz:attachment") : cfg.attachmentItemId;
}

bool hasVirtualOemAttachment(CompoundTag const& root, AttachmentSlot slot, std::string_view expectedId,
                             std::string_view attachmentType) {
    auto const key = toNbtKey(slot);
    if (key.empty() || expectedId.empty()) return false;
    auto const id = installedId(root, slot, attachmentType);
    if (!id || *id != expectedId) return false;
    auto const& tag = root[key].get<CompoundTag>()["tag"].get<CompoundTag>();
    // TaCZ GunItemBuilder writes VirtualOemAttachment as an NBT byte (1b).
    return tag.contains("VirtualOemAttachment", Tag::Byte) && tag["VirtualOemAttachment"].get<ByteTag>().data == 1;
}

void sanitizeInstalledAttachment(CompoundTag& installed) {
    installed["Count"] = ByteTag{1};
    clearUtilityData(installed);
    clearUtilityData(installed["tag"].get<CompoundTag>());
}

CompoundTag const* trustedOemCompound(
    CompoundTag const* source, AttachmentSlot slot, std::string_view desired, std::string_view attachmentType
) {
    if (!source || !hasVirtualOemAttachment(*source, slot, desired, attachmentType)) return nullptr;
    return &(*source)[toNbtKey(slot)].get<CompoundTag>();
}

CompoundTag const* trustedOemCompound(
    std::optional<ItemStack> const& source, AttachmentSlot slot, std::string_view desired, std::string_view attachmentType
) {
    return trustedOemCompound(source && source->mUserData ? source->mUserData.get() : nullptr, slot, desired, attachmentType);
}

AuditResult failure(std::string error) { return {.error = std::move(error)}; }

} // namespace

bool isAttachmentAllowedForWeapon(
    std::string const&             attachmentId,
    AttachmentSlot                 slot,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory
) {
    return attachmentId.empty() || resolveAttachment(attachmentId, slot, baseWeapon, allArmory) != nullptr;
}

bool isCompatibleAttachment(ArmoryItem const& attachment, AttachmentSlot slot, ArmoryItem const& base,
                            std::string const& trustedTemplateB64, TaczConfig const& cfg) {
    if (!base.allowModify || !allowedByArmory(attachment, slot, base)) return false;
    try {
        auto const gun = trustedGun(base, trustedTemplateB64, cfg);
        auto const actual = TaczNbtCodec::decodeItemStack(attachment.rawItemNbtB64);
        if (!gun || !actual || TaczNbtCodec::isRetiredRefitItem(*actual)
            || !TaczNbtCodec::isTaczAttachment(*actual, cfg)
            || TaczNbtCodec::extractAttachmentId(*actual) != attachment.taczEntityId
            || !TaczGateway::allowAttachment(*gun, *actual)) return false;

        std::string error;
        auto const catalog = TaczPackCatalog::runtime(error);
        return catalog && catalog->allows(base.taczEntityId, slot, attachment.taczEntityId,
                                         TaczNbtCodec::selectedAdapter(*gun->mUserData, slot));
    } catch (std::exception const&) {
        return false;
    }
}

std::vector<std::pair<AttachmentSlot, std::string>> extractFactoryOemAttachments(ArmoryItem const& base, TaczConfig const& cfg) {
    std::vector<std::pair<AttachmentSlot, std::string>> result;
    auto const attType = attachmentItemType(cfg);
    auto collect = [&](std::optional<ItemStack> const& gun) {
        if (!gun || !gun->mUserData) return;
        auto const& tag = *gun->mUserData;
        for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
            auto const slot = static_cast<AttachmentSlot>(i);
            auto id = installedId(tag, slot, attType);
            if (!id || !hasVirtualOemAttachment(tag, slot, *id, attType)) continue;
            auto entry = std::pair{slot, std::move(*id)};
            if (std::ranges::find(result, entry) == result.end()) result.push_back(std::move(entry));
        }
    };
    // Independent sources: a malformed stored item does not hide valid factory defaults.
    try { collect(factoryGun(base, cfg)); } catch (std::exception const&) {}
    try { collect(trustedGun(base, {}, cfg)); } catch (std::exception const&) {}
    return result;
}

bool isTrustedVirtualOemAttachment(ArmoryItem const& base, std::string const& trustedTemplateB64,
                                   TaczConfig const& cfg, AttachmentSlot slot, std::string_view attachmentId) {
    auto const attType = attachmentItemType(cfg);
    if (attachmentId.empty() || toNbtKey(slot).empty()) return false;
    try {
        if (trustedOemCompound(trustedGun(base, trustedTemplateB64, cfg), slot, attachmentId, attType)) return true;
        if (trustedOemCompound(factoryGun(base, cfg), slot, attachmentId, attType)) return true;
        return !trustedTemplateB64.empty()
            && trustedOemCompound(trustedGun(base, {}, cfg), slot, attachmentId, attType);
    } catch (std::exception const&) {
        return false;
    }
}

AuditResult rebuildGunStack(
    ArmoryItem const& base, std::array<std::string, kAttachmentSlotCount> const& targetAttachmentIds,
    std::vector<ArmoryItem> const& allArmory, TaczConfig const& cfg, std::string const& trustedTemplateB64
) {
    try {
        TaczPackCatalog::checkForPackChanges();
        std::string error;
        auto const catalog = TaczPackCatalog::runtime(error);
        if (!catalog) return failure(std::move(error));
        auto const* facts = catalog->gun(base.taczEntityId);
        auto stack = trustedGun(base, trustedTemplateB64, cfg);
        if (!facts || !stack) return failure("基础武器类型、GunId 或枪包数据无法验证：" + base.id);
        auto const original = TaczNbtCodec::extractGunMeta(*stack);
        auto tag = stack->mUserData->clone();
        auto const attType = attachmentItemType(cfg);
        std::optional<std::optional<ItemStack>> factory;
        std::optional<std::optional<ItemStack>> armoryFallback;
        auto findOem = [&](AttachmentSlot slot, std::string const& desired) -> CompoundTag const* {
            if (auto const* installed = trustedOemCompound(stack, slot, desired, attType)) return installed;
            if (!factory) factory.emplace(factoryGun(base, cfg));
            if (auto const* official = trustedOemCompound(*factory, slot, desired, attType)) return official;
            if (trustedTemplateB64.empty()) return nullptr; // The current template already is the armory row.
            if (!armoryFallback) armoryFallback.emplace(trustedGun(base, {}, cfg));
            return trustedOemCompound(*armoryFallback, slot, desired, attType);
        };
        for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
            auto const slot = static_cast<AttachmentSlot>(i);
            auto const key = toNbtKey(slot);
            auto const& desired = targetAttachmentIds[i];
            auto const was = installedId(*tag, slot, attType);
            if (!was) return failure("基础武器配件数据无效：" + std::string(key));
            if (desired.empty()) {
                if (!base.allowModify && !was->empty()) return failure("该武器不可卸除配件：" + base.id);
                tag->erase(key);
                continue;
            }
            auto const* row = resolveAttachment(desired, slot, base, allArmory);
            auto const& canonical = row ? row->taczEntityId : desired;
            if (!base.allowModify && *was != canonical) return failure("该武器不可更换配件：" + base.id);
            // An OEM ID can also appear in the regular catalog. Use the marked virtual compound
            // in that case too; a free OEM entitlement must never grant a physical attachment.
            if (auto const* oem = findOem(slot, canonical)) {
                auto installed = *oem;
                sanitizeInstalledAttachment(installed);
                (*tag)[key] = std::move(installed);
                continue;
            }
            if (!row) return failure("配件不在允许白名单或身份不唯一：" + desired);
            auto const templateStack = TaczNbtCodec::decodeItemStack(row->rawItemNbtB64);
            if (!templateStack || TaczNbtCodec::isRetiredRefitItem(*templateStack)
                || !TaczNbtCodec::isTaczAttachment(*templateStack, cfg)
                || TaczNbtCodec::extractAttachmentId(*templateStack) != canonical) {
                return failure("军械库配件 NBT 与登记身份不一致：" + row->id);
            }
            auto const adapter = TaczNbtCodec::selectedAdapter(*tag, slot);
            if (!TaczGateway::allowAttachment(*stack, *templateStack)
                || !catalog->allows(base.taczEntityId, slot, canonical, adapter)) {
                return failure("TaCZ 枪包或运行时不允许该槽位的配件：" + canonical);
            }
            if (*was != canonical) {
                auto compound = TaczNbtCodec::serializeInstalledAttachment(*templateStack);
                if (!compound) return failure("无法序列化军械库配件：" + row->id);
                auto& sub = (*compound)["tag"].get<CompoundTag>();
                // Newly installed physical armory stock must never masquerade as a virtual OEM item.
                sub.erase("VirtualOemAttachment");
                (*tag)[key] = std::move(*compound);
            }
            sanitizeInstalledAttachment((*tag)[key].get<CompoundTag>());
        }
        clearUtilityData(*tag);
        stack->setUserData(std::move(tag));
        std::string const fireMode = std::ranges::find(facts->fireModes, original->fireMode) != facts->fireModes.end()
            ? original->fireMode : facts->fireModes.front();
        // The SDK must see the rebuilt attachments, not the template's old magazine.
        auto const capacity = TaczGateway::queryEffectiveMaxAmmo(*stack);
        if (capacity <= 0) return failure("TaCZ 无法确认改装后的弹匣容量：" + base.id);
        TaczNbtCodec::fillMagazine(*stack, capacity, facts->chambersRound, fireMode);
        auto baked = TaczNbtCodec::encodeItemStack(*stack);
        if (baked.empty()) return failure("编码审核后武器 NBT 失败");
        return {.ok = true, .bakedItemNbtB64 = std::move(baked), .meta = *TaczNbtCodec::extractGunMeta(*stack)};
    } catch (std::exception const&) {
        return failure("枪械或配件模板 NBT 无法安全读取");
    }
}

} // namespace gamemod_tacz::WhitelistAuditor

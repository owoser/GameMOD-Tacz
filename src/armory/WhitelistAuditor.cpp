#include "armory/WhitelistAuditor.h"

#include "armory/TaczNbtCodec.h"
#include "armory/TaczPackCatalog.h"

#include "../../compat/tacz/RefitPolicyAbi.h"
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
    tag.erase(TaczNbtCodec::kSandboxMarkerKey);
    tag.erase(TACZ_REFIT_SESSION_TAG);
    tag.erase("gamemod_tacz_sandbox_session");
    tag.erase("gamemod_tacz_sandbox_item");
    tag.erase(TaczNbtCodec::kItemLockKey);
    tag.erase(TaczNbtCodec::kActionTagKey);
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

std::optional<ItemStack> trustedGun(ArmoryItem const& base, std::string const& trustedTemplateB64, TaczConfig const& cfg) {
    if (!base.enabled || base.taczEntityId.empty()
        || (base.category != ArmoryCategory::Primary && base.category != ArmoryCategory::Secondary)) return std::nullopt;
    auto stack = TaczNbtCodec::decodeItemStack(trustedTemplateB64.empty() ? base.rawItemNbtB64 : trustedTemplateB64);
    if (!stack || !TaczNbtCodec::isTaczGun(*stack, cfg)) return std::nullopt;
    auto const meta = TaczNbtCodec::extractGunMeta(*stack);
    return meta && meta->gunId == base.taczEntityId ? std::move(stack) : std::nullopt;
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
    if (!base.allowModify || !allowedByArmory(attachment, slot, base)
        || cfg.gunItemId != "tacz:modern_kinetic_gun" || cfg.attachmentItemId != "tacz:attachment") return false;
    try {
        std::string error;
        auto const catalog = TaczPackCatalog::runtime(error);
        if (!catalog) return false;
        auto const gun = trustedGun(base, trustedTemplateB64, cfg);
        auto const actual = TaczNbtCodec::decodeItemStack(attachment.rawItemNbtB64);
        return gun && actual && TaczNbtCodec::isTaczAttachment(*actual, cfg)
            && TaczNbtCodec::extractAttachmentId(*actual) == attachment.taczEntityId
            && catalog->allows(base.taczEntityId, slot, attachment.taczEntityId,
                              TaczNbtCodec::selectedAdapter(*gun->mUserData, slot));
    } catch (std::exception const&) {
        return false;
    }
}

AuditResult rebuildGunStack(
    ArmoryItem const& base, std::array<std::string, kAttachmentSlotCount> const& targetAttachmentIds,
    std::vector<ArmoryItem> const& allArmory, TaczConfig const& cfg, std::string const& trustedTemplateB64
) {
    try {
        if (cfg.gunItemId != "tacz:modern_kinetic_gun" || cfg.attachmentItemId != "tacz:attachment") {
            return failure("只支持 TaCZ 1.2.0-beta.1 的真实枪械和配件物品类型");
        }
        TaczPackCatalog::checkForPackChanges();
        std::string error;
        auto const catalog = TaczPackCatalog::runtime(error);
        if (!catalog) return failure(std::move(error));
        auto const* facts = catalog->gun(base.taczEntityId);
        auto stack = trustedGun(base, trustedTemplateB64, cfg);
        if (!facts || !stack) return failure("基础武器类型、GunId 或枪包数据无法验证：" + base.id);
        auto const original = TaczNbtCodec::extractGunMeta(*stack);
        auto tag = stack->mUserData->clone();
        auto const attType = cfg.attachmentItemId.empty() ? std::string_view("tacz:attachment") : cfg.attachmentItemId;
        std::array<std::string, kAttachmentSlotCount> canonical;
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
            if (!row) return failure("配件不在允许白名单或身份不唯一：" + desired);
            canonical[i] = row->taczEntityId;
            if (!base.allowModify && *was != canonical[i]) return failure("该武器不可更换配件：" + base.id);
            auto const adapter = TaczNbtCodec::selectedAdapter(*tag, slot);
            if (!catalog->allows(base.taczEntityId, slot, canonical[i], adapter)) {
                return failure("TaCZ 枪包不允许该槽位的配件：" + canonical[i]);
            }
            auto const templateStack = TaczNbtCodec::decodeItemStack(row->rawItemNbtB64);
            if (!templateStack || !TaczNbtCodec::isTaczAttachment(*templateStack, cfg)
                || TaczNbtCodec::extractAttachmentId(*templateStack) != canonical[i]) {
                return failure("军械库配件 NBT 与登记身份不一致：" + row->id);
            }
            if (*was != canonical[i]) {
                auto compound = TaczNbtCodec::serializeInstalledAttachment(*templateStack);
                if (!compound) return failure("无法序列化军械库配件：" + row->id);
                auto& sub = (*compound)["tag"].get<CompoundTag>();
                // Newly installed physical armory stock must never masquerade as a virtual OEM item.
                sub.erase("VirtualOemAttachment");
                (*tag)[key] = std::move(*compound);
            }
            auto& installed = (*tag)[key].get<CompoundTag>();
            installed["Count"] = ByteTag{1};
            clearUtilityData(installed);
            clearUtilityData(installed["tag"].get<CompoundTag>());
        }
        clearUtilityData(*tag);
        stack->setUserData(std::move(tag));
        std::string const fireMode = std::ranges::find(facts->fireModes, original->fireMode) != facts->fireModes.end()
            ? original->fireMode : facts->fireModes.front();
        auto const capacity = catalog->magazineCapacity(base.taczEntityId, canonical[static_cast<std::size_t>(AttachmentSlot::ExtendedMag)]);
        TaczNbtCodec::fillMagazine(*stack, capacity, facts->chambersRound, fireMode);
        auto baked = TaczNbtCodec::encodeItemStack(*stack);
        if (baked.empty()) return failure("编码审核后武器 NBT 失败");
        return {.ok = true, .bakedItemNbtB64 = std::move(baked), .meta = *TaczNbtCodec::extractGunMeta(*stack)};
    } catch (std::exception const&) {
        return failure("枪械或配件模板 NBT 无法安全读取");
    }
}

AuditResult auditGunStack(ItemStack const& stack, ArmoryItem const& base, std::vector<ArmoryItem> const& allArmory,
                        TaczConfig const& cfg, bool /* strictWhitelist */, std::string const& trustedCurrentGunB64) {
    try {
        auto const meta = TaczNbtCodec::extractGunMeta(stack);
        if (!base.allowModify || !TaczNbtCodec::isTaczGun(stack, cfg) || !meta
            || base.taczEntityId.empty() || meta->gunId != base.taczEntityId || stack.mCount != 1) {
            return failure("待校验的枪械类型、GunId 或数量不正确");
        }
        std::array<std::string, kAttachmentSlotCount> attachments;
        auto const attType = cfg.attachmentItemId.empty() ? std::string_view("tacz:attachment") : cfg.attachmentItemId;
        for (std::size_t i = 0; i < kAttachmentSlotCount; ++i) {
            auto const slot = static_cast<AttachmentSlot>(i);
            auto id = installedId(*stack.mUserData, slot, attType);
            if (!id) return failure("配件物品类型、槽位数据或数量不正确：" + std::string(toNbtKey(slot)));
            auto const& key = toNbtKey(slot);
            if (!id->empty()) {
                auto const& installed = (*stack.mUserData)[key].get<CompoundTag>();
                auto const& sub = installed["tag"].get<CompoundTag>();
                if (sub.contains("VirtualOemAttachment") && !sub.contains("VirtualOemAttachment", Tag::Byte)) {
                    return failure("虚拟原厂配件标记无效");
                }
                // Virtual provenance is kept only if it already exists in the trusted template;
                // a live flag cannot convert generated virtual stock to a physical template.
                if (sub.contains("VirtualOemAttachment", Tag::Byte)
                    && sub["VirtualOemAttachment"].get<ByteTag>().data != 0) {
                    auto const baseline = trustedGun(base, trustedCurrentGunB64, cfg);
                    if (!baseline || installedId(*baseline->mUserData, slot, attType) != *id) {
                        return failure("沙盒不能保存新装入的虚拟原厂配件");
                    }
                    auto const& stored = (*baseline->mUserData)[key].get<CompoundTag>()["tag"].get<CompoundTag>();
                    if (!stored.contains("VirtualOemAttachment", Tag::Byte)
                        || stored["VirtualOemAttachment"].get<ByteTag>().data == 0) {
                        return failure("沙盒不能修改配件的虚拟原厂来源");
                    }
                }
            }
            attachments[i] = std::move(*id);
        }
        // No live mutable tags, fire mode, adapter selections, variants or ammo are copied.
        return rebuildGunStack(base, attachments, allArmory, cfg, trustedCurrentGunB64);
    } catch (std::exception const&) {
        return failure("待校验的枪械 NBT 无法安全读取");
    }
}

} // namespace gamemod_tacz::WhitelistAuditor

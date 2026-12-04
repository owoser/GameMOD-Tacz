#pragma once

#include "armory/LoadoutTypes.h"
#include "core/Config.h"

#include <string>
#include <vector>

class ItemStack;

namespace gamemod_tacz {

namespace WhitelistAuditor {

struct AuditResult {
    bool        ok = false;
    std::string error;
    std::string bakedItemNbtB64;
    TaczGunMeta meta;
};

[[nodiscard]] bool isAttachmentAllowedForWeapon(
    std::string const&             attachmentId,
    AttachmentSlot                 slot,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory
);

[[nodiscard]] AuditResult auditGunStack(
    ItemStack const&               stack,
    ArmoryItem const&              baseWeapon,
    std::vector<ArmoryItem> const& allArmory,
    TaczConfig const&              taczCfg,
    bool                           strictWhitelist,
    std::string const&              trustedCurrentGunB64 = {}
);

// Input is declarative. Never pass a player-owned bakedItemNbtB64 as the template.
[[nodiscard]] AuditResult rebuildGunStack(
    ArmoryItem const& baseWeapon,
    std::array<std::string, kAttachmentSlotCount> const& targetAttachmentIds,
    std::vector<ArmoryItem> const& allArmory,
    TaczConfig const& taczCfg,
    std::string const& trustedTemplateB64 = {}
);

[[nodiscard]] bool isCompatibleAttachment(
    ArmoryItem const& attachment, AttachmentSlot slot, ArmoryItem const& baseWeapon,
    std::string const& trustedTemplateB64, TaczConfig const& cfg
);

} // namespace WhitelistAuditor

using WhitelistAuditor::AuditResult;

} // namespace gamemod_tacz

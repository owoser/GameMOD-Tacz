#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Actor;
class ItemStackBase;

namespace gamemod_tacz::client {

// Stable BedrockOps-owned gun stats preview contract.
// All tacz::api::* types stay strictly encapsulated in ClientTaczGateway.cpp.
struct GunStatsPreview {
    bool valid = false;
    int rpm = 0;
    float damage = 0.0f;
    float effectiveRange = 0.0f;
    float headshotMultiplier = 0.0f;
    float armorIgnore = 0.0f;
    float ammoSpeed = 0.0f;
    float aimTime = 0.0f;
    float weight = 0.0f;
    int silenceDistance = 64;
    bool useSilenceSound = false;
    int maxAmmoCount = 0;

    // Populated during handheld 3D inspect via IGunOperator::getCacheProperty()
    // (or future Java-aligned AttachmentCacheProperty::eval when available).
    bool hasRecoil = false;
    float recoilPitch = 0.0f;
    float recoilYaw = 0.0f;
    bool hasMoveSpeed = false;
    float moveSpeedMult = 1.0f;
};

class ClientTaczGateway {
  public:
    static ClientTaczGateway& getInstance();

    [[nodiscard]] bool available() const;
    [[nodiscard]] GunStatsPreview
    previewGunConfig(std::string_view gunId,
                     std::vector<std::pair<std::string, std::string>> const& attachments) const;
    [[nodiscard]] std::string classifyWeaponType(std::string_view gunId) const;
    [[nodiscard]] std::string_view classifyWeaponIcon(std::string_view gunId) const;
    [[nodiscard]] std::string resolveDisplayName(std::string_view entityId, std::string_view fallbackName) const;
    [[nodiscard]] std::filesystem::path resolveGunTexturePath(std::string_view gunId) const;
    [[nodiscard]] std::filesystem::path resolveAttachmentTexturePath(std::string_view attachmentId) const;
    void clearPackCache();

    [[nodiscard]] bool isGunItem(ItemStackBase const& stack) const;
    [[nodiscard]] bool hasAttachmentLock(ItemStackBase const& stack) const;
    [[nodiscard]] std::string getGunId(ItemStackBase const& stack) const;
    [[nodiscard]] GunStatsPreview previewGunStats(ItemStackBase const& gun) const;
    [[nodiscard]] std::optional<GunStatsPreview> readHeldGunStats(Actor& localPlayer,
                                                                  ItemStackBase const& heldGun) const;
};

} // namespace gamemod_tacz::client

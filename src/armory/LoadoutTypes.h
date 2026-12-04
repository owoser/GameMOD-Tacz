#pragma once

#include "core/Types.h"

#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace gamemod_tacz {

enum class AttachmentSlot : uint8_t {
    Scope       = 0,
    Muzzle      = 1,
    Stock       = 2,
    Grip        = 3,
    ExtendedMag = 4,
    Laser       = 5,
    Count       = 6,
};

inline constexpr size_t kAttachmentSlotCount = static_cast<size_t>(AttachmentSlot::Count);

[[nodiscard]] inline std::string_view toNbtKey(AttachmentSlot slot) noexcept {
    switch (slot) {
    case AttachmentSlot::Scope:
        return "AttachmentSCOPE";
    case AttachmentSlot::Muzzle:
        return "AttachmentMUZZLE";
    case AttachmentSlot::Stock:
        return "AttachmentSTOCK";
    case AttachmentSlot::Grip:
        return "AttachmentGRIP";
    case AttachmentSlot::ExtendedMag:
        return "AttachmentEXTENDED_MAG";
    case AttachmentSlot::Laser:
        return "AttachmentLASER";
    case AttachmentSlot::Count:
        return "";
    }
    return "";
}

[[nodiscard]] inline std::string_view toSlotName(AttachmentSlot slot) noexcept {
    switch (slot) {
    case AttachmentSlot::Scope:
        return "scope";
    case AttachmentSlot::Muzzle:
        return "muzzle";
    case AttachmentSlot::Stock:
        return "stock";
    case AttachmentSlot::Grip:
        return "grip";
    case AttachmentSlot::ExtendedMag:
        return "extended_mag";
    case AttachmentSlot::Laser:
        return "laser";
    case AttachmentSlot::Count:
        return "";
    }
    return "";
}

[[nodiscard]] inline std::string_view toDisplayName(AttachmentSlot slot) noexcept {
    switch (slot) {
    case AttachmentSlot::Scope:
        return "瞄具";
    case AttachmentSlot::Muzzle:
        return "枪口";
    case AttachmentSlot::Stock:
        return "枪托";
    case AttachmentSlot::Grip:
        return "握把";
    case AttachmentSlot::ExtendedMag:
        return "弹匣";
    case AttachmentSlot::Laser:
        return "激光指示器";
    case AttachmentSlot::Count:
        return "未知槽位";
    }
    return "未知槽位";
}

[[nodiscard]] inline std::optional<AttachmentSlot> parseAttachmentSlot(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "scope" || lower == "attachmentscope") {
        return AttachmentSlot::Scope;
    }
    if (lower == "muzzle" || lower == "attachmentmuzzle") {
        return AttachmentSlot::Muzzle;
    }
    if (lower == "stock" || lower == "attachmentstock") {
        return AttachmentSlot::Stock;
    }
    if (lower == "grip" || lower == "attachmentgrip") {
        return AttachmentSlot::Grip;
    }
    if (lower == "extended_mag" || lower == "extendedmag" || lower == "mag" || lower == "attachmentextended_mag") {
        return AttachmentSlot::ExtendedMag;
    }
    if (lower == "laser" || lower == "attachmentlaser") {
        return AttachmentSlot::Laser;
    }
    return std::nullopt;
}

enum class ArmoryCategory : uint8_t {
    Primary    = 0,
    Secondary  = 1,
    Melee      = 2,
    Tactical   = 3,
    Attachment = 4,
};

[[nodiscard]] inline std::string_view toString(ArmoryCategory category) noexcept {
    switch (category) {
    case ArmoryCategory::Primary:
        return "primary";
    case ArmoryCategory::Secondary:
        return "secondary";
    case ArmoryCategory::Melee:
        return "melee";
    case ArmoryCategory::Tactical:
        return "tactical";
    case ArmoryCategory::Attachment:
        return "attachment";
    }
    return "primary";
}

[[nodiscard]] inline std::string_view toDisplayName(ArmoryCategory category) noexcept {
    switch (category) {
    case ArmoryCategory::Primary:
        return "主武器";
    case ArmoryCategory::Secondary:
        return "副武器";
    case ArmoryCategory::Melee:
        return "近战武器";
    case ArmoryCategory::Tactical:
        return "战术装备";
    case ArmoryCategory::Attachment:
        return "武器配件";
    }
    return "主武器";
}

[[nodiscard]] inline std::optional<ArmoryCategory> parseArmoryCategory(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "primary") {
        return ArmoryCategory::Primary;
    }
    if (lower == "secondary") {
        return ArmoryCategory::Secondary;
    }
    if (lower == "melee") {
        return ArmoryCategory::Melee;
    }
    if (lower == "tactical") {
        return ArmoryCategory::Tactical;
    }
    if (lower == "attachment") {
        return ArmoryCategory::Attachment;
    }
    return std::nullopt;
}

struct TaczGunMeta {
    std::string                                    gunId;
    std::string                                    fireMode;
    int                                            ammoCount         = 0;
    bool                                           hasBulletInBarrel = true;
    std::array<std::string, kAttachmentSlotCount>  attachmentIds;

    [[nodiscard]] bool operator==(TaczGunMeta const&) const noexcept = default;
};

struct ArmoryItem {
    std::string                   id;
    ArmoryCategory                category          = ArmoryCategory::Primary;
    std::string                   displayName;
    std::string                   subCategory;
    std::string                   iconItemId        = "minecraft:iron_horse_armor";
    std::vector<std::string>      lore;
    bool                          isBareGun         = false;
    bool                          allowModify       = true;
    std::optional<AttachmentSlot> attachmentSlot;
    std::string                   taczEntityId;
    std::string                   defaultAmmoId;
    int                           defaultAmmoStacks = 3;
    std::vector<std::string>      allowedAttachmentIds;
    std::string                   rawItemNbtB64;
    bool                          enabled           = true;
    int                           requiredKills     = 0; // One-time unlock price in earned kill points.

    [[nodiscard]] bool operator==(ArmoryItem const&) const noexcept = default;
};

struct KitSlotItem {
    int         hotbarSlot = 0;
    std::string rawItemNbtB64;
    std::string armoryItemId;

    [[nodiscard]] bool operator==(KitSlotItem const&) const noexcept = default;
};

struct PresetKit {
    std::string                  id;
    std::string                  displayName;
    std::string                  description;
    std::string                  iconItemId         = "minecraft:iron_chestplate";
    bool                         isDefault          = false;
    bool                         allowCustomizeBase = true;
    std::vector<KitSlotItem>     items;
    std::optional<BlockLocation> previewChestLoc;
    bool                         enabled            = true;

    [[nodiscard]] bool operator==(PresetKit const&) const noexcept = default;
};

struct CustomizedWeaponSpec {
    std::string                                   baseArmoryId;
    std::string                                   gunId;
    std::string                                   fireMode = "AUTO";
    std::array<std::string, kAttachmentSlotCount> attachments;
    std::string                                   bakedItemNbtB64;

    [[nodiscard]] bool empty() const noexcept {
        return baseArmoryId.empty() && gunId.empty() && bakedItemNbtB64.empty();
    }

    [[nodiscard]] bool operator==(CustomizedWeaponSpec const&) const noexcept = default;
};

enum class LoadoutSourceType : uint8_t {
    FromBareGun     = 0,
    FromPresetClone = 1,
};

[[nodiscard]] inline std::string_view toString(LoadoutSourceType source) noexcept {
    switch (source) {
    case LoadoutSourceType::FromBareGun:
        return "bare_gun";
    case LoadoutSourceType::FromPresetClone:
        return "preset_clone";
    }
    return "bare_gun";
}

[[nodiscard]] inline std::optional<LoadoutSourceType> parseLoadoutSourceType(std::string_view text) noexcept {
    auto const lower = detail::toAsciiLower(text);
    if (lower == "bare_gun" || lower == "from_bare_gun" || lower == "frombaregun") {
        return LoadoutSourceType::FromBareGun;
    }
    if (lower == "preset_clone" || lower == "from_preset_clone" || lower == "frompresetclone") {
        return LoadoutSourceType::FromPresetClone;
    }
    return std::nullopt;
}

struct PlayerCustomLoadout {
    std::string                         uuid;
    int                                 slotIndex = 1;
    std::string                         name      = "自定义方案";
    LoadoutSourceType                   source    = LoadoutSourceType::FromBareGun;
    std::string                         baseKitId;
    std::optional<CustomizedWeaponSpec> primary;
    std::optional<CustomizedWeaponSpec> secondary;
    std::string                         meleeArmoryId;
    std::vector<std::string>            tacticalArmoryIds;
    int64_t                             updatedAtEpoch = 0;

    [[nodiscard]] bool operator==(PlayerCustomLoadout const&) const noexcept = default;
};

struct ArmoryData {
    int                     schemaVersion = 1;
    std::vector<ArmoryItem> items;

    [[nodiscard]] bool operator==(ArmoryData const&) const noexcept = default;
};

struct KitsData {
    int                    schemaVersion = 1;
    std::vector<PresetKit> kits;

    [[nodiscard]] bool operator==(KitsData const&) const noexcept = default;
};

// --- JSON serialization ---

namespace detail {

[[nodiscard]] inline nlohmann::json
attachmentArrayToJson(std::array<std::string, kAttachmentSlotCount> const& arr) {
    nlohmann::json obj = nlohmann::json::object();
    for (size_t i = 0; i < kAttachmentSlotCount; ++i) {
        if (!arr[i].empty()) {
            auto const slot = static_cast<AttachmentSlot>(i);
            obj[std::string(toSlotName(slot))] = arr[i];
        }
    }
    return obj;
}

inline void attachmentArrayFromJson(
    nlohmann::json const&                          val,
    std::array<std::string, kAttachmentSlotCount>& arr
) {
    arr = {};
    if (val.is_object()) {
        for (auto const& [key, entry] : val.items()) {
            if (!entry.is_string()) {
                continue;
            }
            if (auto const slotOpt = parseAttachmentSlot(key); slotOpt.has_value()) {
                auto const idx = static_cast<size_t>(*slotOpt);
                if (idx < kAttachmentSlotCount) {
                    arr[idx] = entry.get<std::string>();
                }
            }
        }
    } else if (val.is_array()) {
        size_t const count = std::min(val.size(), kAttachmentSlotCount);
        for (size_t i = 0; i < count; ++i) {
            if (val[i].is_string()) {
                arr[i] = val[i].get<std::string>();
            }
        }
    }
}

} // namespace detail

inline void to_json(nlohmann::json& j, TaczGunMeta const& m) {
    j = nlohmann::json{
        {"gunId",             m.gunId                                      },
        {"fireMode",          m.fireMode                                   },
        {"ammoCount",         m.ammoCount                                  },
        {"hasBulletInBarrel", m.hasBulletInBarrel                          },
        {"attachmentIds",     detail::attachmentArrayToJson(m.attachmentIds)},
    };
}

inline void from_json(nlohmann::json const& j, TaczGunMeta& m) {
    m = TaczGunMeta{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "gunId", m.gunId);
    detail::jsonReadValue(j, "fireMode", m.fireMode);
    detail::jsonReadValue(j, "ammoCount", m.ammoCount);
    detail::jsonReadValue(j, "hasBulletInBarrel", m.hasBulletInBarrel);
    if (auto const it = j.find("attachmentIds"); it != j.end()) {
        detail::attachmentArrayFromJson(*it, m.attachmentIds);
    }
}

inline void to_json(nlohmann::json& j, ArmoryItem const& item) {
    j = nlohmann::json{
        {"id",                   item.id                         },
        {"category",             std::string(toString(item.category))},
        {"subCategory",          item.subCategory                },
        {"displayName",          item.displayName                },
        {"iconItemId",           item.iconItemId                 },
        {"lore",                 item.lore                       },
        {"isBareGun",            item.isBareGun                  },
        {"allowModify",          item.allowModify                },
        {"taczEntityId",         item.taczEntityId               },
        {"defaultAmmoId",        item.defaultAmmoId              },
        {"defaultAmmoStacks",    item.defaultAmmoStacks          },
        {"allowedAttachmentIds", item.allowedAttachmentIds       },
        {"requiredKills",         item.requiredKills               },
        {"rawItemNbtB64",        item.rawItemNbtB64              },
        {"enabled",              item.enabled                    },
    };
    if (item.attachmentSlot.has_value() && *item.attachmentSlot != AttachmentSlot::Count) {
        j["attachmentSlot"] = std::string(toSlotName(*item.attachmentSlot));
    }
}

inline void from_json(nlohmann::json const& j, ArmoryItem& item) {
    item = ArmoryItem{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "id", item.id);
    if (auto const it = j.find("category"); it != j.end() && it->is_string()) {
        if (auto parsed = parseArmoryCategory(it->get<std::string>()); parsed.has_value()) {
            item.category = *parsed;
        }
    }
    detail::jsonReadValue(j, "subCategory", item.subCategory);
    detail::jsonReadValue(j, "displayName", item.displayName);
    detail::jsonReadValue(j, "iconItemId", item.iconItemId);
    detail::jsonReadValue(j, "lore", item.lore);
    detail::jsonReadValue(j, "isBareGun", item.isBareGun);
    detail::jsonReadValue(j, "allowModify", item.allowModify);
    if (auto const it = j.find("attachmentSlot"); it != j.end() && it->is_string()) {
        if (auto parsed = parseAttachmentSlot(it->get<std::string>()); parsed.has_value()) {
            item.attachmentSlot = *parsed;
        }
    }
    detail::jsonReadValue(j, "taczEntityId", item.taczEntityId);
    detail::jsonReadValue(j, "defaultAmmoId", item.defaultAmmoId);
    detail::jsonReadValue(j, "defaultAmmoStacks", item.defaultAmmoStacks);
    detail::jsonReadValue(j, "allowedAttachmentIds", item.allowedAttachmentIds);
    if (auto const it = j.find("requiredKills"); it != j.end()) {
        if (!it->is_number_integer() || *it < 0 || *it > 1000000) {
            throw std::invalid_argument("requiredKills must be an integer between 0 and 1000000");
        }
        item.requiredKills = it->get<int>();
        if (item.requiredKills != 0 && item.category != ArmoryCategory::Primary
            && item.category != ArmoryCategory::Secondary) {
            throw std::invalid_argument("requiredKills is only supported on primary/secondary weapons");
        }
    }
    detail::jsonReadValue(j, "rawItemNbtB64", item.rawItemNbtB64);
    detail::jsonReadValue(j, "enabled", item.enabled);
}

inline void to_json(nlohmann::json& j, KitSlotItem const& slot) {
    j = nlohmann::json{
        {"hotbarSlot",    slot.hotbarSlot   },
        {"armoryItemId",  slot.armoryItemId },
        {"rawItemNbtB64", slot.rawItemNbtB64},
    };
}

inline void from_json(nlohmann::json const& j, KitSlotItem& slot) {
    slot = KitSlotItem{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "hotbarSlot", slot.hotbarSlot);
    detail::jsonReadValue(j, "armoryItemId", slot.armoryItemId);
    detail::jsonReadValue(j, "rawItemNbtB64", slot.rawItemNbtB64);
}

inline void to_json(nlohmann::json& j, PresetKit const& kit) {
    j = nlohmann::json{
        {"id",                 kit.id                },
        {"displayName",        kit.displayName       },
        {"description",        kit.description       },
        {"iconItemId",         kit.iconItemId        },
        {"isDefault",          kit.isDefault         },
        {"allowCustomizeBase", kit.allowCustomizeBase},
        {"items",              kit.items             },
        {"enabled",            kit.enabled           },
    };
    if (kit.previewChestLoc.has_value()) {
        j["previewChestLoc"] = *kit.previewChestLoc;
    }
}

inline void from_json(nlohmann::json const& j, PresetKit& kit) {
    kit = PresetKit{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "id", kit.id);
    detail::jsonReadValue(j, "displayName", kit.displayName);
    detail::jsonReadValue(j, "description", kit.description);
    detail::jsonReadValue(j, "iconItemId", kit.iconItemId);
    detail::jsonReadValue(j, "isDefault", kit.isDefault);
    detail::jsonReadValue(j, "allowCustomizeBase", kit.allowCustomizeBase);
    if (auto const it = j.find("previewChestLoc"); it != j.end() && it->is_object()) {
        kit.previewChestLoc = it->get<BlockLocation>();
    }
    if (auto const it = j.find("items"); it != j.end() && it->is_array()) {
        kit.items.reserve(it->size());
        for (auto const& elem : *it) {
            if (elem.is_object()) {
                kit.items.push_back(elem.get<KitSlotItem>());
            }
        }
    }
    detail::jsonReadValue(j, "enabled", kit.enabled);
}

inline void to_json(nlohmann::json& j, CustomizedWeaponSpec const& spec) {
    j = nlohmann::json{
        {"baseArmoryId",    spec.baseArmoryId                             },
        {"gunId",           spec.gunId                                    },
        {"fireMode",        spec.fireMode                                 },
        {"attachments",     detail::attachmentArrayToJson(spec.attachments)},
        {"bakedItemNbtB64", spec.bakedItemNbtB64                          },
    };
}

inline void from_json(nlohmann::json const& j, CustomizedWeaponSpec& spec) {
    spec = CustomizedWeaponSpec{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "baseArmoryId", spec.baseArmoryId);
    detail::jsonReadValue(j, "gunId", spec.gunId);
    detail::jsonReadValue(j, "fireMode", spec.fireMode);
    if (auto const it = j.find("attachments"); it != j.end()) {
        detail::attachmentArrayFromJson(*it, spec.attachments);
    }
    detail::jsonReadValue(j, "bakedItemNbtB64", spec.bakedItemNbtB64);
}

inline void to_json(nlohmann::json& j, PlayerCustomLoadout const& loadout) {
    j = nlohmann::json{
        {"uuid",              loadout.uuid                         },
        {"slotIndex",         loadout.slotIndex                    },
        {"name",              loadout.name                         },
        {"source",            std::string(toString(loadout.source))},
        {"baseKitId",         loadout.baseKitId                    },
        {"meleeArmoryId",     loadout.meleeArmoryId                },
        {"tacticalArmoryIds", loadout.tacticalArmoryIds            },
        {"updatedAtEpoch",    loadout.updatedAtEpoch               },
    };
    if (loadout.primary.has_value()) {
        j["primary"] = *loadout.primary;
    } else {
        j["primary"] = nullptr;
    }
    if (loadout.secondary.has_value()) {
        j["secondary"] = *loadout.secondary;
    } else {
        j["secondary"] = nullptr;
    }
}

inline void from_json(nlohmann::json const& j, PlayerCustomLoadout& loadout) {
    loadout = PlayerCustomLoadout{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "uuid", loadout.uuid);
    detail::jsonReadValue(j, "slotIndex", loadout.slotIndex);
    detail::jsonReadValue(j, "name", loadout.name);
    if (auto const it = j.find("source"); it != j.end() && it->is_string()) {
        if (auto parsed = parseLoadoutSourceType(it->get<std::string>()); parsed.has_value()) {
            loadout.source = *parsed;
        }
    }
    detail::jsonReadValue(j, "baseKitId", loadout.baseKitId);
    if (auto const it = j.find("primary"); it != j.end() && it->is_object() && !it->empty()) {
        auto spec = it->get<CustomizedWeaponSpec>();
        if (!spec.empty()) {
            loadout.primary = std::move(spec);
        }
    }
    if (auto const it = j.find("secondary"); it != j.end() && it->is_object() && !it->empty()) {
        auto spec = it->get<CustomizedWeaponSpec>();
        if (!spec.empty()) {
            loadout.secondary = std::move(spec);
        }
    }
    detail::jsonReadValue(j, "meleeArmoryId", loadout.meleeArmoryId);
    detail::jsonReadValue(j, "tacticalArmoryIds", loadout.tacticalArmoryIds);
    detail::jsonReadValue(j, "updatedAtEpoch", loadout.updatedAtEpoch);
}

inline void to_json(nlohmann::json& j, ArmoryData const& data) {
    j = nlohmann::json{
        {"schemaVersion", data.schemaVersion},
        {"items",         data.items        },
    };
}

inline void from_json(nlohmann::json const& j, ArmoryData& data) {
    data = ArmoryData{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "schemaVersion", data.schemaVersion);
    if (auto const it = j.find("items"); it != j.end() && it->is_array()) {
        data.items.reserve(it->size());
        for (auto const& elem : *it) {
            if (elem.is_object()) {
                data.items.push_back(elem.get<ArmoryItem>());
            }
        }
    }
}

inline void to_json(nlohmann::json& j, KitsData const& data) {
    j = nlohmann::json{
        {"schemaVersion", data.schemaVersion},
        {"kits",          data.kits         },
    };
}

inline void from_json(nlohmann::json const& j, KitsData& data) {
    data = KitsData{};
    if (!j.is_object()) {
        return;
    }
    detail::jsonReadValue(j, "schemaVersion", data.schemaVersion);
    if (auto const it = j.find("kits"); it != j.end() && it->is_array()) {
        data.kits.reserve(it->size());
        for (auto const& elem : *it) {
            if (elem.is_object()) {
                data.kits.push_back(elem.get<PresetKit>());
            }
        }
    }
}

} // namespace gamemod_tacz

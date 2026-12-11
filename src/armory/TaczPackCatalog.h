#pragma once

#include "armory/LoadoutTypes.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace gamemod_tacz::TaczPackCatalog {

struct Gun {
    std::string ammoId;
    int magazineCapacity = 30;
    bool chambersRound = false;
    std::vector<std::string> fireModes;
    std::array<bool, kAttachmentSlotCount> slots{};
    std::vector<int> extendedCapacities;
    std::map<std::string, int, std::less<>> exclusiveMagazineLevels;
    std::string displayName;
    std::string gunType;
    bool isPistol = false;

    // Gun-pack index types are open-ended; only normalize their spelling.
    void setIndexedType(std::string_view type) {
        constexpr std::string_view whitespace = " \t\r\n\v\f";
        auto const start = type.find_first_not_of(whitespace);
        gunType = start == std::string_view::npos ? std::string{}
            : detail::toAsciiLower(type.substr(start, type.find_last_not_of(whitespace) - start + 1));
        isPistol = gunType == "pistol";
    }
};

class Catalog {
public:
    [[nodiscard]] Gun const* gun(std::string_view gunId) const;
    [[nodiscard]] std::optional<AttachmentSlot> attachmentSlot(std::string_view attachmentId) const;
    [[nodiscard]] std::string_view displayName(std::string_view id, bool attachment) const;
    [[nodiscard]] bool allows(std::string_view gunId, AttachmentSlot slot, std::string_view attachmentId,
                              std::string_view adapterId = {}) const;
    [[nodiscard]] bool hasAmmo(std::string_view ammoId) const;
    [[nodiscard]] int ammoStackLimit(std::string_view ammoId) const;
    [[nodiscard]] int magazineCapacity(std::string_view gunId, std::string_view extendedMagazineId) const;

private:
    friend struct Loader;
    struct Attachment { AttachmentSlot slot; int magazineLevel; std::string displayName; };
    struct Adapter { AttachmentSlot slot; std::vector<std::string> allowed; };
    [[nodiscard]] bool adapterOffered(std::string_view gunId, AttachmentSlot slot, std::string_view adapterId) const;
    std::map<std::string, Gun, std::less<>> mGuns;
    std::map<std::string, Attachment, std::less<>> mAttachments;
    std::map<std::string, Adapter, std::less<>> mAdapters;
    std::map<std::string, int, std::less<>> mAmmo;
    std::map<std::string, std::vector<std::string>, std::less<>> mTags;
};

// Reads unpacked gunpacks for the enabled tacz mod (SemVer >= 1.2.0-beta.2) using a bounded
// data-only parser. Unknown precedence and unverified resources do not grant compatibility.
[[nodiscard]] std::shared_ptr<Catalog const> runtime(std::string& outError);
// Detect changes at BedrockOps reload; if changed, block edits until a clean restart of both mods.
void checkForPackChanges();
[[nodiscard]] std::optional<std::string> normalizeId(std::string_view text);
[[nodiscard]] std::string displayNameForId(std::string_view id, bool attachment);

// Gun packs may already localize their virtual parts as factory originals.
[[nodiscard]] inline std::string factoryOemDisplayName(std::string name, auto&& formatName) {
    if (name.contains("原厂") || detail::toAsciiLower(std::string_view{name}.substr(0, 8)) == "factory ") return name;
    return formatName(name);
}

} // namespace gamemod_tacz::TaczPackCatalog

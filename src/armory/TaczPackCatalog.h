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
};

class Catalog {
public:
    [[nodiscard]] Gun const* gun(std::string_view gunId) const;
    [[nodiscard]] std::optional<AttachmentSlot> attachmentSlot(std::string_view attachmentId) const;
    [[nodiscard]] bool allows(std::string_view gunId, AttachmentSlot slot, std::string_view attachmentId,
                              std::string_view adapterId = {}) const;
    [[nodiscard]] bool hasAmmo(std::string_view ammoId) const;
    [[nodiscard]] int ammoStackLimit(std::string_view ammoId) const;
    [[nodiscard]] int magazineCapacity(std::string_view gunId, std::string_view extendedMagazineId) const;

private:
    friend struct Loader;
    struct Attachment { AttachmentSlot slot; int magazineLevel; };
    struct Adapter { AttachmentSlot slot; std::vector<std::string> allowed; };
    [[nodiscard]] bool adapterOffered(std::string_view gunId, AttachmentSlot slot, std::string_view adapterId) const;
    std::map<std::string, Gun, std::less<>> mGuns;
    std::map<std::string, Attachment, std::less<>> mAttachments;
    std::map<std::string, Adapter, std::less<>> mAdapters;
    std::map<std::string, int, std::less<>> mAmmo;
    std::map<std::string, std::vector<std::string>, std::less<>> mTags;
};

// Exact beta.1 only. Reads the registered TaCZ mod's unpacked gunpacks using a bounded
// data-only parser. No internal TaCZ symbols, unknown precedence or guessed compatibility.
[[nodiscard]] std::shared_ptr<Catalog const> runtime(std::string& outError);
// Detect changes at GameMOD reload; if changed, block edits until a clean restart of both mods.
void checkForPackChanges();
[[nodiscard]] std::optional<std::string> normalizeId(std::string_view text);

} // namespace gamemod_tacz::TaczPackCatalog

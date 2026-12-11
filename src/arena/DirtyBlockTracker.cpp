#include "arena/DirtyBlockTracker.h"

#include <utility>

namespace gamemod_tacz {

DirtyBlockRecordResult DirtyBlockTracker::record(std::string_view roomId, DirtyBlockSnapshot snapshot) {
    if (roomId.empty() || snapshot.originalBlock == nullptr || snapshot.templatePos.x < 0
        || snapshot.templatePos.y < 0 || snapshot.templatePos.z < 0) {
        return DirtyBlockRecordResult::InvalidSnapshot;
    }
    switch (snapshot.blockEntityState) {
    case BlockEntitySnapshotState::Uncaptured:
    case BlockEntitySnapshotState::Absent:
        if (!snapshot.blockEntityNbt.empty()) {
            return DirtyBlockRecordResult::InvalidSnapshot;
        }
        break;
    case BlockEntitySnapshotState::Present:
        if (snapshot.blockEntityNbt.empty()) {
            return DirtyBlockRecordResult::InvalidSnapshot;
        }
        break;
    default:
        return DirtyBlockRecordResult::InvalidSnapshot;
    }

    std::lock_guard lock(mMutex);
    auto it = mRooms.lower_bound(roomId);
    if (it == mRooms.end() || it->first != roomId) {
        it = mRooms.try_emplace(it, std::string(roomId));
    }
    auto& room = it->second;
    if (room.fullRebuildRequired) {
        return DirtyBlockRecordResult::FullRebuildRequired;
    }
    auto const& p = snapshot.worldPos;
    WorldKey const key{p.dimension, p.x, p.y, p.z};
    if (room.blocks.contains(key)) {
        return DirtyBlockRecordResult::AlreadyRecorded;
    }
    if (room.blocks.size() >= mFallbackThreshold) {
        room.fullRebuildRequired = true;
        room.blocks.clear();
        return DirtyBlockRecordResult::FullRebuildRequired;
    }
    room.blocks.emplace(key, std::move(snapshot));
    return DirtyBlockRecordResult::Recorded;
}

DirtyBlockRestorePlan DirtyBlockTracker::restorePlan(std::string_view roomId) const {
    std::lock_guard lock(mMutex);
    DirtyBlockRestorePlan plan;
    if (auto const it = mRooms.find(roomId); it != mRooms.end()) {
        plan.fullRebuildRequired = it->second.fullRebuildRequired;
        plan.blocks.reserve(it->second.blocks.size());
        for (auto const& entry : it->second.blocks) {
            plan.blocks.push_back(entry.second);
        }
    }
    return plan;
}

void DirtyBlockTracker::clearRoom(std::string_view roomId) {
    std::lock_guard lock(mMutex);
    if (auto const it = mRooms.find(roomId); it != mRooms.end()) {
        mRooms.erase(it);
    }
}

} // namespace gamemod_tacz

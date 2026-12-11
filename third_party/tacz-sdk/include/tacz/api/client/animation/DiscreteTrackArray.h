#pragma once

#include <limits>
#include <stdexcept>
#include <vector>

namespace tacz::api::client::animation {

/// 离散轨道序列：若干轨道行，每行保存分配给它的轨道编号（轨道在控制器中的“指针”）。
/// 轨道编号来自所有轨道行共用的一个递增计数器，因此不同行的编号互不重复，但同一行内的编号不一定连续。
/// 遍历（`tracks()`）先按行、行内再按分配顺序。
/// 纯头文件实现、不加锁，不访问游戏状态；通常由 `statemachine::AnimationStateContext` 持有，
/// 绑定状态机后交给 `AnimationController::setUpdatingTrackArray`，决定 `update()` 推进哪些轨道以及顺序。
/// 与 Java 不同：本类没有 64 行 / 4096 条的上限（那是 `AnimationController` 内置轨道行的限制），
/// 但传给控制器的编号 >= 4096 时控制器会忽略对应操作。
/// 对应 Java：com.tacz.guns.api.client.animation.DiscreteTrackArray
class DiscreteTrackArray {
public:
    /// 确保至少有 `size` 个轨道行（新行为空，只增不减）；`size` 不大于当前行数时无操作。
    void ensureCapacity(int size) {
        if (size > static_cast<int>(mTracks.size())) mTracks.resize(size);
    }

    /// 保证轨道行 `index` 至少有 `amount` 条轨道，不足时依次分配新轨道。
    /// 轨道行不存在时抛 `std::out_of_range`，对应 Java 的 `IndexOutOfBoundsException`。
    void ensureTrackAmount(int index, int amount) {
        checkIndex(index);
        for (int i = static_cast<int>(mTracks[index].size()); i < amount; ++i) assignNewTrack(index);
    }

    /// 新增一个空轨道行，返回它的下标。
    int addTrackLine() {
        mTracks.emplace_back();
        return static_cast<int>(mTracks.size()) - 1;
    }

    /// 为轨道行 `index` 分配一条新轨道，返回新轨道编号。
    /// 计数器已到 `INT_MAX` 时抛 `std::overflow_error`（Java 抛 `RuntimeException`）；轨道行不存在时抛 `std::out_of_range`。
    int assignNewTrack(int index) {
        if (mTop == std::numeric_limits<int>::max()) {
            throw std::overflow_error("Can't assign new track due to overflow");
        }
        checkIndex(index);
        mTracks[index].push_back(mTop++);
        return mTop - 1;
    }

    /// 轨道行数量。
    [[nodiscard]] int getTrackLineSize() const noexcept { return static_cast<int>(mTracks.size()); }

    /// 轨道行 `index` 的轨道编号列表（按分配顺序，只读引用，后续修改本对象可能使其失效）；空行返回空列表。
    /// 轨道行不存在时抛 `std::out_of_range`。
    [[nodiscard]] std::vector<int> const& getByIndex(int index) const {
        checkIndex(index);
        return mTracks[index];
    }

    /// 按遍历顺序（逐行，行内按分配顺序）返回所有轨道编号的副本。
    /// 与 Java 不同：Java 实现 `Iterable` 并在遍历中被修改时抛 `ConcurrentModificationException`；这里返回副本，没有该检查。
    [[nodiscard]] std::vector<int> tracks() const {
        std::vector<int> result;
        for (auto const& line : mTracks) result.insert(result.end(), line.begin(), line.end());
        return result;
    }

private:
    void checkIndex(int index) const {
        if (index < 0 || index >= static_cast<int>(mTracks.size())) {
            throw std::out_of_range("track line index out of range");
        }
    }

    int                           mTop = 0;
    std::vector<std::vector<int>> mTracks;
};

} // namespace tacz::api::client::animation

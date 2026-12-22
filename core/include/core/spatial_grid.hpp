#pragma once

#include "core/math.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace td {

// Uniform grid for broad-phase queries, rebuilt every tick with a counting sort.
// Items are binned by center point; query with an area expanded by the largest
// item radius. All storage is allocated in configure(): build/query never allocate.
class SpatialGrid {
public:
    void configure(Vec2 worldSize, float cellSize, std::size_t maxItems);

    // ids[i] is reported by query() for an item at positions[i].
    void build(std::span<const Vec2> positions, std::span<const std::uint32_t> ids);

    template <typename Fn>
    void query(const Aabb& area, Fn&& fn) const {
        if (cellsX_ == 0) return;
        const int x0 = cellX(area.minX());
        const int x1 = cellX(area.maxX());
        const int y0 = cellY(area.minY());
        const int y1 = cellY(area.maxY());
        for (int cy = y0; cy <= y1; ++cy) {
            for (int cx = x0; cx <= x1; ++cx) {
                const auto c = static_cast<std::size_t>(cy * cellsX_ + cx);
                for (std::uint32_t i = cellStart_[c]; i < cellStart_[c + 1]; ++i) fn(items_[i]);
            }
        }
    }

private:
    int cellX(float x) const noexcept {
        return std::clamp(static_cast<int>(x / cellSize_), 0, cellsX_ - 1);
    }
    int cellY(float y) const noexcept {
        return std::clamp(static_cast<int>(y / cellSize_), 0, cellsY_ - 1);
    }

    float cellSize_ = 32.0f;
    int cellsX_ = 0;
    int cellsY_ = 0;
    std::vector<std::uint32_t> cellStart_;  // cells + 1 prefix offsets
    std::vector<std::uint32_t> cellCursor_; // scratch for the scatter pass
    std::vector<std::uint32_t> itemCell_;   // scratch: cell of each input item
    std::vector<std::uint32_t> items_;
};

} // namespace td

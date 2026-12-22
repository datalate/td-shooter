#include "core/spatial_grid.hpp"

#include <cmath>

namespace td {

void SpatialGrid::configure(Vec2 worldSize, float cellSize, std::size_t maxItems) {
    cellSize_ = cellSize;
    cellsX_ = std::max(1, static_cast<int>(std::ceil(worldSize.x / cellSize)));
    cellsY_ = std::max(1, static_cast<int>(std::ceil(worldSize.y / cellSize)));
    const auto cells = static_cast<std::size_t>(cellsX_) * static_cast<std::size_t>(cellsY_);
    cellStart_.assign(cells + 1, 0);
    cellCursor_.assign(cells, 0);
    itemCell_.assign(maxItems, 0);
    items_.assign(maxItems, 0);
}

void SpatialGrid::build(std::span<const Vec2> positions, std::span<const std::uint32_t> ids) {
    if (cellCursor_.empty()) return; // not configured (no map yet)
    const std::size_t n = std::min({positions.size(), ids.size(), items_.size()});
    std::fill(cellStart_.begin(), cellStart_.end(), 0u);

    for (std::size_t i = 0; i < n; ++i) {
        const auto c = static_cast<std::uint32_t>(cellY(positions[i].y) * cellsX_ + cellX(positions[i].x));
        itemCell_[i] = c;
        ++cellStart_[c + 1];
    }
    for (std::size_t c = 1; c < cellStart_.size(); ++c) cellStart_[c] += cellStart_[c - 1];
    std::copy(cellStart_.begin(), cellStart_.end() - 1, cellCursor_.begin());
    for (std::size_t i = 0; i < n; ++i) items_[cellCursor_[itemCell_[i]]++] = ids[i];
}

} // namespace td

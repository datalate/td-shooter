#pragma once

// Regions in assets/sprites/atlas.png (see tools/gen_placeholder_atlas.py).

namespace td {

struct SpriteRegion {
    float u0, v0, u1, v1; // normalized texture coords
    float w, h;           // size in pixels
};

namespace sprites {

inline constexpr float kAtlasSize = 128.0f;
inline constexpr float kCell = 16.0f;

constexpr SpriteRegion cell(int cx, int cy) {
    const float x = static_cast<float>(cx) * kCell;
    const float y = static_cast<float>(cy) * kCell;
    return {x / kAtlasSize, y / kAtlasSize, (x + kCell) / kAtlasSize, (y + kCell) / kAtlasSize, kCell, kCell};
}

inline constexpr SpriteRegion kFloorA = cell(0, 0);
inline constexpr SpriteRegion kFloorB = cell(1, 0);
inline constexpr SpriteRegion kWall = cell(2, 0);
inline constexpr SpriteRegion kWallCracked = cell(3, 0);
inline constexpr SpriteRegion kPlayer = cell(0, 1);
inline constexpr SpriteRegion kEnemy = cell(1, 1);
inline constexpr SpriteRegion kBullet = cell(2, 1);
inline constexpr SpriteRegion kEnemyBullet = cell(3, 1);
inline constexpr SpriteRegion kCrosshair = cell(4, 1);
inline constexpr SpriteRegion kMuzzleFlash = cell(5, 1);
// Centre of the solid white cell, inset so stretching never samples neighbours.
inline constexpr SpriteRegion kWhite{(7 * 16 + 4) / kAtlasSize, (7 * 16 + 4) / kAtlasSize,
                                     (7 * 16 + 12) / kAtlasSize, (7 * 16 + 12) / kAtlasSize, 1.0f, 1.0f};

} // namespace sprites
} // namespace td

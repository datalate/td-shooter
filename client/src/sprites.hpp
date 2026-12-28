#pragma once

// Regions in assets/sprites/atlas.png (see tools/gen_placeholder_atlas.py).

#include <array>
#include <cstdint>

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
// Arbitrary pixel rect in the atlas.
constexpr SpriteRegion rect(int x, int y, int w, int h) {
    const auto fx = static_cast<float>(x), fy = static_cast<float>(y);
    const auto fw = static_cast<float>(w), fh = static_cast<float>(h);
    return {fx / kAtlasSize, fy / kAtlasSize, (fx + fw) / kAtlasSize, (fy + fh) / kAtlasSize, fw, fh};
}

// Tileset local id (Tiled, 8 columns of 16 px) -> atlas cell.
constexpr SpriteRegion tile(std::uint32_t localId) {
    return cell(static_cast<int>(localId % 8), static_cast<int>(localId / 8));
}

inline constexpr SpriteRegion kWallCracked = cell(3, 0);
inline constexpr SpriteRegion kPlayer = cell(0, 1);
inline constexpr SpriteRegion kEnemy = cell(1, 1);
inline constexpr SpriteRegion kBullet = cell(2, 1);
inline constexpr SpriteRegion kEnemyBullet = cell(3, 1);
inline constexpr SpriteRegion kCrosshair = cell(4, 1);
inline constexpr SpriteRegion kMuzzleFlash = cell(5, 1);
inline constexpr SpriteRegion kRusher = cell(6, 1);
// The player holding each weapon (indexed by WeaponType).
inline constexpr SpriteRegion kPlayerPistol = cell(0, 6);
inline constexpr SpriteRegion kPlayerShotgun = cell(1, 6);
inline constexpr SpriteRegion kPlayerSmg = cell(5, 6);
inline constexpr std::array<SpriteRegion, 4> kPlayerByWeapon{kPlayer, kPlayerPistol, kPlayerShotgun, kPlayerSmg};
inline constexpr SpriteRegion kHeavy = cell(2, 6);
inline constexpr SpriteRegion kShotgunner = cell(3, 6);
inline constexpr SpriteRegion kGunman = cell(4, 6);
inline constexpr SpriteRegion kThug = cell(6, 6);
// Enemy sprite by EnemyType (Grunt, Rusher, Heavy, Shotgunner, Gunman, Thug).
inline constexpr std::array<SpriteRegion, 6> kEnemyByType{kEnemy, kRusher, kHeavy, kShotgunner, kGunman, kThug};

// Map pickups, row 7 (indexed by PickupType: M4, Glock, M870, 5.56, 9 mm, 12 ga, medkit, Uzi,
// armor vest). Every gun shares the weapon crate (the world label says which).
inline constexpr std::array<SpriteRegion, 9> kPickupByType{cell(0, 7), cell(0, 7), cell(0, 7),
                                                           cell(3, 7), cell(4, 7), cell(5, 7),
                                                           cell(6, 7), cell(0, 7), cell(1, 7)};

inline constexpr SpriteRegion kHeartFull = rect(0, 48, 7, 6);
inline constexpr SpriteRegion kHeartEmpty = rect(8, 48, 7, 6);
inline constexpr SpriteRegion kAmmoFull = rect(16, 48, 2, 4);
inline constexpr SpriteRegion kAmmoEmpty = rect(19, 48, 2, 4);
inline constexpr SpriteRegion kPuff = rect(24, 48, 5, 5);
inline constexpr SpriteRegion kBulletHole = rect(32, 48, 3, 3);

// 3x5 font, ASCII 32..95 in 4x6 cells starting at y = 32.
inline constexpr int kGlyphW = 3;
inline constexpr int kGlyphH = 5;
constexpr SpriteRegion glyph(char c) {
    int i = static_cast<unsigned char>(c);
    if (i >= 'a' && i <= 'z') i -= 'a' - 'A';
    if (i < 32 || i > 95) i = '?';
    i -= 32;
    return rect((i % 32) * 4, 32 + (i / 32) * 6, kGlyphW, kGlyphH);
}
// Centre of the solid white cell, inset so stretching never samples neighbours.
inline constexpr SpriteRegion kWhite{(7 * 16 + 4) / kAtlasSize, (7 * 16 + 4) / kAtlasSize,
                                     (7 * 16 + 12) / kAtlasSize, (7 * 16 + 12) / kAtlasSize, 1.0f, 1.0f};

} // namespace sprites
} // namespace td

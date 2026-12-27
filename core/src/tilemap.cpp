#include "core/tilemap.hpp"

#include <bit>
#include <cmath>

namespace td {

namespace {
// Keep boxes a hair away from walls so float error never reports a false overlap.
constexpr float kSkin = 1e-3f;
} // namespace

Tilemap::Tilemap(int width, int height, Tile fill)
    : width_(width), height_(height),
      tiles_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), fill) {}

int Tilemap::toTile(float worldCoord) noexcept {
    return static_cast<int>(std::floor(worldCoord / kTileSize));
}

std::uint64_t Tilemap::contentHash() const noexcept {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    const auto mix = [&h](std::uint64_t byte) {
        h ^= byte;
        h *= 0x100000001b3ULL;
    };
    for (int i = 0; i < 4; ++i) mix((static_cast<std::uint32_t>(width_) >> (i * 8)) & 0xffu);
    for (int i = 0; i < 4; ++i) mix((static_cast<std::uint32_t>(height_) >> (i * 8)) & 0xffu);
    for (const Tile t : tiles_) mix(static_cast<std::uint64_t>(t));
    // Pickups (none on older maps: the hash stays the same for them).
    for (const PickupSpawn& p : pickups_) {
        mix(static_cast<std::uint64_t>(p.type));
        for (const float f : {p.pos.x, p.pos.y}) {
            const auto bits = std::bit_cast<std::uint32_t>(f);
            for (int i = 0; i < 4; ++i) mix((bits >> (i * 8)) & 0xffu);
        }
    }
    return h;
}

bool overlapsSolid(const Tilemap& map, const Aabb& box) noexcept {
    const int x0 = Tilemap::toTile(box.minX());
    const int x1 = Tilemap::toTile(box.maxX() - kSkin);
    const int y0 = Tilemap::toTile(box.minY());
    const int y1 = Tilemap::toTile(box.maxY() - kSkin);
    for (int ty = y0; ty <= y1; ++ty)
        for (int tx = x0; tx <= x1; ++tx)
            if (map.solid(tx, ty)) return true;
    return false;
}

Vec2 moveAndCollide(const Tilemap& map, Aabb box, Vec2 delta) noexcept {
    // X axis
    if (delta.x != 0.0f) {
        box.center.x += delta.x;
        const int y0 = Tilemap::toTile(box.minY());
        const int y1 = Tilemap::toTile(box.maxY() - kSkin);
        if (delta.x > 0.0f) {
            const int tx = Tilemap::toTile(box.maxX() - kSkin);
            for (int ty = y0; ty <= y1; ++ty) {
                if (map.solid(tx, ty)) {
                    box.center.x = static_cast<float>(tx) * kTileSize - box.half.x;
                    break;
                }
            }
        } else {
            const int tx = Tilemap::toTile(box.minX());
            for (int ty = y0; ty <= y1; ++ty) {
                if (map.solid(tx, ty)) {
                    box.center.x = static_cast<float>(tx + 1) * kTileSize + box.half.x;
                    break;
                }
            }
        }
    }
    // Y axis
    if (delta.y != 0.0f) {
        box.center.y += delta.y;
        const int x0 = Tilemap::toTile(box.minX());
        const int x1 = Tilemap::toTile(box.maxX() - kSkin);
        if (delta.y > 0.0f) {
            const int ty = Tilemap::toTile(box.maxY() - kSkin);
            for (int tx = x0; tx <= x1; ++tx) {
                if (map.solid(tx, ty)) {
                    box.center.y = static_cast<float>(ty) * kTileSize - box.half.y;
                    break;
                }
            }
        } else {
            const int ty = Tilemap::toTile(box.minY());
            for (int tx = x0; tx <= x1; ++tx) {
                if (map.solid(tx, ty)) {
                    box.center.y = static_cast<float>(ty + 1) * kTileSize + box.half.y;
                    break;
                }
            }
        }
    }
    return box.center;
}

Tilemap makeTestArena() {
    constexpr int W = 48;
    constexpr int H = 32;
    Tilemap map(W, H, Tile::Floor);

    for (int x = 0; x < W; ++x) {
        map.set(x, 0, Tile::Wall);
        map.set(x, H - 1, Tile::Wall);
    }
    for (int y = 0; y < H; ++y) {
        map.set(0, y, Tile::Wall);
        map.set(W - 1, y, Tile::Wall);
    }
    // Pillars
    for (int py = 6; py < H - 4; py += 8)
        for (int px = 6; px < W - 4; px += 10)
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) map.set(px + dx, py + dy, Tile::Wall);
    // A room with door gaps
    for (int x = 30; x <= 42; ++x) {
        if (x != 36) map.set(x, 20, Tile::Wall);
        map.set(x, 28, Tile::Wall);
    }
    for (int y = 20; y <= 28; ++y) {
        if (y != 24) map.set(30, y, Tile::Wall);
        map.set(42, y, Tile::Wall);
    }
    // Long cover wall
    for (int x = 10; x <= 20; ++x) map.set(x, 18, Tile::Wall);

    map.setSpawnPoint({12.0f * kTileSize, 12.0f * kTileSize});
    const auto tileCenter = [](int x, int y) {
        return Vec2{(static_cast<float>(x) + 0.5f) * kTileSize, (static_cast<float>(y) + 0.5f) * kTileSize};
    };
    map.addEnemySpawn(tileCenter(3, 3));
    map.addEnemySpawn(tileCenter(44, 3));
    map.addEnemySpawn(tileCenter(3, 28));
    map.addEnemySpawn(tileCenter(25, 28));
    map.addEnemySpawn(tileCenter(36, 25));
    map.addEnemySpawn(tileCenter(44, 14));
    return map;
}

} // namespace td

#pragma once

#include "core/math.hpp"
#include "core/pickups.hpp"

#include <cstdint>
#include <vector>

namespace td {

enum class Tile : std::uint8_t {
    Floor = 0,
    Wall = 1,
};

inline constexpr float kTileSize = 16.0f;

class Tilemap {
public:
    Tilemap() = default;
    Tilemap(int width, int height, Tile fill = Tile::Floor);

    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    Vec2 sizePixels() const noexcept {
        return {static_cast<float>(width_) * kTileSize, static_cast<float>(height_) * kTileSize};
    }

    bool inBounds(int tx, int ty) const noexcept {
        return tx >= 0 && ty >= 0 && tx < width_ && ty < height_;
    }
    Tile at(int tx, int ty) const noexcept {
        return inBounds(tx, ty) ? tiles_[index(tx, ty)] : Tile::Wall;
    }
    void set(int tx, int ty, Tile t) noexcept {
        if (inBounds(tx, ty)) tiles_[index(tx, ty)] = t;
    }
    // Out-of-bounds counts as solid so nothing can leave the map.
    bool solid(int tx, int ty) const noexcept { return at(tx, ty) == Tile::Wall; }

    // Single-player spawn (the map's first player spawn).
    Vec2 spawnPoint() const noexcept { return spawn_; }
    void setSpawnPoint(Vec2 p) noexcept { spawn_ = p; }

    // All player spawns, used in deathmatch. May be empty: use spawnPoint() then.
    const std::vector<Vec2>& playerSpawns() const noexcept { return playerSpawns_; }
    void addPlayerSpawn(Vec2 p) { playerSpawns_.push_back(p); }

    const std::vector<Vec2>& enemySpawns() const noexcept { return enemySpawns_; }
    void addEnemySpawn(Vec2 p) { enemySpawns_.push_back(p); }

    // Map pickups (at most kMaxPickups), indexed like World's pickup state.
    const std::vector<PickupSpawn>& pickups() const noexcept { return pickups_; }
    void addPickup(PickupSpawn p) { pickups_.push_back(p); }

    static int toTile(float worldCoord) noexcept;

    // FNV-1a over the size, solidity and pickups: client and server check they play the same map.
    std::uint64_t contentHash() const noexcept;

private:
    std::size_t index(int tx, int ty) const noexcept {
        return static_cast<std::size_t>(ty) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(tx);
    }

    int width_ = 0;
    int height_ = 0;
    std::vector<Tile> tiles_;
    Vec2 spawn_{};
    std::vector<Vec2> enemySpawns_;
    std::vector<Vec2> playerSpawns_;
    std::vector<PickupSpawn> pickups_;
};

// True if the box overlaps any solid tile.
bool overlapsSolid(const Tilemap& map, const Aabb& box) noexcept;

// Moves a box by `delta`, resolving collisions against solid tiles one axis at a
// time (allows sliding along walls). Returns the new center.
// Precondition: |delta| per axis < kTileSize (true for all speeds at 60 Hz).
Vec2 moveAndCollide(const Tilemap& map, Aabb box, Vec2 delta) noexcept;

// Deterministic hand-built test arena used until Tiled maps are loaded.
Tilemap makeTestArena();

} // namespace td

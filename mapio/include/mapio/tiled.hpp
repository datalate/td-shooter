#pragma once

#include "core/mission.hpp"
#include "core/tilemap.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace td::mapio {

// A visual tile layer. gids index the tileset (0 = empty); flip flags are stripped.
struct TileLayer {
    std::string name;
    std::vector<std::uint32_t> gids; // width * height, row-major
};

struct MapData {
    Tilemap tilemap;               // collision + spawn points (what the simulation needs)
    std::vector<TileLayer> layers; // drawn bottom to top (client only)
    std::uint32_t firstGid = 1;
    int tilesetColumns = 8;
    std::string tilesetImage;
    // Mission enemies placed in the map: objects of type "enemy" with the custom
    // properties "enemy" (grunt|rusher|heavy|shotgunner|gunman|thug) and "facing" (degrees,
    // 0 = east, clockwise as y points down).
    std::vector<EnemyPlacement> enemies;
};

// "grunt" -> EnemyType::Grunt etc. (EnemyTuning::key).
std::optional<EnemyType> enemyTypeFromKey(std::string_view key) noexcept;
// "medkit" -> PickupType::Medkit etc. (PickupDef::key).
std::optional<PickupType> pickupTypeFromKey(std::string_view key) noexcept;

// Parses a Tiled JSON map (.tmj) with one embedded tileset, 16x16 tiles and
// CSV/array layer data. Solid tiles come from a tile layer named "collision" if
// present, otherwise from tileset tiles with a bool property "solid" = true.
// Spawns come from objects whose type/class/name is "player_spawn" or "enemy_spawn".
// Pickups: objects of type "pickup" with the string property "item" (a PickupDef
// key: m4, glock, m870, uzi, ammo_556, ammo_9mm, ammo_12ga, medkit); at most
// kMaxPickups, never on a solid tile.
std::expected<MapData, std::string> parseTiledMap(std::string_view json);

// Reads and parses a .tmj file from disk (std::ifstream; for server/tools/tests).
std::expected<MapData, std::string> loadTiledMapFile(const std::filesystem::path& path);

// Builds visual layers for a collision-only tilemap (fallback/test maps), using
// the placeholder atlas layout.
MapData fromTilemap(Tilemap tilemap);

} // namespace td::mapio

#include "mapio/tiled.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace td;

namespace {

// 4x3 map, tile 2 (gid 3) is solid via the tileset property.
const char* kPropertyMap = R"({
  "orientation":"orthogonal","infinite":false,"width":4,"height":3,"tilewidth":16,"tileheight":16,
  "tilesets":[{"firstgid":1,"columns":8,"image":"../sprites/atlas.png",
               "tiles":[{"id":2,"properties":[{"name":"solid","type":"bool","value":true}]}]}],
  "layers":[
    {"type":"tilelayer","name":"ground","width":4,"height":3,"data":[1,1,1,1, 1,2,1,1, 1,1,1,1]},
    {"type":"tilelayer","name":"walls","width":4,"height":3,"data":[3,3,3,3, 0,0,0,2147483651, 3,3,3,3]},
    {"type":"objectgroup","name":"spawns","objects":[
      {"type":"player_spawn","point":true,"x":24,"y":24},
      {"class":"enemy_spawn","x":32,"y":16,"width":16,"height":16},
      {"name":"enemy_spawn","point":true,"x":8,"y":24}]}
  ]})";

} // namespace

TEST_CASE("Tiled map: solidity from tileset property, spawns, flip bits") {
    auto result = mapio::parseTiledMap(kPropertyMap);
    REQUIRE_MESSAGE(result.has_value(), (result ? std::string{} : result.error()));
    const mapio::MapData& m = *result;

    CHECK(m.tilemap.width() == 4);
    CHECK(m.tilemap.height() == 3);
    CHECK(m.tilemap.solid(0, 0));
    CHECK(m.tilemap.solid(3, 0));
    CHECK_FALSE(m.tilemap.solid(1, 1));
    CHECK(m.tilemap.solid(3, 1)); // horizontally flipped gid 3 is still solid
    CHECK(m.layers.size() == 2);
    CHECK(m.layers[1].gids[7] == 3u); // flip flag stripped

    CHECK(m.tilemap.spawnPoint().x == doctest::Approx(24.0f));
    REQUIRE(m.tilemap.enemySpawns().size() == 2);
    CHECK(m.tilemap.enemySpawns()[0].x == doctest::Approx(40.0f)); // rect objects use their centre
    CHECK(m.tilemap.enemySpawns()[0].y == doctest::Approx(24.0f));
    CHECK(m.tilesetColumns == 8);
}

TEST_CASE("Tiled map: explicit collision layer wins and is not drawn") {
    const char* json = R"({
      "orientation":"orthogonal","width":2,"height":2,"tilewidth":16,"tileheight":16,
      "tilesets":[{"firstgid":1,"columns":8}],
      "layers":[
        {"type":"tilelayer","name":"ground","data":[1,1,1,1]},
        {"type":"tilelayer","name":"collision","data":[0,9,0,0]}]})";
    auto result = mapio::parseTiledMap(json);
    REQUIRE(result.has_value());
    CHECK(result->layers.size() == 1);
    CHECK_FALSE(result->tilemap.solid(0, 0));
    CHECK(result->tilemap.solid(1, 0));
}

TEST_CASE("Tiled map: errors are reported, not thrown") {
    CHECK_FALSE(mapio::parseTiledMap("{not json").has_value());
    CHECK_FALSE(mapio::parseTiledMap(R"({"orientation":"orthogonal"})").has_value());
    CHECK_FALSE(mapio::parseTiledMap(R"({"orientation":"isometric","width":1,"height":1})").has_value());
    const char* wrongSize = R"({"orientation":"orthogonal","width":2,"height":2,"tilewidth":16,"tileheight":16,
      "tilesets":[{"firstgid":1,"columns":8}],"layers":[{"type":"tilelayer","name":"g","data":[1,1,1]}]})";
    CHECK_FALSE(mapio::parseTiledMap(wrongSize).has_value());
}

TEST_CASE("Shipped arena map loads and is playable") {
    auto result = mapio::loadTiledMapFile(TD_SOURCE_ASSET_DIR "/maps/arena.tmj");
    REQUIRE_MESSAGE(result.has_value(), (result ? std::string{} : result.error()));
    const Tilemap& map = result->tilemap;
    CHECK(map.enemySpawns().size() >= 4);
    const Vec2 s = map.spawnPoint();
    CHECK_FALSE(map.solid(Tilemap::toTile(s.x), Tilemap::toTile(s.y)));
    for (const Vec2 e : map.enemySpawns()) CHECK_FALSE(map.solid(Tilemap::toTile(e.x), Tilemap::toTile(e.y)));
}

TEST_CASE("fromTilemap produces drawable layers matching collision") {
    const mapio::MapData m = mapio::fromTilemap(makeTestArena());
    REQUIRE(m.layers.size() == 3); // ground, shadows, walls
    const int w = m.tilemap.width();
    for (int y = 0; y < m.tilemap.height(); ++y) {
        for (int x = 0; x < w; ++x) {
            const auto i = static_cast<std::size_t>(y * w + x);
            CHECK((m.layers[2].gids[i] != 0) == m.tilemap.solid(x, y));
            // Shadows only fall on open floor, and only next to a wall to the north/west.
            if (m.layers[1].gids[i] != 0) {
                CHECK_FALSE(m.tilemap.solid(x, y));
                CHECK((m.tilemap.solid(x, y - 1) || m.tilemap.solid(x - 1, y) || m.tilemap.solid(x - 1, y - 1)));
            }
        }
    }
}

TEST_CASE("Arena decor and shadow layers never cover walls or mark tiles solid") {
    auto result = mapio::loadTiledMapFile(TD_SOURCE_ASSET_DIR "/maps/arena.tmj");
    REQUIRE(result.has_value());
    const mapio::MapData& m = *result;
    const int w = m.tilemap.width();
    for (const mapio::TileLayer& layer : m.layers) {
        if (layer.name != "decor" && layer.name != "shadows") continue;
        for (int y = 0; y < m.tilemap.height(); ++y)
            for (int x = 0; x < w; ++x)
                if (layer.gids[static_cast<std::size_t>(y * w + x)] != 0) CHECK_FALSE(m.tilemap.solid(x, y));
    }
}

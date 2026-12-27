#include "mapio/tiled.hpp"

#include <nlohmann/json.hpp>

#include <format>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace td::mapio {

namespace {

using nlohmann::json;

constexpr std::uint32_t kGidMask = 0x0fffffffu; // strips Tiled flip/rotation flags

std::string objectKind(const json& obj) {
    for (const char* key : {"type", "class", "name"}) {
        if (auto it = obj.find(key); it != obj.end() && it->is_string() && !it->get<std::string>().empty())
            return it->get<std::string>();
    }
    return {};
}

// A custom property's value, or null.
const json* property(const json& obj, std::string_view name) {
    auto props = obj.find("properties");
    if (props == obj.end() || !props->is_array()) return nullptr;
    for (const json& prop : *props)
        if (prop.value("name", "") == name) {
            if (auto v = prop.find("value"); v != prop.end()) return &*v;
        }
    return nullptr;
}

std::expected<MapData, std::string> parse(const json& root) {
    if (root.value("orientation", "") != "orthogonal") return std::unexpected("map must be orthogonal");
    if (root.value("infinite", false)) return std::unexpected("infinite maps are not supported");
    const int width = root.at("width").get<int>();
    const int height = root.at("height").get<int>();
    if (width <= 0 || height <= 0) return std::unexpected("invalid map size");
    if (root.at("tilewidth").get<int>() != static_cast<int>(kTileSize) ||
        root.at("tileheight").get<int>() != static_cast<int>(kTileSize))
        return std::unexpected(std::format("tiles must be {0}x{0}", static_cast<int>(kTileSize)));

    MapData out;
    out.tilemap = Tilemap(width, height, Tile::Floor);

    // Tileset (embedded, first one only).
    const json& tilesets = root.at("tilesets");
    if (!tilesets.is_array() || tilesets.empty()) return std::unexpected("map has no tileset");
    const json& ts = tilesets.front();
    if (ts.contains("source")) return std::unexpected("external tilesets (.tsj) are not supported; embed it");
    out.firstGid = ts.at("firstgid").get<std::uint32_t>();
    out.tilesetColumns = ts.at("columns").get<int>();
    out.tilesetImage = ts.value("image", "");

    std::unordered_set<std::uint32_t> solidLocalIds;
    if (auto tiles = ts.find("tiles"); tiles != ts.end()) {
        for (const json& tile : *tiles) {
            auto props = tile.find("properties");
            if (props == tile.end()) continue;
            for (const json& prop : *props) {
                if (prop.value("name", "") == "solid" && prop.value("value", false))
                    solidLocalIds.insert(tile.at("id").get<std::uint32_t>());
            }
        }
    }

    const auto cellCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    bool hasCollisionLayer = false;
    std::vector<std::uint32_t> collision;
    std::vector<PickupSpawn> pickups; // validated once the walls are known

    for (const json& layer : root.at("layers")) {
        const std::string type = layer.value("type", "");
        if (type == "tilelayer") {
            if (layer.value("encoding", "csv") != "csv")
                return std::unexpected("tile layer data must use CSV encoding");
            const json& data = layer.at("data");
            if (data.size() != cellCount) return std::unexpected("tile layer size mismatch");

            std::vector<std::uint32_t> gids(cellCount);
            for (std::size_t i = 0; i < cellCount; ++i) gids[i] = data[i].get<std::uint32_t>() & kGidMask;

            const std::string name = layer.value("name", "");
            if (name == "collision") {
                hasCollisionLayer = true;
                collision = std::move(gids);
            } else if (layer.value("visible", true)) {
                out.layers.push_back({name, std::move(gids)});
            }
        } else if (type == "objectgroup") {
            for (const json& obj : layer.at("objects")) {
                Vec2 p{obj.value("x", 0.0f), obj.value("y", 0.0f)};
                if (!obj.value("point", false)) p += Vec2{obj.value("width", 0.0f), obj.value("height", 0.0f)} * 0.5f;
                const std::string kind = objectKind(obj);
                if (kind == "player_spawn") {
                    if (out.tilemap.playerSpawns().empty()) out.tilemap.setSpawnPoint(p);
                    out.tilemap.addPlayerSpawn(p);
                }
                else if (kind == "enemy_spawn") out.tilemap.addEnemySpawn(p);
                else if (kind == "enemy") {
                    const json* typeProp = property(obj, "enemy");
                    const std::string key = typeProp && typeProp->is_string() ? typeProp->get<std::string>() : "grunt";
                    const std::optional<EnemyType> enemyType = enemyTypeFromKey(key);
                    if (!enemyType) return std::unexpected(std::format("unknown enemy type '{}'", key));
                    const json* facingProp = property(obj, "facing");
                    const float degrees = facingProp && facingProp->is_number() ? facingProp->get<float>() : 0.0f;
                    out.enemies.push_back({*enemyType, p, degrees * (3.14159265f / 180.0f)});
                } else if (kind == "pickup") {
                    const json* itemProp = property(obj, "item");
                    const std::string key = itemProp && itemProp->is_string() ? itemProp->get<std::string>() : "";
                    const std::optional<PickupType> pickupType = pickupTypeFromKey(key);
                    if (!pickupType) return std::unexpected(std::format("unknown pickup item '{}'", key));
                    pickups.push_back({*pickupType, p});
                }
            }
        }
    }

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto i = static_cast<std::size_t>(y * width + x);
            bool solid = false;
            if (hasCollisionLayer) {
                solid = collision[i] != 0;
            } else {
                for (const TileLayer& l : out.layers) {
                    const std::uint32_t gid = l.gids[i];
                    if (gid >= out.firstGid && solidLocalIds.contains(gid - out.firstGid)) solid = true;
                }
            }
            if (solid) out.tilemap.set(x, y, Tile::Wall);
        }
    }
    if (pickups.size() > kMaxPickups)
        return std::unexpected(std::format("too many pickups ({}, at most {})", pickups.size(), kMaxPickups));
    for (const PickupSpawn& pk : pickups) {
        if (out.tilemap.solid(Tilemap::toTile(pk.pos.x), Tilemap::toTile(pk.pos.y)))
            return std::unexpected(std::format("pickup '{}' at ({}, {}) is inside a wall", pickupDef(pk.type).key,
                                               pk.pos.x, pk.pos.y));
        out.tilemap.addPickup(pk);
    }
    return out;
}

} // namespace

std::optional<EnemyType> enemyTypeFromKey(std::string_view key) noexcept {
    for (std::size_t i = 0; i < kEnemyTypeCount; ++i)
        if (key == kEnemyTuning[i].key) return static_cast<EnemyType>(i);
    return std::nullopt;
}

std::optional<PickupType> pickupTypeFromKey(std::string_view key) noexcept {
    for (std::size_t i = 0; i < kPickupTypeCount; ++i)
        if (key == kPickups[i].key) return static_cast<PickupType>(i);
    return std::nullopt;
}

std::expected<MapData, std::string> parseTiledMap(std::string_view text) {
    const json root = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (root.is_discarded()) return std::unexpected("invalid JSON");
    try {
        return parse(root);
    } catch (const json::exception& e) {
        return std::unexpected(std::string("malformed map: ") + e.what());
    }
}

std::expected<MapData, std::string> loadTiledMapFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::unexpected("cannot open " + path.string());
    std::ostringstream text;
    text << file.rdbuf();
    return parseTiledMap(text.str());
}

MapData fromTilemap(Tilemap tilemap) {
    // Placeholder atlas (tools/gen_placeholder_atlas.py): local ids 0/1 concrete,
    // 2/3 walls, 32..35 wall shadows (north, west, both, diagonal corner).
    MapData out;
    const auto cells = static_cast<std::size_t>(tilemap.width()) * static_cast<std::size_t>(tilemap.height());
    TileLayer ground{"ground", std::vector<std::uint32_t>(cells, 0)};
    TileLayer shadows{"shadows", std::vector<std::uint32_t>(cells, 0)};
    TileLayer walls{"walls", std::vector<std::uint32_t>(cells, 0)};
    auto wall = [&](int x, int y) { return tilemap.at(x, y) == Tile::Wall; }; // out of bounds counts as wall
    for (int y = 0; y < tilemap.height(); ++y) {
        for (int x = 0; x < tilemap.width(); ++x) {
            const auto i = static_cast<std::size_t>(y * tilemap.width() + x);
            const std::uint32_t h = (static_cast<std::uint32_t>(x) * 73856093u) ^ (static_cast<std::uint32_t>(y) * 19349663u);
            ground.gids[i] = out.firstGid + ((h % 3 == 0) ? 1u : 0u);
            if (wall(x, y)) {
                walls.gids[i] = out.firstGid + ((h % 7 == 0) ? 3u : 2u);
                continue;
            }
            const bool n = wall(x, y - 1), w = wall(x - 1, y);
            if (n || w || wall(x - 1, y - 1)) shadows.gids[i] = out.firstGid + (n && w ? 34u : n ? 32u : w ? 33u : 35u);
        }
    }
    out.layers.push_back(std::move(ground));
    out.layers.push_back(std::move(shadows));
    out.layers.push_back(std::move(walls));
    out.tilemap = std::move(tilemap);
    return out;
}

} // namespace td::mapio

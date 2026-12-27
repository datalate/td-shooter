#pragma once

// Mission list (assets/missions.json) -> core MissionDef. No file I/O here:
// callers pass the JSON text and a map loader.

#include "core/mission.hpp"
#include "mapio/tiled.hpp"

#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace td::mapio {

struct MissionStageInfo {
    std::string name;
    std::string map; // asset path, e.g. "maps/m1_s1.tmj"
    std::vector<RandomSpawn> random;
    std::vector<RandomPickup> randomPickups;
};

// A mission as listed in the file (stage maps not loaded yet).
struct MissionInfo {
    std::string id; // [a-z0-9_-]+, unique: used in the prefs file
    std::string name;
    std::string description;
    std::int32_t startMoney = 0;
    std::int32_t startHp = 100;
    std::uint8_t startOwned = weaponBit(WeaponType::Pistol);
    std::array<std::int32_t, kAmmoCount> startReserve{0, 34, 0}; // per AmmoType
    std::vector<MissionStageInfo> stages;
};

// Format:
// { "missions": [ { "id": "m1", "name": "...", "description": "...",
//     "start": { "money": 0, "hp": 100, "weapons": ["glock"], "reserve": { "9mm": 34 } },
//     "stages": [ { "name": "...", "map": "maps/m1_s1.tmj",
//                   "random": [ { "enemy": "grunt", "count": 3 } ] } ] } ] }
// Weapon keys: m4, glock, m870, uzi. Ammo (reserve) keys: 556, 9mm, 12ga (kAmmo). "start" and "random" are optional.
std::expected<std::vector<MissionInfo>, std::string> parseMissionList(std::string_view json);

struct LoadedMission {
    MissionDef def;
    std::vector<MapData> maps; // per stage (visual layers for the client)
};

using MapLoader = std::function<std::expected<MapData, std::string>(const std::string& path)>;

// Loads every stage map and assembles the MissionDef (placed enemies come from
// the map's "enemy" objects). Fails on a missing map, an enemy inside a wall, a
// stage without enemies, too many enemies or more than kMaxPickups pickups (fixed + random).
std::expected<LoadedMission, std::string> buildMission(const MissionInfo& info, const MapLoader& loadMap);

} // namespace td::mapio

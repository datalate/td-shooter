#include "mapio/mission.hpp"

#include "core/world.hpp"

#include <nlohmann/json.hpp>

#include <format>
#include <optional>
#include <unordered_set>

namespace td::mapio {

namespace {

using nlohmann::json;

constexpr std::array<const char*, kWeaponCount> kWeaponKeys{"m4", "glock", "m870", "uzi"};
static_assert(static_cast<std::size_t>(WeaponType::AssaultRifle) == 0 && static_cast<std::size_t>(WeaponType::Pistol) == 1 &&
              static_cast<std::size_t>(WeaponType::Shotgun) == 2 && static_cast<std::size_t>(WeaponType::Smg) == 3);

std::optional<std::size_t> weaponFromKey(std::string_view key) {
    for (std::size_t i = 0; i < kWeaponKeys.size(); ++i)
        if (key == kWeaponKeys[i]) return i;
    return std::nullopt;
}

std::optional<std::size_t> ammoFromKey(std::string_view key) {
    for (std::size_t i = 0; i < kAmmoCount; ++i)
        if (key == kAmmo[i].key) return i;
    return std::nullopt;
}

bool validId(std::string_view id) {
    if (id.empty() || id.size() > 32) return false;
    for (const char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

std::expected<MissionInfo, std::string> parseMission(const json& m) {
    MissionInfo info;
    info.id = m.at("id").get<std::string>();
    if (!validId(info.id)) return std::unexpected(std::format("bad mission id '{}'", info.id));
    info.name = m.at("name").get<std::string>();
    info.description = m.value("description", "");

    if (auto start = m.find("start"); start != m.end()) {
        info.startMoney = start->value("money", info.startMoney);
        info.startHp = start->value("hp", info.startHp);
        if (info.startMoney < 0 || info.startHp <= 0 || info.startHp > 1000)
            return std::unexpected(std::format("{}: bad start money/hp", info.id));
        if (auto weapons = start->find("weapons"); weapons != start->end()) {
            info.startOwned = 0;
            for (const json& w : *weapons) {
                const auto idx = weaponFromKey(w.get<std::string>());
                if (!idx) return std::unexpected(std::format("{}: unknown weapon '{}'", info.id, w.get<std::string>()));
                info.startOwned = static_cast<std::uint8_t>(info.startOwned | (1u << *idx));
            }
            if (info.startOwned == 0) return std::unexpected(std::format("{}: must start with a weapon", info.id));
        }
        if (auto reserve = start->find("reserve"); reserve != start->end()) {
            info.startReserve.fill(0);
            for (const auto& [key, value] : reserve->items()) {
                const auto idx = ammoFromKey(key);
                if (!idx) return std::unexpected(std::format("{}: unknown ammo '{}'", info.id, key));
                const auto rounds = value.get<std::int32_t>();
                if (rounds < 0 || rounds > maxReserve(static_cast<AmmoType>(*idx)))
                    return std::unexpected(std::format("{}: bad reserve for {}", info.id, key));
                info.startReserve[*idx] = rounds;
            }
        }
    }

    for (const json& s : m.at("stages")) {
        MissionStageInfo stage;
        stage.name = s.at("name").get<std::string>();
        stage.map = s.at("map").get<std::string>();
        if (auto random = s.find("random"); random != s.end()) {
            for (const json& r : *random) {
                const std::string key = r.at("enemy").get<std::string>();
                const auto type = enemyTypeFromKey(key);
                if (!type) return std::unexpected(std::format("{}: unknown enemy type '{}'", info.id, key));
                const auto count = r.at("count").get<int>();
                if (count < 0 || count > static_cast<int>(World::kMaxEnemies))
                    return std::unexpected(std::format("{}: bad enemy count", info.id));
                stage.random.push_back({*type, static_cast<std::uint16_t>(count)});
            }
        }
        if (auto pickups = s.find("random_pickups"); pickups != s.end()) {
            for (const json& r : *pickups) {
                const std::string key = r.at("item").get<std::string>();
                const auto type = pickupTypeFromKey(key);
                if (!type) return std::unexpected(std::format("{}: unknown pickup item '{}'", info.id, key));
                const auto count = r.at("count").get<int>();
                if (count < 0 || count > static_cast<int>(kMaxPickups))
                    return std::unexpected(std::format("{}: bad pickup count", info.id));
                stage.randomPickups.push_back({*type, static_cast<std::uint16_t>(count)});
            }
        }
        info.stages.push_back(std::move(stage));
    }
    if (info.stages.empty()) return std::unexpected(std::format("{}: mission has no stages", info.id));
    if (info.stages.size() > 255) return std::unexpected(std::format("{}: too many stages", info.id));
    return info;
}

} // namespace

std::expected<std::vector<MissionInfo>, std::string> parseMissionList(std::string_view text) {
    const json root = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (root.is_discarded()) return std::unexpected("invalid JSON");
    try {
        std::vector<MissionInfo> out;
        std::unordered_set<std::string> ids;
        for (const json& m : root.at("missions")) {
            auto info = parseMission(m);
            if (!info) return std::unexpected(info.error());
            if (!ids.insert(info->id).second) return std::unexpected(std::format("duplicate mission id '{}'", info->id));
            out.push_back(std::move(*info));
        }
        return out;
    } catch (const json::exception& e) {
        return std::unexpected(std::string("malformed mission list: ") + e.what());
    }
}

std::expected<LoadedMission, std::string> buildMission(const MissionInfo& info, const MapLoader& loadMap) {
    LoadedMission out;
    MissionDef& def = out.def;
    def.id = info.id;
    def.name = info.name;
    def.description = info.description;
    def.startMoney = info.startMoney;
    def.startHp = info.startHp;
    def.startOwned = info.startOwned;
    def.startReserve = info.startReserve;
    for (const MissionStageInfo& s : info.stages) {
        auto map = loadMap(s.map);
        if (!map) return std::unexpected(std::format("{}: {}", s.map, map.error()));
        StageDef stage;
        stage.name = s.name;
        stage.map = map->tilemap;
        stage.placed = map->enemies;
        stage.random = s.random;
        stage.randomPickups = s.randomPickups;
        std::size_t pickups = stage.map.pickups().size();
        for (const RandomPickup& r : stage.randomPickups) pickups += r.count;
        if (pickups > kMaxPickups) return std::unexpected(std::format("{}: too many pickups", s.map));
        for (const EnemyPlacement& e : stage.placed) {
            const Aabb box{e.pos, {tuningFor(e.type).halfExtent, tuningFor(e.type).halfExtent}};
            if (overlapsSolid(stage.map, box))
                return std::unexpected(std::format("{}: enemy at ({}, {}) is inside a wall", s.map, e.pos.x, e.pos.y));
        }
        const std::uint32_t count = stage.enemyCount();
        if (count == 0) return std::unexpected(std::format("{}: stage has no enemies", s.map));
        if (count > World::kMaxEnemies) return std::unexpected(std::format("{}: too many enemies", s.map));
        def.stages.push_back(std::move(stage));
        out.maps.push_back(std::move(*map));
    }
    return out;
}

} // namespace td::mapio

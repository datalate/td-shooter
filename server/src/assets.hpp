#pragma once

// Finding and loading game assets for the command-line tools (td_server and
// td_bots): next to the executable first, then the source tree.

#include "mapio/mission.hpp"
#include "mapio/tiled.hpp"

#include <array>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace td::server {

inline std::optional<std::filesystem::path> findAsset(const char* argv0, std::string_view relative) {
    const std::array<std::filesystem::path, 2> roots{std::filesystem::path(argv0).parent_path() / "assets", TD_SOURCE_ASSET_DIR};
    for (const auto& root : roots) {
        std::error_code ec;
        if (auto path = root / relative; std::filesystem::exists(path, ec)) return path;
    }
    return std::nullopt;
}

inline std::expected<std::vector<mapio::MissionInfo>, std::string> loadMissionList(const char* argv0) {
    const auto path = findAsset(argv0, "missions.json");
    if (!path) return std::unexpected("assets/missions.json not found");
    std::ifstream file(*path, std::ios::binary);
    std::ostringstream text; // not istreambuf_iterator: GCC 14 warns (-Wnull-dereference) inside it at -O2
    text << file.rdbuf();
    return mapio::parseMissionList(text.str());
}

// The mission with this id and all its stage maps. An unknown id lists the known ones.
inline std::expected<mapio::LoadedMission, std::string> loadMission(const char* argv0, std::string_view id) {
    const auto list = loadMissionList(argv0);
    if (!list) return std::unexpected(list.error());
    std::string known;
    for (const mapio::MissionInfo& info : *list) {
        if (info.id == id)
            return mapio::buildMission(info, [argv0](const std::string& map) -> std::expected<mapio::MapData, std::string> {
                const auto path = findAsset(argv0, map);
                if (!path) return std::unexpected(std::format("{} not found", map));
                return mapio::loadTiledMapFile(*path);
            });
        known += (known.empty() ? "" : ", ") + info.id;
    }
    return std::unexpected(std::format("unknown mission '{}' (available: {})", id, known));
}

} // namespace td::server

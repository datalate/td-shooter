#include "assets.hpp"

namespace td {

namespace {
std::string g_assetRoot;

bool isDirectory(const std::string& path) {
    SDL_PathInfo info{};
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}
} // namespace

void initAssetRoot() {
    if (const char* base = SDL_GetBasePath()) {
        std::string candidate = std::string(base) + "assets/";
        if (isDirectory(candidate)) {
            g_assetRoot = std::move(candidate);
            SDL_Log("Asset root: %s", g_assetRoot.c_str());
            return;
        }
    }
    g_assetRoot = TD_SOURCE_ASSET_DIR "/";
    SDL_Log("Asset root (source tree): %s", g_assetRoot.c_str());
}

const std::string& assetRoot() { return g_assetRoot; }

std::string assetPath(std::string_view relative) {
    std::string p = g_assetRoot;
    p.append(relative);
    return p;
}

FileData loadAssetFile(std::string_view relative) {
    const std::string path = assetPath(relative);
    FileData file;
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to load %s: %s", path.c_str(), SDL_GetError());
        return file;
    }
    file.data.reset(static_cast<std::byte*>(data));
    file.size = size;
    return file;
}

} // namespace td

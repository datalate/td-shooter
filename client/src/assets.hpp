#pragma once

#include <SDL3/SDL.h>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace td {

struct SdlFree {
    void operator()(void* p) const noexcept { SDL_free(p); }
};

struct FileData {
    std::unique_ptr<std::byte[], SdlFree> data;
    std::size_t size = 0;
    explicit operator bool() const noexcept { return data != nullptr; }
};

// Locates the asset directory once: next to the executable first (shipping
// layout), then the source tree (development builds).
void initAssetRoot();
const std::string& assetRoot();
std::string assetPath(std::string_view relative);

// Reads a whole file relative to the asset root. Logs and returns empty on failure.
FileData loadAssetFile(std::string_view relative);

} // namespace td

#pragma once

#include "gpu/handles.hpp"

#include <string_view>

namespace td::gpu {

struct Texture {
    TextureHandle handle;
    int width = 0;
    int height = 0;

    SDL_GPUTexture* get() const noexcept { return handle.get(); }
    explicit operator bool() const noexcept { return static_cast<bool>(handle); }
};

// Loads an RGBA8 PNG from the asset directory and uploads it (blocking, load-time only).
Texture loadTexture(SDL_GPUDevice* device, std::string_view relativePath);

} // namespace td::gpu

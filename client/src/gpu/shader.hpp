#pragma once

#include "gpu/handles.hpp"

#include <cstdint>
#include <string_view>

namespace td::gpu {

struct ShaderDesc {
    std::string_view name; // e.g. "sprite.vert" -> assets/shaders/sprite.vert.{spv,msl}
    SDL_GPUShaderStage stage;
    std::uint32_t samplers = 0;
    std::uint32_t uniformBuffers = 0;
    std::uint32_t storageBuffers = 0;
    std::uint32_t storageTextures = 0;
};

// Loads the precompiled shader blob matching the device's backend.
ShaderHandle loadShader(SDL_GPUDevice* device, const ShaderDesc& desc);

} // namespace td::gpu

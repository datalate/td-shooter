#include "gpu/shader.hpp"

#include "assets.hpp"

#include <string>

namespace td::gpu {

ShaderHandle loadShader(SDL_GPUDevice* device, const ShaderDesc& desc) {
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);

    SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
    const char* ext = nullptr;
    const char* entry = nullptr;
    if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
        format = SDL_GPU_SHADERFORMAT_SPIRV;
        ext = ".spv";
        entry = "main";
    } else if (formats & SDL_GPU_SHADERFORMAT_MSL) {
        format = SDL_GPU_SHADERFORMAT_MSL;
        ext = ".msl";
        entry = "main0"; // SPIRV-Cross renames main
    } else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "No supported shader format for this GPU backend");
        return {};
    }

    std::string rel = "shaders/";
    rel.append(desc.name);
    rel.append(ext);
    const FileData code = loadAssetFile(rel);
    if (!code) return {};

    SDL_GPUShaderCreateInfo info{};
    info.code = reinterpret_cast<const Uint8*>(code.data.get());
    info.code_size = code.size;
    info.entrypoint = entry;
    info.format = format;
    info.stage = desc.stage;
    info.num_samplers = desc.samplers;
    info.num_uniform_buffers = desc.uniformBuffers;
    info.num_storage_buffers = desc.storageBuffers;
    info.num_storage_textures = desc.storageTextures;

    SDL_GPUShader* shader = SDL_CreateGPUShader(device, &info);
    if (!shader) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateGPUShader(%s): %s", rel.c_str(), SDL_GetError());
        return {};
    }
    return {device, shader};
}

} // namespace td::gpu

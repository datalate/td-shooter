#include "gpu/texture.hpp"

#include "assets.hpp"

#include <stb_image.h>

#include <cstring>
#include <memory>

namespace td::gpu {

Texture loadTexture(SDL_GPUDevice* device, std::string_view relativePath) {
    const FileData file = loadAssetFile(relativePath);
    if (!file) return {};

    int w = 0, h = 0, comp = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(file.data.get()),
                              static_cast<int>(file.size), &w, &h, &comp, 4),
        &stbi_image_free);
    if (!pixels) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to decode %.*s: %s",
                     static_cast<int>(relativePath.size()), relativePath.data(), stbi_failure_reason());
        return {};
    }

    const auto uw = static_cast<Uint32>(w);
    const auto uh = static_cast<Uint32>(h);
    const Uint32 byteSize = uw * uh * 4;

    SDL_GPUTextureCreateInfo texInfo{};
    texInfo.type = SDL_GPU_TEXTURETYPE_2D;
    texInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texInfo.width = uw;
    texInfo.height = uh;
    texInfo.layer_count_or_depth = 1;
    texInfo.num_levels = 1;
    TextureHandle tex{device, SDL_CreateGPUTexture(device, &texInfo)};
    if (!tex) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_CreateGPUTexture: %s", SDL_GetError());
        return {};
    }

    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = byteSize;
    TransferBufferHandle transfer{device, SDL_CreateGPUTransferBuffer(device, &tbInfo)};
    if (!transfer) return {};

    void* mapped = SDL_MapGPUTransferBuffer(device, transfer.get(), false);
    std::memcpy(mapped, pixels.get(), byteSize);
    SDL_UnmapGPUTransferBuffer(device, transfer.get());

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = transfer.get();
    SDL_GPUTextureRegion dst{};
    dst.texture = tex.get();
    dst.w = uw;
    dst.h = uh;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);

    return Texture{std::move(tex), w, h};
}

} // namespace td::gpu

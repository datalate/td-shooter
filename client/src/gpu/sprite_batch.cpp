#include "gpu/sprite_batch.hpp"

#include <array>
#include <cstddef>
#include <cstring>

namespace td::gpu {

bool SpriteBatch::init(SDL_GPUDevice* device, std::uint32_t maxSprites) {
    device_ = device;
    capacity_ = maxSprites;
    const auto bytes = static_cast<Uint32>(sizeof(SpriteInstance) * maxSprites);

    SDL_GPUBufferCreateInfo bufInfo{};
    bufInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufInfo.size = bytes;
    buffer_ = BufferHandle{device, SDL_CreateGPUBuffer(device, &bufInfo)};

    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = bytes;
    transfer_ = TransferBufferHandle{device, SDL_CreateGPUTransferBuffer(device, &tbInfo)};

    if (!buffer_ || !transfer_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SpriteBatch buffers: %s", SDL_GetError());
        return false;
    }
    instances_.reserve(maxSprites);
    segments_.reserve(256);
    return true;
}

void SpriteBatch::begin() {
    instances_.clear();
    segments_.clear();
}

void SpriteBatch::draw(Layer layer, SDL_GPUTexture* texture, const SpriteDraw& d) {
    if (instances_.size() >= capacity_) {
        if (!overflowWarned_) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SpriteBatch full (%u sprites), dropping", capacity_);
            overflowWarned_ = true;
        }
        return;
    }

    const auto index = static_cast<std::uint32_t>(instances_.size());
    if (segments_.empty() || segments_.back().layer != layer || segments_.back().texture != texture) {
        segments_.push_back({layer, texture, index, 0});
    }
    segments_.back().count++;

    instances_.push_back(SpriteInstance{
        d.pos.x, d.pos.y, d.region.w * d.scale.x, d.region.h * d.scale.y,
        d.region.u0, d.region.v0, d.region.u1, d.region.v1,
        d.rotation, d.origin.x, d.origin.y, d.flash,
        d.color});
}

void SpriteBatch::drawRect(Layer layer, SDL_GPUTexture* atlas, Vec2 topLeft, Vec2 size, Color color) {
    draw(layer, atlas, SpriteDraw{sprites::kWhite, topLeft, 0.0f, color, {0.0f, 0.0f}, size});
}

void SpriteBatch::upload(SDL_GPUCommandBuffer* cmd) {
    if (instances_.empty()) return;
    const auto bytes = static_cast<Uint32>(instances_.size() * sizeof(SpriteInstance));

    // cycle=true: if the GPU is still reading last frame's data, SDL hands us a
    // fresh backing allocation instead of stalling.
    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer_.get(), true);
    std::memcpy(mapped, instances_.data(), bytes);
    SDL_UnmapGPUTransferBuffer(device_, transfer_.get());

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{transfer_.get(), 0};
    SDL_GPUBufferRegion dst{buffer_.get(), 0, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
}

void SpriteBatch::render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, Layer layer,
                         SDL_GPUSampler* sampler, const float (&viewProj)[16]) const {
    bool pushed = false;
    for (const Segment& s : segments_) {
        if (s.layer != layer) continue;
        if (!pushed) {
            SDL_PushGPUVertexUniformData(cmd, 0, viewProj, sizeof(viewProj));
            pushed = true;
        }
        const SDL_GPUBufferBinding vb{buffer_.get(), static_cast<Uint32>(s.first * sizeof(SpriteInstance))};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        const SDL_GPUTextureSamplerBinding tsb{s.texture, sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
        SDL_DrawGPUPrimitives(pass, 4, s.count, 0, 0);
    }
}

SDL_GPUVertexInputState SpriteBatch::vertexInputState() {
    static const SDL_GPUVertexBufferDescription buffer{
        0, sizeof(SpriteInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0};
    static const std::array<SDL_GPUVertexAttribute, 4> attrs{{
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SpriteInstance, x)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SpriteInstance, u0)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(SpriteInstance, rotation)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(SpriteInstance, color)},
    }};
    SDL_GPUVertexInputState state{};
    state.vertex_buffer_descriptions = &buffer;
    state.num_vertex_buffers = 1;
    state.vertex_attributes = attrs.data();
    state.num_vertex_attributes = static_cast<Uint32>(attrs.size());
    return state;
}

} // namespace td::gpu

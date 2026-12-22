#include "gpu/triangle_batch.hpp"

#include <cstring>

namespace td::gpu {

static_assert(sizeof(Vec2) == 2 * sizeof(float));

bool TriangleBatch::init(SDL_GPUDevice* device, std::uint32_t maxVertices) {
    device_ = device;
    capacity_ = maxVertices - maxVertices % 3;
    const auto bytes = static_cast<Uint32>(sizeof(Vec2) * capacity_);

    SDL_GPUBufferCreateInfo bufInfo{};
    bufInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufInfo.size = bytes;
    buffer_ = BufferHandle{device, SDL_CreateGPUBuffer(device, &bufInfo)};

    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = bytes;
    transfer_ = TransferBufferHandle{device, SDL_CreateGPUTransferBuffer(device, &tbInfo)};

    if (!buffer_ || !transfer_) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "TriangleBatch buffers: %s", SDL_GetError());
        return false;
    }
    vertices_.reserve(capacity_);
    return true;
}

void TriangleBatch::add(std::span<const Vec2> triangleVertices) {
    std::size_t n = triangleVertices.size() - triangleVertices.size() % 3;
    const std::size_t room = capacity_ - vertices_.size();
    if (n > room) {
        if (!overflowWarned_) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "TriangleBatch full (%u vertices), dropping", capacity_);
            overflowWarned_ = true;
        }
        n = room;
    }
    vertices_.insert(vertices_.end(), triangleVertices.begin(),
                     triangleVertices.begin() + static_cast<std::ptrdiff_t>(n));
}

void TriangleBatch::upload(SDL_GPUCommandBuffer* cmd) {
    if (vertices_.empty()) return;
    const auto bytes = static_cast<Uint32>(vertices_.size() * sizeof(Vec2));
    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer_.get(), true);
    std::memcpy(mapped, vertices_.data(), bytes);
    SDL_UnmapGPUTransferBuffer(device_, transfer_.get());

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{transfer_.get(), 0};
    SDL_GPUBufferRegion dst{buffer_.get(), 0, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
}

void TriangleBatch::render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const float (&viewProj)[16]) const {
    if (vertices_.empty()) return;
    SDL_PushGPUVertexUniformData(cmd, 0, viewProj, sizeof(viewProj));
    const SDL_GPUBufferBinding vb{buffer_.get(), 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_DrawGPUPrimitives(pass, count(), 1, 0, 0);
}

SDL_GPUVertexInputState TriangleBatch::vertexInputState() {
    static const SDL_GPUVertexBufferDescription buffer{0, sizeof(Vec2), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    static const SDL_GPUVertexAttribute attr{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0};
    SDL_GPUVertexInputState state{};
    state.vertex_buffer_descriptions = &buffer;
    state.num_vertex_buffers = 1;
    state.vertex_attributes = &attr;
    state.num_vertex_attributes = 1;
    return state;
}

} // namespace td::gpu

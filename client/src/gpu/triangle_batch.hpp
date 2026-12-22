#pragma once

#include "core/math.hpp"
#include "gpu/handles.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace td::gpu {

// Untextured world-space triangles (position only), uploaded once per frame.
// Fixed capacity: no allocations after init().
class TriangleBatch {
public:
    bool init(SDL_GPUDevice* device, std::uint32_t maxVertices);

    void begin() noexcept { vertices_.clear(); }
    // Appends whole triangles (3 vertices each); drops what doesn't fit.
    void add(std::span<const Vec2> triangleVertices);

    // Records the vertex upload; call before any render pass in `cmd`.
    void upload(SDL_GPUCommandBuffer* cmd);
    // Pipeline must already be bound.
    void render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const float (&viewProj)[16]) const;

    std::uint32_t count() const noexcept { return static_cast<std::uint32_t>(vertices_.size()); }

    static SDL_GPUVertexInputState vertexInputState();

private:
    SDL_GPUDevice* device_ = nullptr;
    std::uint32_t capacity_ = 0;
    BufferHandle buffer_;
    TransferBufferHandle transfer_;
    std::vector<Vec2> vertices_;
    bool overflowWarned_ = false;
};

} // namespace td::gpu

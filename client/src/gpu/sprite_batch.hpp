#pragma once

#include "core/math.hpp"
#include "gpu/color.hpp"
#include "gpu/handles.hpp"
#include "sprites.hpp"

#include <cstdint>
#include <vector>

namespace td::gpu {

enum class Layer : std::uint8_t {
    World,  // low-res scene target, camera transform; always visible (darkened by fog)
    Actors, // like World, but only shown where the fog-of-war mask is visible
    Focus,  // like Actors, on a pixel grid aligned to Renderer::setFocus() (the local player)
    Ui,    // drawn on the swapchain in virtual-resolution pixel coordinates
};

// GPU instance layout; must match the vertex attributes in sprite.vert.
struct SpriteInstance {
    float x, y, w, h;          // pivot position, size
    float u0, v0, u1, v1;      // uv rect
    float rotation, ox, oy, flash; // radians, pivot in [0,1], flash amount
    Color color;
};
static_assert(sizeof(SpriteInstance) == 52);

struct SpriteDraw {
    SpriteRegion region;
    Vec2 pos;
    float rotation = 0.0f;
    Color color = kWhite;
    Vec2 origin{0.5f, 0.5f}; // pivot in [0,1] of the sprite
    Vec2 scale{1.0f, 1.0f};
    float flash = 0.0f; // 0..1: blend texel colour toward `color` (hit flash)
};

// Collects sprites for a frame into one instance buffer, split into segments by
// (layer, texture). Fixed capacity: no allocations after init().
class SpriteBatch {
public:
    bool init(SDL_GPUDevice* device, std::uint32_t maxSprites);

    void begin();
    void draw(Layer layer, SDL_GPUTexture* texture, const SpriteDraw& d);
    void drawRect(Layer layer, SDL_GPUTexture* atlas, Vec2 topLeft, Vec2 size, Color color);

    // Records the instance upload; call before any render pass in `cmd`.
    void upload(SDL_GPUCommandBuffer* cmd);

    // Issues draws for all segments of `layer`. Pipeline must already be bound.
    void render(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, Layer layer,
                SDL_GPUSampler* sampler, const float (&viewProj)[16]) const;

    std::uint32_t count() const noexcept { return static_cast<std::uint32_t>(instances_.size()); }
    std::uint32_t segmentCount() const noexcept { return static_cast<std::uint32_t>(segments_.size()); }

    static SDL_GPUVertexInputState vertexInputState();

private:
    struct Segment {
        Layer layer;
        SDL_GPUTexture* texture;
        std::uint32_t first;
        std::uint32_t count;
    };

    SDL_GPUDevice* device_ = nullptr;
    std::uint32_t capacity_ = 0;
    BufferHandle buffer_;
    TransferBufferHandle transfer_;
    std::vector<SpriteInstance> instances_;
    std::vector<Segment> segments_;
    bool overflowWarned_ = false;
};

} // namespace td::gpu

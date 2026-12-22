#pragma once

#include "core/math.hpp"
#include "core/rng.hpp"
#include "gpu/sprite_batch.hpp"

#include <vector>

namespace td {

// Client-only visual effects driven by simulation events: particles and screen
// shake. Never feeds back into the simulation. Fixed capacity, no allocations
// after init(); when full, new particles are dropped.
class Vfx {
public:
    struct Particle {
        Vec2 pos;
        Vec2 vel;
        float age = 0.0f;
        float life = 0.3f;
        float size0 = 1.0f; // scale at birth / death (linearly interpolated)
        float size1 = 1.0f;
        gpu::Color color0 = gpu::kWhite;
        gpu::Color color1 = gpu::kWhite; // alpha fades toward color1.a
        float drag = 0.0f;               // velocity damping per second
        float rotation = 0.0f;
        const SpriteRegion* region = &sprites::kWhite;
    };

    void init(std::size_t capacity);
    void clear() noexcept;

    void update(float dt) noexcept;
    void draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const;

    void spawn(const Particle& p) noexcept;

    // Screen shake: trauma in [0,1], shake amplitude grows with trauma^2.
    void addTrauma(float amount) noexcept;
    Vec2 shakeOffset() const noexcept { return shake_; }

    // Effect presets.
    void muzzleFlash(Vec2 pos, Vec2 dir, gpu::Color tint);
    void wallImpact(Vec2 pos, Vec2 normal, gpu::Color sparkColor);
    void hitSpray(Vec2 pos, Vec2 dir, gpu::Color color, int count);
    void deathBurst(Vec2 pos, Vec2 dir, gpu::Color color);
    void spawnRing(Vec2 pos, gpu::Color color);

private:
    float randRange(float lo, float hi) noexcept { return rng_.range(lo, hi); }

    std::vector<Particle> particles_;
    std::size_t capacity_ = 0;
    Rng rng_{0xC0FFEEu};
    float trauma_ = 0.0f;
    float time_ = 0.0f;
    Vec2 shake_{};
};

} // namespace td

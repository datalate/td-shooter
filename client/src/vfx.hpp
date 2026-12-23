#pragma once

#include "core/math.hpp"
#include "core/rng.hpp"
#include "gpu/sprite_batch.hpp"

#include <span>
#include <vector>

namespace td {

// Client-only visual effects driven by simulation events: particles, ground
// decals (blood, spent casings, debris) and camera shake/recoil. Never feeds back
// into the simulation. Fixed capacity, no allocations after init(); when full,
// the oldest ground decal is recycled, otherwise new particles are dropped.
class Vfx {
public:
    enum class Casing : std::uint8_t { None, Rifle, Pistol, Shell };
    struct Landing {
        Vec2 pos;
        Casing kind;
    };

    struct Particle {
        Vec2 pos;
        Vec2 vel;
        float age = 0.0f;
        float life = 0.3f;
        float size0 = 1.0f; // scale at birth / end of growth
        float size1 = 1.0f;
        float growTime = 0.0f; // >0: size reaches size1 after this many seconds, else over the whole life
        Vec2 shape{1.0f, 1.0f}; // non-uniform scale multiplier (e.g. 2x1 casings)
        gpu::Color color0 = gpu::kWhite;
        gpu::Color color1 = gpu::kWhite;
        float fadeStart = 0.0f; // fraction of life before colour starts moving toward color1
        float drag = 0.0f;      // velocity damping per second
        float rotation = 0.0f;
        float spin = 0.0f;       // rad/s
        float landAge = -1.0f;   // >=0: at this age the particle hits the floor and becomes a decal
        bool ground = false;     // drawn in the ground pass (under entities)
        Casing casing = Casing::None; // reports its landing (for the tinkle/thud sound)
        bool lit = false;        // emits light: stays visible through the fog of war
        const SpriteRegion* region = &sprites::kWhite;
    };

    void init(std::size_t capacity);
    void clear() noexcept;

    void update(float dt) noexcept;
    // Ground pass: decals under entities. Air pass: everything in flight, above entities.
    void drawGround(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const;
    void drawAir(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const;

    void spawn(const Particle& p) noexcept;

    // Casings that hit the floor during the last update().
    std::span<const Landing> casingLandings() const noexcept { return landings_; }

    // Screen shake: trauma in [0,1], shake amplitude grows with trauma^2.
    void addTrauma(float amount) noexcept;
    // Recoil: shoves the camera opposite to the shot; springs back quickly.
    void addKick(Vec2 dir, float amount) noexcept;
    Vec2 cameraOffset() const noexcept { return shake_ + kick_; }

    // Effect presets.
    void muzzleFlash(Vec2 pos, Vec2 dir, bool heavy);
    void ejectCasing(Vec2 pos, Vec2 aimDir, Casing kind);
    void wallImpact(Vec2 pos, Vec2 normal);
    void bloodHit(Vec2 pos, Vec2 dir, int count);
    void bloodDeath(Vec2 pos, Vec2 dir);

private:
    float randRange(float lo, float hi) noexcept { return rng_.range(lo, hi); }
    void drawPass(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, bool ground) const;

    std::vector<Particle> particles_;
    std::vector<Landing> landings_;
    std::size_t capacity_ = 0;
    Rng rng_{0xC0FFEEu};
    float trauma_ = 0.0f;
    float time_ = 0.0f;
    Vec2 shake_{};
    Vec2 kick_{};
};

} // namespace td

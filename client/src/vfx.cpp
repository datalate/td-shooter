#include "vfx.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace td {

namespace {

constexpr float kTraumaDecay = 1.6f;  // per second
constexpr float kMaxShake = 7.0f;     // px at trauma 1

std::uint8_t lerpByte(std::uint8_t a, std::uint8_t b, float t) noexcept {
    return static_cast<std::uint8_t>(std::lround(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t));
}

gpu::Color withAlpha(gpu::Color c, std::uint8_t a) noexcept { return {c.r, c.g, c.b, a}; }

} // namespace

void Vfx::init(std::size_t capacity) {
    capacity_ = capacity;
    particles_.reserve(capacity);
}

void Vfx::clear() noexcept {
    particles_.clear();
    trauma_ = 0.0f;
    shake_ = {};
}

void Vfx::spawn(const Particle& p) noexcept {
    if (particles_.size() < capacity_) particles_.push_back(p);
}

void Vfx::addTrauma(float amount) noexcept { trauma_ = std::min(1.0f, trauma_ + amount); }

void Vfx::update(float dt) noexcept {
    time_ += dt;
    trauma_ = std::max(0.0f, trauma_ - kTraumaDecay * dt);
    const float amp = kMaxShake * trauma_ * trauma_;
    // Sum of incommensurate sines: smooth, non-repeating, no per-frame randomness.
    shake_ = {amp * 0.5f * (std::sin(time_ * 47.0f) + std::sin(time_ * 83.3f + 1.3f)),
              amp * 0.5f * (std::sin(time_ * 59.0f + 0.7f) + std::sin(time_ * 97.1f + 2.1f))};

    for (std::size_t i = 0; i < particles_.size();) {
        Particle& p = particles_[i];
        p.age += dt;
        if (p.age >= p.life) {
            p = particles_.back(); // swap-remove; draw order of particles is irrelevant
            particles_.pop_back();
            continue;
        }
        p.vel = p.vel * std::max(0.0f, 1.0f - p.drag * dt);
        p.pos += p.vel * dt;
        ++i;
    }
}

void Vfx::draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const {
    for (const Particle& p : particles_) {
        const float t = p.age / p.life;
        const float s = p.size0 + (p.size1 - p.size0) * t;
        const gpu::Color c{lerpByte(p.color0.r, p.color1.r, t), lerpByte(p.color0.g, p.color1.g, t),
                           lerpByte(p.color0.b, p.color1.b, t), lerpByte(p.color0.a, p.color1.a, t)};
        batch.draw(gpu::Layer::World, atlas, {*p.region, p.pos, p.rotation, c, {0.5f, 0.5f}, {s, s}});
    }
}

void Vfx::muzzleFlash(Vec2 pos, Vec2 dir, gpu::Color tint) {
    const float angle = std::atan2(dir.y, dir.x);
    spawn({.pos = pos + dir * 2.0f, .vel = {}, .life = 0.05f, .size0 = 0.9f, .size1 = 0.5f, .color0 = tint,
           .color1 = withAlpha(tint, 0), .rotation = angle, .region = &sprites::kMuzzleFlash});
    for (int i = 0; i < 2; ++i) {
        const float a = angle + randRange(-0.5f, 0.5f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(80.0f, 160.0f), .life = randRange(0.05f, 0.1f),
               .size0 = 1.0f, .size1 = 1.0f, .color0 = tint, .color1 = withAlpha(tint, 0), .drag = 8.0f});
    }
}

void Vfx::wallImpact(Vec2 pos, Vec2 normal, gpu::Color sparkColor) {
    const float base = std::atan2(normal.y, normal.x);
    for (int i = 0; i < 4; ++i) {
        const float a = base + randRange(-1.1f, 1.1f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(40.0f, 120.0f), .life = randRange(0.08f, 0.18f),
               .size0 = 1.0f, .size1 = 1.0f, .color0 = sparkColor, .color1 = withAlpha(sparkColor, 0),
               .drag = 10.0f});
    }
    spawn({.pos = pos + normal * 2.0f, .vel = normal * 12.0f, .life = 0.25f, .size0 = 0.6f, .size1 = 1.4f,
           .color0 = {180, 175, 190, 150}, .color1 = {120, 115, 130, 0}, .drag = 4.0f,
           .rotation = 0.0f, .region = &sprites::kPuff});
}

void Vfx::hitSpray(Vec2 pos, Vec2 dir, gpu::Color color, int count) {
    const float base = std::atan2(dir.y, dir.x);
    for (int i = 0; i < count; ++i) {
        const float a = base + randRange(-0.7f, 0.7f);
        const float size = randRange(1.0f, 2.0f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(50.0f, 140.0f), .life = randRange(0.15f, 0.3f),
               .size0 = size, .size1 = 1.0f, .color0 = color, .color1 = withAlpha(color, 0), .drag = 7.0f});
    }
}

void Vfx::deathBurst(Vec2 pos, Vec2 dir, gpu::Color color) {
    const float bias = std::atan2(dir.y, dir.x);
    for (int i = 0; i < 14; ++i) {
        const float a = (i % 2 == 0) ? bias + randRange(-0.8f, 0.8f) : randRange(0.0f, 2.0f * std::numbers::pi_v<float>);
        const float size = randRange(1.0f, 3.0f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(30.0f, 150.0f), .life = randRange(0.3f, 0.6f),
               .size0 = size, .size1 = 1.0f, .color0 = color, .color1 = withAlpha(color, 0), .drag = 5.0f});
    }
    spawn({.pos = pos, .vel = {}, .life = 0.35f, .size0 = 1.5f, .size1 = 4.0f, .color0 = {255, 255, 255, 200},
           .color1 = {255, 255, 255, 0}, .region = &sprites::kPuff});
}

void Vfx::spawnRing(Vec2 pos, gpu::Color color) {
    constexpr int kCount = 10;
    for (int i = 0; i < kCount; ++i) {
        const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / kCount;
        // Particles start on a ring and implode toward the spawn point.
        spawn({.pos = pos + fromAngle(a) * 14.0f, .vel = fromAngle(a) * -40.0f, .life = 0.35f, .size0 = 1.0f,
               .size1 = 2.0f, .color0 = withAlpha(color, 0), .color1 = color});
    }
}

} // namespace td

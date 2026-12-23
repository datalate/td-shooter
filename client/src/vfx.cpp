#include "vfx.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace td {

namespace {

constexpr float kTraumaDecay = 1.8f; // per second
constexpr float kMaxShake = 6.0f;    // px at trauma 1
constexpr float kKickReturn = 18.0f; // 1/s, exponential spring-back of the recoil offset
constexpr float kMaxKick = 4.0f;     // px
constexpr float kPi = std::numbers::pi_v<float>;

constexpr gpu::Color kBlood{112, 14, 16, 255};
constexpr gpu::Color kBloodDark{72, 8, 10, 255};
constexpr gpu::Color kBrass{196, 158, 82, 255};
constexpr gpu::Color kShellHull{168, 40, 32, 255};
constexpr gpu::Color kDust{126, 118, 104, 120};
constexpr gpu::Color kDebris{88, 84, 78, 255};
constexpr gpu::Color kSmoke{150, 146, 138, 60};

std::uint8_t lerpByte(std::uint8_t a, std::uint8_t b, float t) noexcept {
    return static_cast<std::uint8_t>(
        std::lround(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t));
}

gpu::Color withAlpha(gpu::Color c, std::uint8_t a) noexcept { return {c.r, c.g, c.b, a}; }

} // namespace

void Vfx::init(std::size_t capacity) {
    capacity_ = capacity;
    particles_.reserve(capacity);
    landings_.reserve(64);
}

void Vfx::clear() noexcept {
    particles_.clear();
    landings_.clear();
    trauma_ = 0.0f;
    shake_ = {};
    kick_ = {};
}

void Vfx::spawn(const Particle& p) noexcept {
    if (particles_.size() < capacity_) {
        particles_.push_back(p);
        return;
    }
    // Full: recycle the ground decal closest to the end of its life. Long-lived
    // decals are what fill the pool, so this keeps fresh effects visible.
    Particle* victim = nullptr;
    float best = -1.0f;
    for (Particle& q : particles_) {
        if (!q.ground) continue;
        const float t = q.age / q.life;
        if (t > best) {
            best = t;
            victim = &q;
        }
    }
    if (victim) *victim = p;
}

void Vfx::addTrauma(float amount) noexcept { trauma_ = std::min(1.0f, trauma_ + amount); }

void Vfx::addKick(Vec2 dir, float amount) noexcept {
    kick_ -= dir * amount;
    const float len = length(kick_);
    if (len > kMaxKick) kick_ = kick_ * (kMaxKick / len);
}

void Vfx::update(float dt) noexcept {
    time_ += dt;
    landings_.clear();

    trauma_ = std::max(0.0f, trauma_ - kTraumaDecay * dt);
    const float amp = kMaxShake * trauma_ * trauma_;
    // Sum of incommensurate sines: smooth, non-repeating, no per-frame randomness.
    shake_ = {amp * 0.5f * (std::sin(time_ * 47.0f) + std::sin(time_ * 83.3f + 1.3f)),
              amp * 0.5f * (std::sin(time_ * 59.0f + 0.7f) + std::sin(time_ * 97.1f + 2.1f))};
    kick_ = kick_ * std::exp(-kKickReturn * dt);

    for (std::size_t i = 0; i < particles_.size();) {
        Particle& p = particles_[i];
        const float prevAge = p.age;
        p.age += dt;
        if (p.age >= p.life) {
            p = particles_.back(); // swap-remove; draw order within a pass is irrelevant
            particles_.pop_back();
            continue;
        }
        if (p.landAge >= 0.0f && prevAge < p.landAge && p.age >= p.landAge) {
            // Hit the floor: skid a little, stop spinning, become a decal.
            p.ground = true;
            p.vel = p.vel * 0.3f;
            p.spin *= 0.3f;
            p.drag = 12.0f;
            if (p.casing != Casing::None && landings_.size() < landings_.capacity())
                landings_.push_back({p.pos, p.casing});
        }
        const float damp = std::max(0.0f, 1.0f - p.drag * dt);
        p.vel = p.vel * damp;
        p.pos += p.vel * dt;
        p.spin *= (p.ground ? damp : 1.0f);
        p.rotation += p.spin * dt;
        ++i;
    }
}

void Vfx::drawPass(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, bool ground) const {
    for (const Particle& p : particles_) {
        if (p.ground != ground) continue;
        const float t = p.age / p.life;
        const float g = p.growTime > 0.0f ? std::min(1.0f, p.age / p.growTime) : t;
        const float s = p.size0 + (p.size1 - p.size0) * g;
        const float ct = p.fadeStart >= 1.0f ? 0.0f : std::max(0.0f, (t - p.fadeStart) / (1.0f - p.fadeStart));
        const gpu::Color c{lerpByte(p.color0.r, p.color1.r, ct), lerpByte(p.color0.g, p.color1.g, ct),
                           lerpByte(p.color0.b, p.color1.b, ct), lerpByte(p.color0.a, p.color1.a, ct)};
        Vec2 pos = p.pos;
        if (!p.ground && p.landAge > 0.0f) {
            // Fake height: a little parabolic hop until the particle lands.
            const float u = p.age / p.landAge;
            pos.y -= 10.0f * u * (1.0f - u);
        }
        // Ground decals and light sources show through the fog; the rest is hidden in it.
        const gpu::Layer layer = p.ground || p.lit ? gpu::Layer::World : gpu::Layer::Actors;
        batch.draw(layer, atlas, {*p.region, pos, p.rotation, c, {0.5f, 0.5f}, p.shape * s});
    }
}

void Vfx::drawGround(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const { drawPass(batch, atlas, true); }
void Vfx::drawAir(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas) const { drawPass(batch, atlas, false); }

void Vfx::muzzleFlash(Vec2 pos, Vec2 dir, bool heavy) {
    const float angle = std::atan2(dir.y, dir.x);
    // Real muzzle flashes last ~1 frame: tiny, hot, gone.
    const gpu::Color hot{255, 236, 190, 255};
    spawn({.pos = pos + dir * 2.0f, .vel = {}, .life = 1.0f / 30.0f, .size0 = heavy ? 0.7f : 0.55f,
           .size1 = 0.4f, .color0 = hot, .color1 = withAlpha(hot, 160), .rotation = angle,
           .lit = true, .region = &sprites::kMuzzleFlash});
    // Faint propellant smoke drifting off the muzzle.
    spawn({.pos = pos + dir * 3.0f, .vel = dir * randRange(10.0f, 25.0f) + Vec2{0.0f, -6.0f},
           .life = randRange(0.35f, 0.6f), .size0 = 0.5f, .size1 = 1.6f, .color0 = kSmoke,
           .color1 = withAlpha(kSmoke, 0), .drag = 3.0f, .rotation = randRange(0.0f, 2.0f * kPi),
           .region = &sprites::kPuff});
}

void Vfx::ejectCasing(Vec2 pos, Vec2 aimDir, Casing kind) {
    const Vec2 right{-aimDir.y, aimDir.x}; // ejection port is on the right of the gun (y-down)
    const float land = randRange(0.22f, 0.32f);
    // Brass from the rifle; a smaller 9 mm case; a red plastic shotgun hull, kicked
    // out harder by the pump stroke.
    const bool shell = kind == Casing::Shell;
    const float speed = shell ? randRange(70.0f, 100.0f) : kind == Casing::Pistol ? randRange(45.0f, 70.0f)
                                                                                  : randRange(55.0f, 85.0f);
    const Vec2 shape = shell ? Vec2{3.0f, 1.5f} : kind == Casing::Pistol ? Vec2{1.5f, 1.0f} : Vec2{2.0f, 1.0f};
    const gpu::Color c0 = shell ? kShellHull : kBrass;
    const gpu::Color c1 = shell ? gpu::Color{90, 24, 20, 255} : gpu::Color{120, 98, 56, 255};
    spawn({.pos = pos, .vel = right * speed + aimDir * randRange(-25.0f, 5.0f), .life = randRange(12.0f, 18.0f),
           .shape = shape, .color0 = c0, .color1 = withAlpha(c1, 0), .fadeStart = 0.85f,
           .drag = shell ? 2.5f : 1.5f, .rotation = randRange(0.0f, kPi),
           .spin = randRange(shell ? 10.0f : 18.0f, shell ? 20.0f : 32.0f) * (rng_.next() & 1u ? 1.0f : -1.0f),
           .landAge = land, .casing = kind});
}

void Vfx::wallImpact(Vec2 pos, Vec2 normal) {
    const float base = std::atan2(normal.y, normal.x);
    // A couple of brief sparks.
    for (int i = 0; i < 2; ++i) {
        const float a = base + randRange(-0.9f, 0.9f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(90.0f, 180.0f), .life = randRange(0.03f, 0.07f),
               .color0 = {255, 214, 150, 255}, .color1 = {255, 150, 80, 0}, .drag = 12.0f});
    }
    // Pockmark left in the wall, just inside the struck face.
    spawn({.pos = pos - normal * 1.5f, .vel = {}, .life = randRange(45.0f, 60.0f), .color0 = gpu::kWhite,
           .color1 = withAlpha(gpu::kWhite, 0), .fadeStart = 0.9f,
           .rotation = static_cast<float>(rng_.next() & 3u) * 0.5f * kPi, .ground = true,
           .region = &sprites::kBulletHole});
    // Chips of brick and concrete that fall to the floor and stay a while.
    for (int i = 0; i < 3; ++i) {
        const float a = base + randRange(-1.2f, 1.2f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(30.0f, 80.0f), .life = randRange(8.0f, 12.0f),
               .color0 = kDebris, .color1 = withAlpha(kDebris, 0), .fadeStart = 0.8f, .drag = 2.0f,
               .landAge = randRange(0.12f, 0.25f)});
    }
    // Dust kicked off the wall.
    for (int i = 0; i < 2; ++i) {
        spawn({.pos = pos + normal * 2.0f, .vel = normal * randRange(10.0f, 28.0f) + fromAngle(base + kPi * 0.5f) * randRange(-8.0f, 8.0f),
               .life = randRange(0.5f, 0.9f), .size0 = 0.6f, .size1 = randRange(1.6f, 2.2f), .color0 = kDust,
               .color1 = withAlpha(kDust, 0), .drag = 3.5f, .rotation = randRange(0.0f, 2.0f * kPi),
               .region = &sprites::kPuff});
    }
}

void Vfx::bloodHit(Vec2 pos, Vec2 dir, int count) {
    const float base = std::atan2(dir.y, dir.x);
    // Exit spray: droplets fly along the bullet's path and land as spatter.
    for (int i = 0; i < count; ++i) {
        const float a = base + randRange(-0.45f, 0.45f);
        const float size = randRange(1.0f, 1.6f);
        spawn({.pos = pos, .vel = fromAngle(a) * randRange(50.0f, 130.0f), .life = randRange(20.0f, 30.0f),
               .size0 = size, .size1 = size, .color0 = kBlood, .color1 = withAlpha(kBloodDark, 0),
               .fadeStart = 0.85f, .drag = 4.0f, .landAge = randRange(0.08f, 0.2f)});
    }
    // Brief mist.
    spawn({.pos = pos + dir * 2.0f, .vel = dir * 20.0f, .life = 0.25f, .size0 = 0.5f, .size1 = 1.4f,
           .color0 = withAlpha(kBlood, 110), .color1 = withAlpha(kBlood, 0), .drag = 6.0f,
           .rotation = randRange(0.0f, 2.0f * kPi), .region = &sprites::kPuff});
    // Small splat right where the hit happened.
    spawn({.pos = pos + dir * randRange(1.0f, 4.0f), .vel = {}, .life = randRange(25.0f, 35.0f), .size0 = 0.5f,
           .size1 = randRange(0.8f, 1.1f), .growTime = 0.2f, .color0 = withAlpha(kBloodDark, 200),
           .color1 = withAlpha(kBloodDark, 0), .fadeStart = 0.85f, .rotation = randRange(0.0f, 2.0f * kPi),
           .ground = true, .region = &sprites::kPuff});
}

void Vfx::bloodDeath(Vec2 pos, Vec2 dir) {
    bloodHit(pos, dir, 8);
    // Pool spreading slowly under the body.
    spawn({.pos = pos + Vec2{0.0f, 2.0f}, .vel = {}, .life = randRange(60.0f, 80.0f), .size0 = 0.8f,
           .size1 = randRange(2.6f, 3.2f), .growTime = 2.5f, .shape = {1.3f, 1.0f},
           .color0 = withAlpha(kBloodDark, 220), .color1 = withAlpha(kBloodDark, 0), .fadeStart = 0.9f,
           .rotation = 0.0f, .ground = true, .region = &sprites::kPuff});
}

} // namespace td

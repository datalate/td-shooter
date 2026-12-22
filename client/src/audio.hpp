#pragma once

#include "core/math.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>

namespace td {

enum class Sound : std::uint8_t {
    Shoot,
    EnemyShoot,
    EnemyHurt,
    EnemyDie,
    PlayerHurt,
    PlayerDie,
    ReloadStart,
    ReloadEnd,
    DryFire,
    WallHit,
    Spawn,
    WaveStart,
    WaveClear,
    Count,
};

// Small SFX mixer on SDL3 audio streams: a fixed pool of voices (streams) bound to
// one playback device; SDL mixes them on its audio thread. No allocations after
// init(). If the device cannot be opened, every call is a silent no-op.
class Audio {
public:
    Audio() = default;
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;
    ~Audio();

    bool init();

    // Call once per rendered frame before play(); resets per-frame de-duplication.
    void beginFrame() noexcept { playedThisFrame_ = {}; }

    // gain/pitch are multipliers; small random pitch variation is applied on top.
    void play(Sound sound, float gain = 1.0f, float pitch = 1.0f);

    // Plays at a world position, attenuated by distance from the listener.
    void playAt(Sound sound, Vec2 pos, Vec2 listener, float gain = 1.0f, float pitch = 1.0f);

    void setMasterGain(float gain) noexcept;

private:
    struct Clip {
        Uint8* data = nullptr;
        Uint32 length = 0;
    };
    struct Voice {
        SDL_AudioStream* stream = nullptr;
        std::uint64_t startedAt = 0; // monotonic play counter, for voice stealing
    };
    static constexpr std::size_t kVoices = 24;
    static constexpr std::size_t kSoundCount = static_cast<std::size_t>(Sound::Count);

    SDL_AudioDeviceID device_ = 0;
    SDL_AudioSpec clipSpec_{};
    std::array<Clip, kSoundCount> clips_{};
    std::array<Voice, kVoices> voices_{};
    std::array<std::uint8_t, kSoundCount> playedThisFrame_{};
    std::uint64_t playCounter_ = 0;
    std::uint32_t rng_ = 0x9e3779b9u;
};

} // namespace td

#include "audio.hpp"

#include "assets.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace td {

namespace {

constexpr std::array<const char*, static_cast<std::size_t>(Sound::Count)> kSoundFiles{
    "shoot",  "enemy_shoot", "enemy_hurt", "enemy_die", "player_hurt", "player_die", "reload_start",
    "reload_end", "dry_fire", "wall_hit", "spawn",  "wave_start", "wave_clear",
};

// Same sound triggered several times in one frame (e.g. a shotgun-like burst of
// hits) is played at most this many times; extra copies only add loudness.
constexpr std::uint8_t kMaxPerFrame = 2;

constexpr float kHearingRadius = 420.0f; // px: beyond this, sounds play at minimum gain
constexpr float kMinDistanceGain = 0.12f;

} // namespace

Audio::~Audio() {
    for (Voice& v : voices_) {
        if (v.stream) SDL_DestroyAudioStream(v.stream); // also unbinds
    }
    if (device_) SDL_CloseAudioDevice(device_);
    for (Clip& c : clips_) SDL_free(c.data);
}

bool Audio::init() {
    device_ = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (!device_) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "No audio device (%s); running silent", SDL_GetError());
        return false;
    }

    bool haveSpec = false;
    for (std::size_t i = 0; i < clips_.size(); ++i) {
        const std::string path = assetPath(std::string("sfx/") + kSoundFiles[i] + ".wav");
        SDL_AudioSpec spec{};
        if (!SDL_LoadWAV(path.c_str(), &spec, &clips_[i].data, &clips_[i].length)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Failed to load %s: %s", path.c_str(), SDL_GetError());
            continue;
        }
        if (!haveSpec) {
            clipSpec_ = spec;
            haveSpec = true;
        } else if (spec.format != clipSpec_.format || spec.channels != clipSpec_.channels ||
                   spec.freq != clipSpec_.freq) {
            // All voices share one input format; mismatching files are skipped.
            SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "%s: format differs from other sounds; skipped", path.c_str());
            SDL_free(clips_[i].data);
            clips_[i] = {};
        }
    }
    if (!haveSpec) {
        SDL_CloseAudioDevice(device_);
        device_ = 0;
        return false;
    }

    std::array<SDL_AudioStream*, kVoices> streams{};
    for (std::size_t i = 0; i < kVoices; ++i) {
        // Output format left unset: SDL converts to the device format on binding.
        voices_[i].stream = SDL_CreateAudioStream(&clipSpec_, nullptr);
        if (!voices_[i].stream) {
            SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "SDL_CreateAudioStream: %s", SDL_GetError());
            return false;
        }
        streams[i] = voices_[i].stream;
    }
    if (!SDL_BindAudioStreams(device_, streams.data(), static_cast<int>(streams.size()))) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "SDL_BindAudioStreams: %s", SDL_GetError());
        return false;
    }
    setMasterGain(0.8f);
    return true;
}

void Audio::setMasterGain(float gain) noexcept {
    if (device_) SDL_SetAudioDeviceGain(device_, gain);
}

void Audio::play(Sound sound, float gain, float pitch) {
    const auto idx = static_cast<std::size_t>(sound);
    if (!device_ || idx >= clips_.size() || !clips_[idx].data) return;
    if (playedThisFrame_[idx] >= kMaxPerFrame) return;
    ++playedThisFrame_[idx];

    // Pick an idle voice, else steal the one that started longest ago.
    Voice* voice = nullptr;
    for (Voice& v : voices_) {
        if (SDL_GetAudioStreamQueued(v.stream) == 0) {
            voice = &v;
            break;
        }
        if (!voice || v.startedAt < voice->startedAt) voice = &v;
    }
    if (SDL_GetAudioStreamQueued(voice->stream) != 0) SDL_ClearAudioStream(voice->stream);

    // xorshift for +-4% pitch variety so repeated sounds don't feel robotic.
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    const float jitter = 0.96f + 0.08f * static_cast<float>(rng_ & 0xffffu) / 65535.0f;

    SDL_SetAudioStreamGain(voice->stream, gain);
    SDL_SetAudioStreamFrequencyRatio(voice->stream, std::clamp(pitch * jitter, 0.25f, 4.0f));
    SDL_PutAudioStreamData(voice->stream, clips_[idx].data, static_cast<int>(clips_[idx].length));
    SDL_FlushAudioStream(voice->stream);
    voice->startedAt = ++playCounter_;
}

void Audio::playAt(Sound sound, Vec2 pos, Vec2 listener, float gain, float pitch) {
    const float d = length(pos - listener);
    const float t = std::clamp(1.0f - d / kHearingRadius, 0.0f, 1.0f);
    play(sound, gain * std::max(kMinDistanceGain, t * t), pitch);
}

} // namespace td

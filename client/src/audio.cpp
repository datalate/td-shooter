#include "audio.hpp"

#include "assets.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace td {

namespace {

constexpr std::array<const char*, static_cast<std::size_t>(Sound::Count)> kSoundFiles{
    "shoot",       "enemy_shoot", "impact_wall", "impact_flesh",     "casing",   "enemy_die",  "player_hurt",
    "player_die",  "reload_start", "reload_end", "reload_end_empty", "dry_fire", "wave_start", "wave_clear",
    "pistol_shoot", "shotgun_shoot", "shotgun_pump", "shell_load", "shell_casing", "weapon_draw", "kill_confirm",
    "pickup_gun",  "pickup_ammo", "pickup_med", "smg_shoot", "melee_swing", "melee_hit", "pickup_armor",
};

// Same sound triggered several times in one frame (e.g. a shotgun-like burst of
// hits) is played at most this many times; extra copies only add loudness.
constexpr std::uint8_t kMaxPerFrame = 2;

constexpr float kHearingRadius = 640.0f; // px: beyond this, sounds play at minimum gain
constexpr float kMinDistanceGain = 0.12f;

} // namespace

Audio::~Audio() {
    for (Voice& v : voices_) {
        if (v.stream) SDL_DestroyAudioStream(v.stream); // also unbinds
    }
    if (device_) SDL_CloseAudioDevice(device_);
    for (SoundClips& s : clips_) {
        for (Clip& c : s.variants) SDL_free(c.data);
    }
}

bool Audio::init() {
    // SDL's macro is a C-style cast. Its header isn't always treated as a system
    // header (e.g. Homebrew's include dir passed with -I), so silence it here.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
    device_ = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
#pragma GCC diagnostic pop
    if (!device_) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "No audio device (%s); running silent", SDL_GetError());
        return false;
    }

    bool haveSpec = false;
    for (std::size_t i = 0; i < clips_.size(); ++i) {
        SoundClips& s = clips_[i];
        const std::string base = std::string("sfx/") + kSoundFiles[i];
        const std::string single = assetPath(base + ".wav");
        if (SDL_GetPathInfo(single.c_str(), nullptr)) {
            if (loadClip(single, s.variants[0], haveSpec)) s.count = 1;
        } else {
            for (std::size_t v = 0; v < kMaxVariants; ++v) {
                const std::string path = assetPath(base + "_" + std::to_string(v + 1) + ".wav");
                if (!SDL_GetPathInfo(path.c_str(), nullptr)) break;
                if (loadClip(path, s.variants[s.count], haveSpec)) ++s.count;
            }
        }
        if (s.count == 0) SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "No clips for sound '%s'", kSoundFiles[i]);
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

bool Audio::loadClip(const std::string& path, Clip& out, bool& haveSpec) {
    SDL_AudioSpec spec{};
    if (!SDL_LoadWAV(path.c_str(), &spec, &out.data, &out.length)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "Failed to load %s: %s", path.c_str(), SDL_GetError());
        out = {};
        return false;
    }
    if (!haveSpec) {
        clipSpec_ = spec;
        haveSpec = true;
    } else if (spec.format != clipSpec_.format || spec.channels != clipSpec_.channels ||
               spec.freq != clipSpec_.freq) {
        // All voices share one input format; mismatching files are skipped.
        SDL_LogWarn(SDL_LOG_CATEGORY_AUDIO, "%s: format differs from other sounds; skipped", path.c_str());
        SDL_free(out.data);
        out = {};
        return false;
    }
    return true;
}

std::uint32_t Audio::nextRandom() noexcept {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return rng_;
}

void Audio::setMasterGain(float gain) noexcept {
    if (device_) SDL_SetAudioDeviceGain(device_, gain);
}

void Audio::play(Sound sound, float gain, float pitch) {
    const auto idx = static_cast<std::size_t>(sound);
    if (!device_ || idx >= clips_.size() || clips_[idx].count == 0) return;
    if (playedThisFrame_[idx] >= kMaxPerFrame) return;
    ++playedThisFrame_[idx];

    // Pick an idle voice, else steal the one that started longest ago.
    Voice* voice = &voices_[0];
    for (Voice& v : voices_) {
        if (SDL_GetAudioStreamQueued(v.stream) == 0) {
            voice = &v;
            break;
        }
        if (v.startedAt < voice->startedAt) voice = &v;
    }
    if (SDL_GetAudioStreamQueued(voice->stream) != 0) SDL_ClearAudioStream(voice->stream);

    SoundClips& s = clips_[idx];
    std::uint8_t pick = 0;
    if (s.count > 1) {
        pick = static_cast<std::uint8_t>(nextRandom() % s.count);
        if (pick == s.last) pick = static_cast<std::uint8_t>((pick + 1) % s.count);
    }
    s.last = pick;
    const Clip& clip = s.variants[pick];

    // +-3% pitch variety on top of the variants so repeated sounds don't feel robotic.
    const float jitter = 0.97f + 0.06f * static_cast<float>(nextRandom() & 0xffffu) / 65535.0f;

    SDL_SetAudioStreamGain(voice->stream, gain);
    SDL_SetAudioStreamFrequencyRatio(voice->stream, std::clamp(pitch * jitter, 0.25f, 4.0f));
    SDL_PutAudioStreamData(voice->stream, clip.data, static_cast<int>(clip.length));
    SDL_FlushAudioStream(voice->stream);
    voice->startedAt = ++playCounter_;
}

void Audio::playAt(Sound sound, Vec2 pos, Vec2 listener, float gain, float pitch) {
    const float d = length(pos - listener);
    const float t = std::clamp(1.0f - d / kHearingRadius, 0.0f, 1.0f);
    play(sound, gain * std::max(kMinDistanceGain, t * t), pitch);
}

} // namespace td

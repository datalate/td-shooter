#pragma once

#include "address.hpp"
#include "core/math.hpp"
#include "gpu/sprite_batch.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace td {

// Main menu: missions (mission select), survival (endless waves),
// multiplayer with an address (host[:port]) and name field, or options (master
// volume, fps cap, vsync, fullscreen). Event-driven; draws on the UI layer in
// virtual pixels. Remembers the last address and name, the volume, vsync, the
// fps cap, fullscreen and the completed missions in a small prefs file.
class Menu {
public:
    enum class Action : std::uint8_t {
        None, StartMission, SinglePlayer, Connect, VolumeChanged, VsyncChanged, FpsCapChanged,
        FullscreenChanged, Quit
    };
    enum class Screen : std::uint8_t { Main, Missions, Multiplayer, Options };

    struct MissionEntry {
        std::string id;
        std::string name;
        std::string description;
        std::size_t stages = 0;
    };
    static constexpr std::size_t kMaxMissions = 8;

    // Loads the prefs file. The name comes from (in order) `cliName` (--name),
    // the prefs file, then `defaultName`.
    void init(std::string_view defaultName, std::string_view cliName);

    // Shows `screen`; text input is on while the multiplayer screen is open.
    void open(SDL_Window* window, Screen screen);
    // Leaving the menu (a game starts): stops text input.
    void close(SDL_Window* window);

    // `mouseVirtual` is the cursor in virtual pixels for mouse events.
    Action handleEvent(const SDL_Event& event, Vec2 mouseVirtual, Vec2 view);
    void update(float dt) noexcept { time_ += dt; }
    void draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, Vec2 mouseVirtual) const;

    void setError(std::string_view text);
    // The mission list (at most kMaxMissions are shown).
    void setMissions(std::vector<MissionEntry> missions);
    // Valid after Action::StartMission: index into the mission list.
    std::size_t missionIndex() const noexcept { return missionIndex_; }
    // Records a completed mission and saves the prefs file.
    void markCompleted(std::string_view id);
    bool completed(std::string_view id) const noexcept;
    // Valid after Action::Connect.
    const Endpoint& endpoint() const noexcept { return endpoint_; }
    std::string_view name() const noexcept { return name_.view(); }
    // Master volume, 0..kMaxVolume percent (Action::VolumeChanged when it changes).
    static constexpr int kMaxVolume = 100;
    static constexpr int kVolumeStep = 5;
    int volume() const noexcept { return volume_; }
    float volumeGain() const noexcept { return static_cast<float>(volume_) / static_cast<float>(kMaxVolume); }
    // The volume slider is being dragged (skip the sample sound until it ends).
    bool draggingVolume() const noexcept { return dragging_ && dragItem_ == 0; }
    // Vsync on/off (Action::VsyncChanged when toggled). Default on.
    bool vsync() const noexcept { return vsync_; }
    // Frame-rate cap in fps, 0 = unlimited (Action::FpsCapChanged when it changes).
    // A slider over the predefined steps; default unlimited.
    static constexpr std::array<int, 3> kFpsCaps{60, 120, 0};
    int fpsCap() const noexcept { return kFpsCaps[fpsCapIndex_]; }
    // Fullscreen on/off (Action::FullscreenChanged when toggled). Default off.
    bool fullscreen() const noexcept { return fullscreen_; }
    // Keeps the toggle in step with the window when it is changed elsewhere (F11, --fullscreen).
    void setFullscreen(bool on) noexcept { fullscreen_ = on; }

    // Writes the current address, name, volume, vsync, fps cap, fullscreen and completed missions
    // to the prefs file.
    void savePrefs() const;

private:
    template <std::size_t N>
    struct Field {
        std::array<char, N> chars{};
        std::size_t len = 0;
        std::string_view view() const noexcept { return {chars.data(), len}; }
        void set(std::string_view s) noexcept;
        bool push(char c) noexcept;
        void pop() noexcept { if (len > 0) --len; }
    };

    struct Rect {
        Vec2 pos;
        Vec2 size;
        bool contains(Vec2 p) const noexcept {
            return p.x >= pos.x && p.y >= pos.y && p.x < pos.x + size.x && p.y < pos.y + size.y;
        }
    };
    // Main: 0 missions, 1 survival, 2 multiplayer, 3 quit.
    // Missions: 0..n-1 the missions, n back.
    // Multiplayer: 0 address, 1 name, 2 connect, 3 back.
    // Options: 0 volume slider, 1 fps cap slider, 2 vsync toggle, 3 fullscreen toggle, 4 back.
    static constexpr std::size_t kMainItems = 5; // missions, survival, multiplayer, options, quit
    static constexpr std::size_t kMainOptions = 3;
    static constexpr std::size_t kMaxItems = kMaxMissions + 1;
    std::size_t missionCount() const noexcept { return std::min(missions_.size(), kMaxMissions); }
    std::size_t itemCount() const noexcept {
        switch (screen_) {
        case Screen::Main: return kMainItems;
        case Screen::Missions: return missionCount() + 1;
        case Screen::Multiplayer: return 4;
        case Screen::Options: return 5;
        }
        return 0;
    }
    bool isSlider(std::size_t item) const noexcept { return screen_ == Screen::Options && item <= 1; }
    bool isField(std::size_t item) const noexcept { return screen_ == Screen::Multiplayer && item < 2; }
    // The vsync / fullscreen toggles, which Left/Right flip like a slider.
    bool isToggle(std::size_t item) const noexcept { return screen_ == Screen::Options && (item == 2 || item == 3); }
    std::array<Rect, kMaxItems> layout(Vec2 view) const noexcept;
    int hit(Vec2 mouse, Vec2 view) const noexcept;

    Action activate(std::size_t item);
    Action tryConnect();
    void typeText(std::string_view text) noexcept;
    void showScreen(Screen screen);
    // Back to the main menu with the button that led to the current screen focused.
    void backToMain();
    // Sets the volume; Action::VolumeChanged if it changed.
    Action setVolume(int percent) noexcept;
    // Sets the fps cap step (clamped); Action::FpsCapChanged if it changed.
    Action setFpsCapIndex(int index) noexcept;
    // Slider `item` (0 volume, 1 fps cap) from a cursor x over its bar.
    Action setSliderAt(std::size_t item, float mouseX, Vec2 view) noexcept;
    // Left/Right or the wheel on slider `item`: `steps` notches (volume moves kVolumeStep each).
    Action stepSlider(std::size_t item, int steps) noexcept;

    Screen screen_ = Screen::Main;
    std::size_t focus_ = 0;
    Field<64> address_;
    Field<16> name_; // net::kMaxNameLen
    bool nameFromCli_ = false;
    bool nameEdited_ = false;
    std::string savedName_; // the prefs file's name, kept when --name overrides it
    std::string error_;
    std::vector<MissionEntry> missions_;
    std::vector<std::string> completed_; // mission ids
    std::size_t missionIndex_ = 0;
    Endpoint endpoint_;
    SDL_Window* window_ = nullptr;
    int volume_ = 80;
    bool dragging_ = false; // LMB held on a slider
    std::size_t dragItem_ = 0; // which slider
    bool vsync_ = true;
    bool fullscreen_ = false;
    std::size_t fpsCapIndex_ = kFpsCaps.size() - 1; // unlimited
    float time_ = 0.0f;
};

} // namespace td

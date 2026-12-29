#include "menu.hpp"

#include "net/protocol.hpp"
#include "text.hpp"
#include "ui_style.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace td {

namespace {

constexpr const char* kPrefsFile = "menu.txt";
constexpr float kFieldW = 200.0f;
constexpr float kFieldH = 13.0f;
constexpr float kFieldPad = 4.0f;
constexpr float kButtonH = 18.0f;
constexpr float kSliderW = 200.0f;
constexpr float kSliderH = 13.0f;
constexpr float kSliderY = 110.0f;
constexpr gpu::Color kBackdrop{10, 6, 14, 150};
constexpr gpu::Color kFieldBg{0, 0, 0, 150};
constexpr gpu::Color kHighlight{226, 190, 96, 36};

static_assert(net::kMaxNameLen == 16, "Menu::name_ capacity");

std::string prefsPath() {
    char* dir = SDL_GetPrefPath("td-shooter", "td-shooter");
    if (dir == nullptr) return {};
    std::string path = std::string(dir) + kPrefsFile;
    SDL_free(dir);
    return path;
}

// Characters the 3x5 font can draw (lowercase renders as uppercase).
bool drawable(char c) noexcept { return (c >= ' ' && c <= '_') || (c >= 'a' && c <= 'z'); }

void outline(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 pos, Vec2 size, gpu::Color c) {
    batch.drawRect(gpu::Layer::Ui, atlas, pos, {size.x, 1.0f}, c);
    batch.drawRect(gpu::Layer::Ui, atlas, {pos.x, pos.y + size.y - 1.0f}, {size.x, 1.0f}, c);
    batch.drawRect(gpu::Layer::Ui, atlas, {pos.x, pos.y + 1.0f}, {1.0f, size.y - 2.0f}, c);
    batch.drawRect(gpu::Layer::Ui, atlas, {pos.x + size.x - 1.0f, pos.y + 1.0f}, {1.0f, size.y - 2.0f}, c);
}

} // namespace

template <std::size_t N>
void Menu::Field<N>::set(std::string_view s) noexcept {
    len = 0;
    for (const char c : s) push(c);
}

template <std::size_t N>
bool Menu::Field<N>::push(char c) noexcept {
    if (len >= N || !drawable(c)) return false;
    chars[len++] = c;
    return true;
}

void Menu::init(std::string_view defaultName, std::string_view cliName) {
    std::string address;
    if (const std::string path = prefsPath(); !path.empty()) {
        std::size_t size = 0;
        if (void* data = SDL_LoadFile(path.c_str(), &size)) {
            std::string_view text(static_cast<const char*>(data), size);
            while (!text.empty()) {
                const auto nl = text.find('\n');
                std::string_view line = text.substr(0, nl);
                text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
                if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                if (line.starts_with("address=")) address = line.substr(8);
                else if (line.starts_with("name=")) savedName_ = line.substr(5);
                else if (line.starts_with("volume=")) {
                    const std::string_view v = line.substr(7);
                    int percent = 0;
                    if (std::from_chars(v.data(), v.data() + v.size(), percent).ec == std::errc{})
                        volume_ = std::clamp(percent, 0, kMaxVolume);
                }
                else if (line.starts_with("vsync=")) vsync_ = line.substr(6) != "0";
                else if (line.starts_with("fullscreen=")) fullscreen_ = line.substr(11) != "0";
                else if (line.starts_with("fps_cap=")) {
                    const std::string_view v = line.substr(8);
                    int fps = -1;
                    if (std::from_chars(v.data(), v.data() + v.size(), fps).ec == std::errc{})
                        if (const auto it = std::ranges::find(kFpsCaps, fps); it != kFpsCaps.end())
                            fpsCapIndex_ = static_cast<std::size_t>(it - kFpsCaps.begin());
                }
                else if (line.starts_with("completed=")) {
                    std::string_view ids = line.substr(10);
                    while (!ids.empty()) {
                        const auto comma = ids.find(',');
                        if (const std::string_view id = ids.substr(0, comma); !id.empty()) completed_.emplace_back(id);
                        ids = comma == std::string_view::npos ? std::string_view{} : ids.substr(comma + 1);
                    }
                }
            }
            SDL_free(data);
        }
    }
    address_.set(address);
    nameFromCli_ = !cliName.empty();
    name_.set(nameFromCli_ ? cliName : !savedName_.empty() ? std::string_view{savedName_} : defaultName);
    if (name_.len == 0) name_.set("player");
}

void Menu::savePrefs() const {
    const std::string path = prefsPath();
    if (path.empty()) return;
    const std::string_view name = nameFromCli_ && !nameEdited_ ? std::string_view{savedName_} : name_.view();
    std::string text = "address=";
    text += address_.view();
    text += "\nname=";
    text += name;
    text += "\nvolume=";
    text += std::to_string(volume_);
    text += "\nvsync=";
    text += vsync_ ? '1' : '0';
    text += "\nfullscreen=";
    text += fullscreen_ ? '1' : '0';
    text += "\nfps_cap=";
    text += std::to_string(fpsCap());
    text += "\ncompleted=";
    for (std::size_t i = 0; i < completed_.size(); ++i) {
        if (i > 0) text += ',';
        text += completed_[i];
    }
    text += '\n';
    if (!SDL_SaveFile(path.c_str(), text.data(), text.size()))
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "saving %s: %s", path.c_str(), SDL_GetError());
}

void Menu::open(SDL_Window* window, Screen screen) {
    window_ = window;
    showScreen(screen);
}

void Menu::close(SDL_Window* window) {
    if (window != nullptr && SDL_TextInputActive(window)) SDL_StopTextInput(window);
}

void Menu::showScreen(Screen screen) {
    if (screen_ == Screen::Options && screen != Screen::Options) savePrefs();
    screen_ = screen;
    focus_ = 0;
    dragging_ = false;
    error_.clear();
    if (window_ == nullptr) return;
    if (screen == Screen::Multiplayer) SDL_StartTextInput(window_);
    else if (SDL_TextInputActive(window_)) SDL_StopTextInput(window_);
}

void Menu::backToMain() {
    const Screen from = screen_;
    showScreen(Screen::Main);
    focus_ = from == Screen::Missions ? 0 : from == Screen::Multiplayer ? 2 : kMainOptions;
}

Menu::Action Menu::setVolume(int percent) noexcept {
    percent = std::clamp(percent, 0, kMaxVolume);
    if (percent == volume_) return Action::None;
    volume_ = percent;
    return Action::VolumeChanged;
}

Menu::Action Menu::setFpsCapIndex(int index) noexcept {
    const auto i = static_cast<std::size_t>(std::clamp(index, 0, static_cast<int>(kFpsCaps.size()) - 1));
    if (i == fpsCapIndex_) return Action::None;
    fpsCapIndex_ = i;
    return Action::FpsCapChanged;
}

Menu::Action Menu::setSliderAt(std::size_t item, float mouseX, Vec2 view) noexcept {
    const Rect bar = layout(view)[item];
    const float t = std::clamp((mouseX - bar.pos.x) / bar.size.x, 0.0f, 1.0f);
    if (item == 0) return setVolume(static_cast<int>(std::lround(t * static_cast<float>(kMaxVolume))));
    // The fps bar is split into equal segments, one per step.
    return setFpsCapIndex(static_cast<int>(t * static_cast<float>(kFpsCaps.size())));
}

Menu::Action Menu::stepSlider(std::size_t item, int steps) noexcept {
    if (item == 0) return setVolume(volume_ + steps * kVolumeStep);
    return setFpsCapIndex(static_cast<int>(fpsCapIndex_) + steps);
}

void Menu::setError(std::string_view text) { error_.assign(text); }

void Menu::setMissions(std::vector<MissionEntry> missions) { missions_ = std::move(missions); }

bool Menu::completed(std::string_view id) const noexcept {
    return std::ranges::find(completed_, id) != completed_.end();
}

void Menu::markCompleted(std::string_view id) {
    if (id.empty() || completed(id)) return;
    completed_.emplace_back(id);
    savePrefs();
}

std::array<Menu::Rect, Menu::kMaxItems> Menu::layout(Vec2 view) const noexcept {
    const float cx = std::floor(view.x * 0.5f);
    std::array<Rect, kMaxItems> r{};
    if (screen_ == Screen::Main) {
        for (std::size_t i = 0; i < kMainItems; ++i)
            r[i] = {{cx - 80.0f, 100.0f + static_cast<float>(i) * 22.0f}, {160.0f, kButtonH}};
    } else if (screen_ == Screen::Missions) {
        const std::size_t n = missionCount();
        for (std::size_t i = 0; i < n; ++i)
            r[i] = {{cx - 120.0f, 92.0f + static_cast<float>(i) * 20.0f}, {240.0f, kButtonH}};
        r[n] = {{cx - 60.0f, 92.0f + static_cast<float>(n) * 20.0f + 44.0f}, {120.0f, kButtonH}};
    } else if (screen_ == Screen::Options) {
        r[0] = {{cx - kSliderW * 0.5f, kSliderY}, {kSliderW, kSliderH}};
        r[1] = {{cx - kSliderW * 0.5f, kSliderY + 32.0f}, {kSliderW, kSliderH}};
        r[2] = {{cx - 80.0f, kSliderY + 58.0f}, {160.0f, kButtonH}};
        r[3] = {{cx - 80.0f, kSliderY + 78.0f}, {160.0f, kButtonH}};
        r[4] = {{cx - 60.0f, kSliderY + 106.0f}, {120.0f, kButtonH}};
    } else {
        const float x = cx - kFieldW * 0.5f;
        r[0] = {{x, 100.0f}, {kFieldW, kFieldH}};
        r[1] = {{x, 132.0f}, {kFieldW, kFieldH}};
        r[2] = {{cx - 60.0f, 160.0f}, {120.0f, kButtonH}};
        r[3] = {{cx - 60.0f, 182.0f}, {120.0f, kButtonH}};
    }
    return r;
}

int Menu::hit(Vec2 mouse, Vec2 view) const noexcept {
    const auto rects = layout(view);
    for (std::size_t i = 0; i < itemCount(); ++i)
        if (rects[i].contains(mouse)) return static_cast<int>(i);
    return -1;
}

Menu::Action Menu::tryConnect() {
    if (name_.len == 0) {
        focus_ = 1;
        setError("ENTER A NAME");
        return Action::None;
    }
    const auto e = parseEndpoint(address_.view(), net::kDefaultPort);
    if (!e) {
        focus_ = 0;
        setError(address_.len == 0 ? "ENTER A SERVER ADDRESS" : "BAD ADDRESS: USE HOST OR HOST:PORT");
        return Action::None;
    }
    endpoint_ = *e;
    error_.clear();
    savePrefs();
    return Action::Connect;
}

Menu::Action Menu::activate(std::size_t item) {
    if (screen_ == Screen::Main) {
        switch (item) {
        case 0:
            showScreen(Screen::Missions);
            if (missions_.empty()) setError("NO MISSIONS FOUND");
            return Action::None;
        case 1:
            if (nameEdited_) savePrefs();
            return Action::SinglePlayer;
        case 2:
            showScreen(Screen::Multiplayer);
            return Action::None;
        case kMainOptions:
            showScreen(Screen::Options);
            return Action::None;
        default:
            return Action::Quit;
        }
    }
    if (screen_ == Screen::Options) {
        if (item == 2) {
            vsync_ = !vsync_;
            return Action::VsyncChanged;
        }
        if (item == 3) {
            fullscreen_ = !fullscreen_;
            return Action::FullscreenChanged;
        }
        if (item == 4) backToMain();
        return Action::None; // Enter on a slider does nothing
    }
    if (screen_ == Screen::Missions) {
        if (item < missionCount()) {
            missionIndex_ = item;
            return Action::StartMission;
        }
        showScreen(Screen::Main);
        return Action::None;
    }
    switch (item) {
    case 0:
    case 1:
    case 2:
        return tryConnect(); // Enter in a field connects too
    default:
        backToMain();
        return Action::None;
    }
}

void Menu::typeText(std::string_view text) noexcept {
    if (!isField(focus_)) return;
    for (const char c : text) {
        if (c == '\n' || c == '\r' || c == '\t') continue;
        if (focus_ == 0) {
            if (c != ' ') address_.push(c);
        } else if (name_.push(c)) {
            nameEdited_ = true;
        }
    }
}

Menu::Action Menu::handleEvent(const SDL_Event& event, Vec2 mouseVirtual, Vec2 view) {
    const std::size_t n = itemCount();
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        // Hovering a button takes the keyboard focus, unless a field is being typed in.
        if (dragging_) return setSliderAt(dragItem_, mouseVirtual.x, view);
        if (const int h = hit(mouseVirtual, view); h >= 0 && !isField(focus_) && !isField(static_cast<std::size_t>(h)))
            focus_ = static_cast<std::size_t>(h);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button != SDL_BUTTON_LEFT) break;
        if (const int h = hit(mouseVirtual, view); h >= 0) {
            const auto item = static_cast<std::size_t>(h);
            if (isSlider(item)) {
                focus_ = item;
                dragging_ = true;
                dragItem_ = item;
                return setSliderAt(item, mouseVirtual.x, view);
            }
            if (isField(item)) focus_ = item;
            else return activate(item);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event.button.button == SDL_BUTTON_LEFT && dragging_) {
            dragging_ = false;
            // The volume drag's final level (plays the sample once); the fps cap applied as it moved.
            if (dragItem_ == 0) return Action::VolumeChanged;
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        // The wheel adjusts the focused slider (hovering focuses it), else the volume.
        if (screen_ == Screen::Options && event.wheel.integer_y != 0)
            return stepSlider(isSlider(focus_) ? focus_ : 0, event.wheel.integer_y);
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (event.text.text != nullptr) typeText(event.text.text);
        break;
    case SDL_EVENT_KEY_DOWN:
        switch (event.key.key) {
        case SDLK_ESCAPE:
            if (event.key.repeat) break;
            if (screen_ == Screen::Main) return Action::Quit;
            backToMain();
            break;
        case SDLK_LEFT:
        case SDLK_A:
            if (isSlider(focus_)) return stepSlider(focus_, -1);
            if (isToggle(focus_)) return activate(focus_);
            break;
        case SDLK_RIGHT:
        case SDLK_D:
            if (isSlider(focus_)) return stepSlider(focus_, 1);
            if (isToggle(focus_)) return activate(focus_);
            break;
        case SDLK_UP:
            focus_ = (focus_ + n - 1) % n;
            break;
        case SDLK_DOWN:
            focus_ = (focus_ + 1) % n;
            break;
        case SDLK_TAB:
            focus_ = (event.key.mod & SDL_KMOD_SHIFT) ? (focus_ + n - 1) % n : (focus_ + 1) % n;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (event.key.repeat) break;
            return activate(focus_);
        case SDLK_BACKSPACE:
            if (screen_ != Screen::Multiplayer) break;
            if (focus_ == 0) {
                address_.pop();
            } else if (focus_ == 1) {
                name_.pop();
                nameEdited_ = true;
            }
            break;
        case SDLK_V:
            if ((event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && isField(focus_)) {
                if (char* clip = SDL_GetClipboardText()) {
                    typeText(clip);
                    SDL_free(clip);
                }
            }
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return Action::None;
}

void Menu::draw(gpu::SpriteBatch& batch, SDL_GPUTexture* atlas, Vec2 view, Vec2 mouseVirtual) const {
    batch.drawRect(gpu::Layer::Ui, atlas, {0, 0}, view, kBackdrop);
    const float cx = std::floor(view.x * 0.5f);
    ui::drawTextCentered(batch, atlas, "TD SHOOTER", cx, 44.0f, ui::kText, 4);

    const auto rects = layout(view);
    const int hovered = hit(mouseVirtual, view);
    // Highlight the hovered button, else the keyboard focus.
    const auto highlighted = [&](std::size_t i) {
        if (isField(i)) return focus_ == i;
        if (hovered >= 0 && !isField(static_cast<std::size_t>(hovered))) return static_cast<int>(i) == hovered;
        return focus_ == i;
    };
    const auto button = [&](std::size_t i, std::string_view label) {
        const Rect& r = rects[i];
        const bool hl = highlighted(i);
        if (hl) batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kHighlight);
        ui::drawTextCentered(batch, atlas, label, cx, r.pos.y + 4.0f, hl ? ui::kAccent : ui::kText, 2);
    };

    if (screen_ == Screen::Main) {
        button(0, "MISSIONS");
        button(1, "SURVIVAL");
        button(2, "MULTIPLAYER");
        button(kMainOptions, "OPTIONS");
        button(4, "QUIT");
        ui::drawTextCentered(batch, atlas, "ENTER SELECT    ESC QUIT", cx, view.y - 14.0f, ui::kTextDim);
    } else if (screen_ == Screen::Missions) {
        ui::drawTextCentered(batch, atlas, "MISSIONS", cx, 78.0f, ui::kTextDim);
        const std::size_t n = missionCount();
        std::array<char, 32> buf{};
        for (std::size_t i = 0; i < n; ++i) {
            const MissionEntry& m = missions_[i];
            const Rect& r = rects[i];
            const bool hl = highlighted(i);
            if (hl) batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kHighlight);
            ui::drawText(batch, atlas, m.name, {r.pos.x + 6.0f, r.pos.y + 4.0f}, hl ? ui::kAccent : ui::kText, 2);
            const auto res = std::format_to_n(buf.data(), buf.size(), "{} STAGES", m.stages);
            const std::string_view stages{buf.data(), static_cast<std::size_t>(res.out - buf.data())};
            const bool done = completed(m.id);
            const std::string_view tag = done ? std::string_view{"COMPLETED"} : stages;
            ui::drawText(batch, atlas, tag, {r.pos.x + r.size.x - 6.0f - ui::textWidth(tag), r.pos.y + 7.0f},
                         done ? gpu::Color{150, 210, 120, 255} : ui::kTextDim);
        }
        button(n, "BACK");
        // Description of the highlighted (else the focused) mission.
        const std::size_t shown = hovered >= 0 && static_cast<std::size_t>(hovered) < n ? static_cast<std::size_t>(hovered)
                                                                                        : focus_;
        if (shown < n)
            ui::drawTextCentered(batch, atlas, missions_[shown].description, cx,
                                 92.0f + static_cast<float>(n) * 20.0f + 14.0f, ui::kTextDim);
        ui::drawTextCentered(batch, atlas, "ENTER START    ESC BACK", cx, view.y - 14.0f, ui::kTextDim);
    } else if (screen_ == Screen::Options) {
        ui::drawTextCentered(batch, atlas, "OPTIONS", cx, 78.0f, ui::kTextDim);
        const auto slider = [&](std::size_t i, std::string_view label, std::string_view value, float fraction,
                                std::size_t notches) {
            const Rect& r = rects[i];
            const bool hl = highlighted(i) || (dragging_ && dragItem_ == i);
            ui::drawText(batch, atlas, label, {r.pos.x, r.pos.y - 8.0f}, hl ? ui::kAccent : ui::kTextDim);
            ui::drawText(batch, atlas, value, {r.pos.x + r.size.x - ui::textWidth(value), r.pos.y - 8.0f}, ui::kText);
            batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kFieldBg);
            const float inner = r.size.x - 4.0f;
            const float fill = std::round(inner * fraction);
            if (fill > 0.0f)
                batch.drawRect(gpu::Layer::Ui, atlas, {r.pos.x + 2.0f, r.pos.y + 2.0f}, {fill, r.size.y - 4.0f},
                               hl ? ui::kAccent : ui::kText);
            // Segment dividers for a stepped slider.
            for (std::size_t k = 1; k < notches; ++k) {
                const float x = std::round(r.pos.x + 2.0f + inner * static_cast<float>(k) / static_cast<float>(notches));
                batch.drawRect(gpu::Layer::Ui, atlas, {x, r.pos.y + 2.0f}, {1.0f, r.size.y - 4.0f}, kFieldBg);
            }
            outline(batch, atlas, r.pos, r.size, hl ? ui::kAccent : ui::kTextDim);
        };
        std::array<char, 8> buf{};
        const auto res = std::format_to_n(buf.data(), buf.size(), "{}%", volume_);
        slider(0, "MASTER VOLUME", {buf.data(), static_cast<std::size_t>(res.out - buf.data())}, volumeGain(), 0);
        std::array<char, 12> fpsBuf{};
        const auto fpsRes = std::format_to_n(fpsBuf.data(), fpsBuf.size(), "{} FPS", fpsCap());
        const std::string_view fpsText =
            fpsCap() == 0 ? std::string_view{"UNLIMITED"}
                          : std::string_view{fpsBuf.data(), static_cast<std::size_t>(fpsRes.out - fpsBuf.data())};
        slider(1, "FPS CAP", fpsText,
               static_cast<float>(fpsCapIndex_ + 1) / static_cast<float>(kFpsCaps.size()), kFpsCaps.size());
        button(2, vsync_ ? "VSYNC: ON" : "VSYNC: OFF");
        button(3, fullscreen_ ? "FULLSCREEN: ON" : "FULLSCREEN: OFF");
        button(4, "BACK");
        ui::drawTextCentered(batch, atlas, "LEFT/RIGHT ADJUST    ENTER TOGGLE    ESC BACK", cx, view.y - 14.0f,
                             ui::kTextDim);
    } else {
        ui::drawTextCentered(batch, atlas, "MULTIPLAYER", cx, 78.0f, ui::kTextDim);
        const auto field = [&](std::size_t i, std::string_view label, std::string_view text,
                               std::string_view placeholder) {
            const Rect& r = rects[i];
            const bool focused = focus_ == i;
            ui::drawText(batch, atlas, label, {r.pos.x, r.pos.y - 8.0f}, ui::kTextDim);
            batch.drawRect(gpu::Layer::Ui, atlas, r.pos, r.size, kFieldBg);
            outline(batch, atlas, r.pos, r.size, focused ? ui::kAccent : ui::kTextDim);
            // Long text scrolls: show the tail, where the caret is.
            const auto fits = static_cast<std::size_t>((r.size.x - 2.0f * kFieldPad - 2.0f) / (sprites::kGlyphW + 1));
            const std::string_view shown = text.size() > fits ? text.substr(text.size() - fits) : text;
            const Vec2 textPos{r.pos.x + kFieldPad, r.pos.y + kFieldPad};
            if (shown.empty() && !focused) ui::drawText(batch, atlas, placeholder, textPos, {90, 88, 82, 255}, 1, false);
            else ui::drawText(batch, atlas, shown, textPos, ui::kText, 1, false);
            if (focused && std::fmod(time_, 1.0f) < 0.6f) {
                const float caretX = textPos.x + ui::textWidth(shown) + (shown.empty() ? 0.0f : 1.0f);
                batch.drawRect(gpu::Layer::Ui, atlas, {caretX, textPos.y - 1.0f}, {1.0f, 7.0f}, ui::kAccent);
            }
        };
        field(0, "SERVER ADDRESS", address_.view(), "HOST OR HOST:PORT");
        field(1, "NAME", name_.view(), "");
        button(2, "CONNECT");
        button(3, "BACK");
        ui::drawTextCentered(batch, atlas, "ENTER CONNECT    ESC BACK    CTRL/CMD+V PASTE", cx, view.y - 14.0f,
                             ui::kTextDim);
    }

    if (!error_.empty()) ui::drawTextCentered(batch, atlas, error_, cx, 212.0f, ui::kDanger);
}

} // namespace td

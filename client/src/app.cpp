#include "app.hpp"

#include "assets.hpp"
#include "core/weapons.hpp"
#include "sprites.hpp"
#include "ui_style.hpp"
#include "text.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>

namespace td {

namespace {

// Clamp huge frame gaps (breakpoints, window drags) to avoid a spiral of death.
constexpr double kMaxFrameSeconds = 0.25;
// How fast the frame-cost estimate behind the pacing lead decays (it rises
// instantly). Low: a one-off slow frame must not throw the schedule around.
constexpr double kFrameCostGain = 0.1;
// Smoothing for the pacing numbers on the debug overlay.
constexpr double kPaceStatGain = 0.05;
// The most of a blocking swapchain acquire the pacing lead budgets for. Waiting on
// our own GPU work is worth starting earlier for; waiting on a full drawable queue
// is not, because that one ends at the vblank however early we ask for it, so
// budgeting for it would only pull the wake into a longer block.
constexpr std::uint64_t kAcquireBudgetNs = 4'000'000;
constexpr int kVirtualW = 480;
constexpr int kVirtualH = 270;
constexpr float kCameraLookAhead = 0.3f;  // fraction of the cursor offset
constexpr float kCameraMaxLead = 40.0f;   // px
constexpr float kCameraSharpness = 10.0f; // higher = snappier
constexpr float kSpectateLead = 24.0f;    // px ahead of a spectated teammate's aim
constexpr float kDeathBeatSeconds = 1.5f; // co-op: on our own body before spectating
constexpr const char* kMapFile = "maps/arena.tmj";
constexpr const char* kMissionsFile = "missions.json";
// Main menu background: camera drift across the map (rad/s of the Lissajous path).
constexpr float kMenuPanRateX = 0.045f;
constexpr float kMenuPanRateY = 0.032f;

// Tracers: thin streaks behind each bullet; the head is the bullet itself.
constexpr gpu::Color kPlayerTracer{255, 246, 214, 255};
constexpr gpu::Color kEnemyTracer{255, 170, 90, 255};
constexpr float kPlayerTracerLen = 22.0f; // px
constexpr float kEnemyTracerLen = 18.0f;
constexpr float kTracerHeadLen = 6.0f; // bright front part; the rest is a faint tail
constexpr std::uint8_t kShadowAlpha = 70;
static_assert(sprites::kPickupByType.size() == kPickupTypeCount);
constexpr float kPickupGlintRate = 1.3f; // rad/s of the glint wave (a short flash each ~5 s)
constexpr float kPickupGlint = 0.55f;    // peak flash toward white
constexpr float kMeleeAnimSeconds = 0.16f; // melee strike: sprite shoved forward and back
constexpr float kMeleeShove = 3.0f;        // px at the peak of the strike
constexpr gpu::Color kPickupWeaponTag{226, 190, 96, 220}; // world labels under pickups
constexpr gpu::Color kPickupAmmoTag{190, 188, 176, 200};
constexpr float kEnemyFadeIn = 0.4f; // s
constexpr float kMuzzleToPort = 7.0f; // px back from the muzzle to the ejection port

// Player vision (fog of war).
constexpr float kVisionFovHalf = 0.96f;   // radians: ~110 degree cone
constexpr float kVisionRange = 400.0f;    // px, beyond any screen corner
constexpr float kVisionNearRadius = 26.0f; // px: you always sense what's right around you
// Name tags and "?"/"!" show only while their owner is in line of sight (the fog
// mask alone leaks them past walls, since they float above the body).
constexpr float kTagSightInset = 1.0f; // px inside the hitbox edge, so wall-huggers aren't sampled in the wall
constexpr float kTagFadeRate = 8.0f;   // 1/s: ~0.12 s fade in/out

static_assert(ui::kSlotTints.size() == World::kMaxPlayers);
static_assert(sprites::kPlayerByWeapon.size() == kWeaponCount);
static_assert(sprites::kEnemyByType.size() == kEnemyTypeCount);

Sound shootSound(WeaponType w) noexcept {
    switch (w) {
    case WeaponType::Pistol: return Sound::PistolShoot;
    case WeaponType::Shotgun: return Sound::ShotgunShoot;
    case WeaponType::Smg: return Sound::SmgShoot;
    default: return Sound::Shoot;
    }
}

Vfx::Casing casingOf(WeaponType w) noexcept {
    switch (w) {
    case WeaponType::Pistol:
    case WeaponType::Smg: return Vfx::Casing::Pistol;
    case WeaponType::Shotgun: return Vfx::Casing::Shell;
    default: return Vfx::Casing::Rifle;
    }
}

// Reload foley is shared; the 9 mm guns' lighter parts play it higher.
float reloadPitch(WeaponType w) noexcept {
    return w == WeaponType::Pistol ? 1.2f : w == WeaponType::Smg ? 1.1f : 1.0f;
}

Vec2 roundVec(Vec2 v) noexcept { return {std::round(v.x), std::round(v.y)}; }

float angleOf(Vec2 v) noexcept { return std::atan2(v.y, v.x); }

} // namespace

ConnectJob::ConnectJob(Endpoint endpoint) : endpoint_(std::move(endpoint)) {
    thread_ = std::thread([this] {
        transport_ = net::connectEnet(endpoint_.host, endpoint_.port, &error_);
        done_.store(true, std::memory_order_release);
    });
}

App::~App() { endSession(); }

bool App::init(int argc, char* argv[]) {
    if (!parseArgs(argc, argv)) return false;
    SDL_SetAppMetadata("TD Shooter", "0.1.0", "td-shooter");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "SDL_Init: %s", SDL_GetError());
        return false;
    }
    initAssetRoot();

    if (!gpu_.init("TD Shooter", kVirtualW * 3, kVirtualH * 3)) return false;
    // macOS 14+: frames are paced to the display's vblanks (see paceFrame()).
    const bool linked = vblankPace_ && displayLink_.start(gpu_.window());
    if (debugLog_)
        SDL_Log("debug: display link %s",
                linked ? "on" : (vblankPace_ ? "unavailable (timer pacing)" : "off (--no-vblank-pace)"));
    if (!renderer_.init(gpu_, kVirtualW, kVirtualH)) return false;

    audio_.init(); // optional: the game runs silent without an audio device
    vfx_.init(4096);
    sorted_.reserve(World::kMaxPlayers + World::kMaxEnemies);
    enemyAge_.fill(kEnemyFadeIn);

    loadMap();
    cameraBase_ = map_.tilemap.spawnPoint();
    renderer_.camera().position = cameraBase_;

    std::string defaultName;
    if (const char* user = SDL_getenv("USER")) defaultName = user;
    else if (const char* username = SDL_getenv("USERNAME")) defaultName = username;
    menu_.init(defaultName, cliName_);
    audio_.setMasterGain(menu_.volumeGain());
    if (!menu_.vsync()) gpu_.setVsync(false); // GpuDevice starts with vsync on
    fpsCap_ = menu_.fpsCap();
    // Fullscreen from the saved options or --fullscreen: what Game Mode needs on
    // macOS. Measured as no help for frame pacing there - see
    // docs/mac-frame-pacing.md, which has the windowed/fullscreen A/B.
    if (startFullscreen_ || menu_.fullscreen()) setFullscreen(true);
    loadMissions();
    if (cliConnect_) startOnline(*cliConnect_);
    else returnToMenu(Menu::Screen::Main);

    perfFreq_ = static_cast<double>(SDL_GetPerformanceFrequency());
    lastCounter_ = SDL_GetPerformanceCounter();
    return true;
}

bool App::parseArgs(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--connect" && hasValue) {
            cliConnect_ = parseEndpoint(argv[++i], net::kDefaultPort);
            if (!cliConnect_) {
                SDL_Log("bad address in --connect %s (expected host or host:port)", argv[i]);
                return false;
            }
        } else if (arg == "--name" && hasValue) {
            cliName_ = argv[++i];
        } else if (arg == "--debug") {
            debugLog_ = true;
        } else if (arg == "--title-stats") {
            titleStats_ = true; // off by default on macOS (see titleStats_)
        } else if (arg == "--no-vblank-pace") {
            vblankPace_ = false; // fall back to the plain timer, to A/B the pacing
        } else if (arg == "--fullscreen") {
            startFullscreen_ = true;
        } else if (arg.starts_with("-psn")) {
            // macOS Finder launch argument.
        } else {
            SDL_Log("usage: td_client [--connect host[:port]] [--name NAME] [--debug] "
                    "[--fullscreen] [--title-stats] [--no-vblank-pace]");
            return false;
        }
    }
    return true;
}

void App::loadMap() {
    if (const FileData file = loadAssetFile(kMapFile)) {
        const std::string_view text(reinterpret_cast<const char*>(file.data.get()), file.size);
        if (auto parsed = mapio::parseTiledMap(text)) {
            map_ = std::move(*parsed);
            return;
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s: %s", kMapFile, parsed.error().c_str());
        }
    }
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Falling back to the built-in test arena");
    map_ = mapio::fromTilemap(makeTestArena());
}

void App::loadMissions() {
    missions_.clear();
    const FileData file = loadAssetFile(kMissionsFile);
    if (!file) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s not found: no missions", kMissionsFile);
        return;
    }
    const std::string_view text(reinterpret_cast<const char*>(file.data.get()), file.size);
    auto parsed = mapio::parseMissionList(text);
    if (!parsed) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s: %s", kMissionsFile, parsed.error().c_str());
        return;
    }
    missions_ = std::move(*parsed);
    std::vector<Menu::MissionEntry> entries;
    entries.reserve(missions_.size());
    for (const mapio::MissionInfo& m : missions_) entries.push_back({m.id, m.name, m.description, m.stages.size()});
    menu_.setMissions(std::move(entries));
}

void App::startLocalServer(std::optional<MissionDef> mission) {
    server::ServerConfig cfg;
    cfg.rules.mode = mission ? GameMode::Mission : GameMode::Waves;
    if (mission) {
        cfg.mapName = mission->id;
        cfg.mission = std::move(mission);
    }
    cfg.seed = SDL_GetPerformanceCounter();
    cfg.maxPlayers = 1;
    cfg.snapshotInterval = 1; // free on loopback; minimal interpolation delay
    cfg.allowRequests = true;
    loopback_ = std::make_unique<net::LoopbackNetwork>();
    serverTransport_ = loopback_->listen();
    localServer_ = std::make_unique<server::GameServer>(*serverTransport_, map_.tilemap, std::move(cfg));
    serverThread_.start(*localServer_);
}

void App::startSinglePlayer() {
    endSession();
    online_ = false;
    startLocalServer();
    enterGame(loopback_->connect());
}

void App::startMission(std::size_t index) {
    if (index >= missions_.size()) return;
    endSession();
    if (!loadMission(index)) {
        menu_.setError("COULD NOT LOAD THE MISSION");
        return;
    }
    startLocalServer(mission_->def);
    enterGame(loopback_->connect(), missionHash(mission_->def));
}

// Loads a mission's maps and makes its first stage the current map.
bool App::loadMission(std::size_t index) {
    const mapio::MapLoader loader = [](const std::string& path) -> std::expected<mapio::MapData, std::string> {
        const FileData file = loadAssetFile(path);
        if (!file) return std::unexpected("can't read " + path);
        return mapio::parseTiledMap({reinterpret_cast<const char*>(file.data.get()), file.size});
    };
    auto loaded = mapio::buildMission(missions_[index], loader);
    if (!loaded) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "mission %s: %s", missions_[index].id.c_str(),
                     loaded.error().c_str());
        return false;
    }
    mission_ = std::move(*loaded);
    missionIndex_ = index;
    shownStage_ = kNoStage; // placed once the Welcome brings the match seed
    missionSaved_ = false;
    // Copy-assigned in place: a NetClient may hold a reference to map_.tilemap.
    map_ = mission_->maps.front(); // buildMission guarantees at least one stage
    return true;
}

// Online: the Welcome says what the server is playing. Loads it from our own
// assets and returns its hash, for the NetClient to compare with the server's.
std::expected<std::uint64_t, std::string> App::loadServerContent(const net::Welcome& w) {
    if (w.rules.mode != GameMode::Mission) return map_.tilemap.contentHash(); // the arena, already loaded
    // Matched against our own list; the server's text never becomes a file path.
    const std::string_view id = w.mapNameView();
    const auto it = std::ranges::find(missions_, id, &mapio::MissionInfo::id);
    if (it == missions_.end()) return std::unexpected("unknown mission " + std::string(id));
    if (!loadMission(static_cast<std::size_t>(it - missions_.begin())))
        return std::unexpected("could not load mission " + it->id);
    cameraBase_ = map_.tilemap.spawnPoint();
    return missionHash(mission_->def);
}

void App::startOnline(const Endpoint& endpoint) {
    endSession();
    online_ = true;
    endpoint_ = endpoint;
    menu_.close(gpu_.window());
    const std::string_view name = menu_.name();
    SDL_Log("Connecting to %s:%u as %.*s", endpoint_.host.c_str(), endpoint_.port, static_cast<int>(name.size()),
            name.data());
    connectJob_ = std::make_unique<ConnectJob>(endpoint_);
    mode_ = Mode::Connecting;
}

void App::pollConnect() {
    // Cancelled lookups: join them once their thread is done (the join is then instant).
    std::erase_if(abandonedJobs_, [](const std::unique_ptr<ConnectJob>& job) { return job->done(); });
    if (mode_ != Mode::Connecting || !connectJob_ || !connectJob_->done()) return;
    const std::unique_ptr<ConnectJob> job = std::move(connectJob_);
    if (std::unique_ptr<net::Transport> transport = job->takeTransport()) {
        enterGame(std::move(transport));
    } else {
        const std::string error = job->error().empty() ? std::string{"connection failed"} : job->error();
        returnToMenu(Menu::Screen::Multiplayer, error);
    }
}

void App::enterGame(std::unique_ptr<net::Transport> transport, std::optional<std::uint64_t> mapHash) {
    menu_.close(gpu_.window());
    net_ = std::make_unique<netclient::NetClient>(std::move(transport), map_.tilemap, menu_.name(), mapHash);
    if (online_) net_->setContentResolver([this](const net::Welcome& w) { return loadServerContent(w); });
    cameraBase_ = map_.tilemap.spawnPoint();
    mode_ = Mode::Game;
    updateCursor(); // replaced by the in-game crosshair (shown again in the shop)
}

void App::endSession() {
    if (connectJob_) {
        // A lookup can't be interrupted; let it finish in the background.
        if (!connectJob_->done()) abandonedJobs_.push_back(std::move(connectJob_));
        connectJob_.reset();
    }
    if (net_) {
        net_->disconnect();
        net_.reset();
    }
    // The server thread goes before the server and its transport.
    serverThread_.stop();
    localServer_.reset();
    serverTransport_.reset();
    loopback_.reset();

    view_ = {};
    hud_.reset();
    shop_.reset();
    vfx_.clear();
    latchedButtons_ = 0;
    selectedWeapon_ = 0;
    hadLocal_ = false;
    wasGameOver_ = false;
    viewSlot_ = kNoSlot;
    deathBeat_ = 0.0f;
    paused_ = false;
    enemyAge_.fill(kEnemyFadeIn);
    playerTagAlpha_.fill(0.0f);
    enemyTagAlpha_.fill(0.0f);
    online_ = false;
}

void App::returnToMenu(Menu::Screen screen, std::string_view error) {
    const std::string message(error); // may point into the session being torn down
    endSession();
    if (mission_) {
        // Back to the arena (the menu background, survival and online play).
        mission_.reset();
        loadMap();
    }
    mode_ = Mode::Menu;
    updateCursor();
    menu_.open(gpu_.window(), screen);
    if (!message.empty()) menu_.setError(message);
}

void App::onRestarted() {
    hud_.reset();
    shop_.reset();
    vfx_.clear();
    enemyAge_.fill(kEnemyFadeIn);
    hadLocal_ = false; // snap the camera to the new spawn
}

bool App::inShop() const noexcept {
    return mission_ && mode_ == Mode::Game && view_.rules.mode == GameMode::Mission && view_.phase == MatchPhase::Shop &&
           view_.local() != nullptr;
}

void App::updateCursor() {
    const bool want = mode_ != Mode::Game || inShop();
    if (want == cursorVisible_) return;
    if (want) SDL_ShowCursor();
    else SDL_HideCursor();
    cursorVisible_ = want;
}

Vec2 App::mouseVirtual() const noexcept {
    float mx = 0.0f, my = 0.0f;
    SDL_GetMouseState(&mx, &my);
    return renderer_.windowToVirtual({mx, my});
}

// Mission: follow the server's stage (swap the map), record completion, and keep
// the selected weapon one the player owns.
void App::syncMissionState() {
    if (const Player* lp = view_.local(); lp != nullptr && !lp->owns(static_cast<WeaponType>(selectedWeapon_))) {
        if (debugLog_)
            SDL_Log("debug: select %s -> %s (not owned; alive=%d owned=%u hp=%d)", kWeapons[selectedWeapon_].name,
                    weaponDef(lp->weapon).name, lp->alive ? 1 : 0, static_cast<unsigned>(lp->ownedMask), lp->hp);
        selectedWeapon_ = static_cast<std::uint8_t>(lp->weapon);
    }
    if (!mission_) return;
    if (net_ && net_->welcomed() && view_.stage != shownStage_ && view_.stage < mission_->maps.size()) {
        // Copy-assigned in place: the NetClient holds a reference to map_.tilemap.
        map_ = mission_->maps[view_.stage];
        // The random pickups go exactly where the server's World put them.
        placeRandomPickups(map_.tilemap, mission_->def.stages[view_.stage], net_->welcome().matchSeed, view_.stage);
        shownStage_ = view_.stage;
        vfx_.clear();
        shop_.reset();
        enemyAge_.fill(kEnemyFadeIn);
        enemyTagAlpha_.fill(0.0f);
        hadLocal_ = false;
    }
    const bool complete = view_.phase == MatchPhase::MissionComplete;
    if (complete && !missionSaved_) {
        // Co-op: not for someone who only joined to see the end screen.
        if (hadLocal_) menu_.markCompleted(mission_->def.id);
        missionSaved_ = true;
    } else if (!complete && missionSaved_) {
        missionSaved_ = false; // co-op: someone started the mission over
        onRestarted();
    }
}

// Whose eyes we see through: our own while alive; in co-op, a living teammate's
// after that. Our own death stays on screen for a moment before the cut.
void App::updateViewedPlayer(float dt) {
    const std::uint8_t before = viewSlot_;
    const Player* lp = view_.local();
    if (lp != nullptr && lp->alive) {
        viewSlot_ = view_.localSlot;
        deathBeat_ = 0.0f;
    } else if (!inCoop() || lp == nullptr || inShop()) {
        viewSlot_ = kNoSlot;
        deathBeat_ = 0.0f;
    } else {
        if (viewSlot_ == view_.localSlot) {
            deathBeat_ = kDeathBeatSeconds;
            viewSlot_ = kNoSlot;
        }
        deathBeat_ = std::max(0.0f, deathBeat_ - dt);
        if (deathBeat_ <= 0.0f && viewedPlayer() == nullptr) cycleSpectated(1);
    }
    if (viewSlot_ != before && viewSlot_ != kNoSlot) cameraBase_ = view_.players[viewSlot_].pos; // cut, don't pan
}

const Player* App::viewedPlayer() const noexcept {
    if (viewSlot_ >= view_.players.size()) return nullptr;
    const Player& p = view_.players[viewSlot_];
    return p.active && p.alive ? &p : nullptr;
}

// To the next / previous living teammate (kNoSlot if there is none).
void App::cycleSpectated(int step) noexcept {
    constexpr int n = static_cast<int>(World::kMaxPlayers);
    int s = viewSlot_ < World::kMaxPlayers ? viewSlot_ : view_.localSlot;
    viewSlot_ = kNoSlot;
    for (int i = 0; i < n; ++i) {
        s = (s + step + n) % n;
        const Player& p = view_.players[static_cast<std::size_t>(s)];
        if (!p.active || !p.alive) continue;
        viewSlot_ = static_cast<std::uint8_t>(s);
        cameraBase_ = p.pos;
        return;
    }
}

Vec2 App::listenerPos() const noexcept {
    if (const Player* p = viewedPlayer()) return p->pos;
    const Player* p = view_.local();
    return p && hadLocal_ ? p->pos : cameraBase_; // never spawned (joined mid-stage): no position yet
}

SDL_AppResult App::handleEvent(const SDL_Event& event) {
    if (event.type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
    // Global keys, in the menu and in game.
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        if (event.key.key == SDLK_F11) {
            setFullscreen((SDL_GetWindowFlags(gpu_.window()) & SDL_WINDOW_FULLSCREEN) == 0);
            return SDL_APP_CONTINUE;
        }
    }

    switch (mode_) {
    case Mode::Menu: {
        Vec2 mouse{};
        if (event.type == SDL_EVENT_MOUSE_MOTION) mouse = renderer_.windowToVirtual({event.motion.x, event.motion.y});
        else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
            mouse = renderer_.windowToVirtual({event.button.x, event.button.y});
        switch (menu_.handleEvent(event, mouse, renderer_.virtualSize())) {
        case Menu::Action::StartMission: startMission(menu_.missionIndex()); break;
        case Menu::Action::SinglePlayer: startSinglePlayer(); break;
        case Menu::Action::Connect: startOnline(menu_.endpoint()); break;
        case Menu::Action::VolumeChanged:
            audio_.setMasterGain(menu_.volumeGain());
            if (!menu_.draggingVolume()) audio_.play(Sound::ReloadEnd, 0.7f); // a sample at the new level
            break;
        case Menu::Action::VsyncChanged: vsyncDirty_ = true; break; // applied between frames
        case Menu::Action::FullscreenChanged: setFullscreen(menu_.fullscreen()); break;
        case Menu::Action::FpsCapChanged:
            fpsCap_ = menu_.fpsCap();
            nextFrameNs_ = 0; // restart the schedule
            break;
        case Menu::Action::Quit: return SDL_APP_SUCCESS;
        case Menu::Action::None: break;
        }
        return SDL_APP_CONTINUE;
    }
    case Mode::Connecting:
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
            (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_Q))
            returnToMenu(Menu::Screen::Multiplayer);
        return SDL_APP_CONTINUE;
    case Mode::Game:
        return handleGameEvent(event);
    }
    return SDL_APP_CONTINUE;
}

SDL_AppResult App::handleGameEvent(const SDL_Event& event) {
    const bool disconnected = net_->state() == netclient::ConnectionState::Disconnected;
    const bool gameOver = view_.gameOver;
    const bool complete = inMission() && view_.phase == MatchPhase::MissionComplete;
    // Leaving a game: online back to the multiplayer screen (to reconnect), a
    // mission to mission select, else the main menu.
    const Menu::Screen menuScreen = online_     ? Menu::Screen::Multiplayer
                                    : inMission() ? Menu::Screen::Missions
                                                  : Menu::Screen::Main;

    // Mission shop: it takes the mouse and keyboard (Esc still opens the pause menu).
    if (inShop() && !paused_ && !disconnected) {
        const bool passThrough =
            event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            (event.type == SDL_EVENT_KEY_DOWN &&
             (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_F3 || event.key.key == SDLK_F4 ||
              event.key.key == SDLK_F9));
        if (!passThrough) {
            Vec2 mouse{};
            if (event.type == SDL_EVENT_MOUSE_MOTION) mouse = renderer_.windowToVirtual({event.motion.x, event.motion.y});
            else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                mouse = renderer_.windowToVirtual({event.button.x, event.button.y});
            const Shop::Result r = shop_.handleEvent(event, mouse, renderer_.virtualSize(), *view_.local());
            if (r.action == Shop::Action::Buy)
                net_->request(net::RequestKind::Buy, static_cast<std::uint8_t>(r.item));
            else if (r.action == Shop::Action::Sell)
                net_->request(net::RequestKind::Sell, static_cast<std::uint8_t>(r.item));
            else if (r.action == Shop::Action::Start) {
                const Player* me = view_.local();
                net_->request(net::RequestKind::Ready, inCoop() && me && me->ready ? 0 : 1);
            }
            return SDL_APP_CONTINUE;
        }
    }

    switch (event.type) {
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (!paused_ && !gameOver && !complete && !disconnected) {
            paused_ = true;
            if (!online_) net_->request(net::RequestKind::Pause);
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        if (paused_) break;
        const int notches =
            event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.integer_y : event.wheel.integer_y;
        if (const int step = weaponStepFromWheel(notches); step != 0) {
            const std::uint8_t before = selectedWeapon_;
            cycleWeapon(step);
            if (debugLog_ && selectedWeapon_ != before)
                SDL_Log("debug: select %s -> %s (wheel)", kWeapons[before].name, kWeapons[selectedWeapon_].name);
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (spectating()) {
            if (paused_) break;
            if (event.button.button == SDL_BUTTON_LEFT) cycleSpectated(1);
            else if (event.button.button == SDL_BUTTON_RIGHT) cycleSpectated(-1);
            break;
        }
        // Latched until a sim tick consumes it: a quick click between ticks still fires.
        if (event.button.button == SDL_BUTTON_LEFT && !paused_)
            latchedButtons_ |= static_cast<std::uint8_t>(InputButton::Fire);
        else if (event.button.button == SDL_BUTTON_RIGHT && !paused_ && !inShop())
            latchedButtons_ |= static_cast<std::uint8_t>(InputButton::Melee);
        break;
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat) break;
        // Weapon slots go by key position, like WASD: some layouts (AZERTY, Czech)
        // type digits only with Shift, and SDL's keycodes make up for that only on
        // the French one ("french_numbers" in SDL_HINT_KEYCODE_OPTIONS).
        static_assert(kWeaponCount <= 9 && SDL_SCANCODE_9 - SDL_SCANCODE_1 == 8);
        if (const int slot = static_cast<int>(event.key.scancode) - static_cast<int>(SDL_SCANCODE_1);
            slot >= 0 && slot < static_cast<int>(kWeaponCount)) {
            if (const auto w = static_cast<std::size_t>(kWeaponSlots[static_cast<std::size_t>(slot)]);
                !paused_ && ownsWeapon(w)) {
                if (debugLog_ && selectedWeapon_ != w)
                    SDL_Log("debug: select %s -> %s (key)", kWeapons[selectedWeapon_].name, kWeapons[w].name);
                selectedWeapon_ = static_cast<std::uint8_t>(w);
            }
            break;
        }
        switch (event.key.key) {
        case SDLK_ESCAPE:
            if (disconnected) {
                returnToMenu(menuScreen, net_->disconnectReason());
            } else if (online_ && !net_->hasLocalPlayer()) {
                returnToMenu(menuScreen); // cancel connecting
            } else if (!gameOver && !complete) {
                paused_ = !paused_;
                if (!online_) net_->request(paused_ ? net::RequestKind::Pause : net::RequestKind::Resume);
            }
            break;
        case SDLK_Q:
            if (disconnected) returnToMenu(menuScreen, net_->disconnectReason());
            else if (paused_ || gameOver || complete) returnToMenu(menuScreen);
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (complete) returnToMenu(menuScreen);
            break;
        case SDLK_V:
            if (!paused_ && !inShop()) latchedButtons_ |= static_cast<std::uint8_t>(InputButton::Melee);
            break;
        case SDLK_R:
            // Co-op: any player can start over, after a failure or a win.
            if ((gameOver && (!online_ || inCoop())) || (complete && inCoop())) net_->request(net::RequestKind::Restart);
            else if (!paused_) latchedButtons_ |= static_cast<std::uint8_t>(InputButton::Reload);
            break;
        case SDLK_F3:
            showDebug_ = !showDebug_;
            break;
        case SDLK_F9: // god mode (testing cheat; the server honours it only in single player)
            if (const Player* lp = view_.local(); lp != nullptr && !online_)
                net_->request(net::RequestKind::God, lp->god ? 0 : 1);
            break;
        case SDLK_F4:
            fogMode_ = fogMode_ == FogMode::Cone ? FogMode::AllRound
                     : fogMode_ == FogMode::AllRound ? FogMode::Off
                                                     : FogMode::Cone;
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return SDL_APP_CONTINUE;
}

bool App::ownsWeapon(std::size_t w) const noexcept {
    if (w >= kWeaponCount) return false;
    const Player* lp = view_.local();
    return lp == nullptr || lp->owns(static_cast<WeaponType>(w));
}

// Steps to the next / previous weapon the player owns, in slot order (wrapping).
void App::cycleWeapon(int step) noexcept {
    constexpr int n = static_cast<int>(kWeaponCount);
    int s = static_cast<int>(weaponSlot(static_cast<WeaponType>(selectedWeapon_)));
    for (int i = 0; i < n; ++i) {
        s = ((s + step) % n + n) % n;
        if (ownsWeapon(static_cast<std::size_t>(kWeaponSlots[static_cast<std::size_t>(s)]))) break;
    }
    selectedWeapon_ = static_cast<std::uint8_t>(kWeaponSlots[static_cast<std::size_t>(s)]);
}

SDL_AppResult App::iterate() {
    pollConnect();
    if (SDL_GetWindowFlags(gpu_.window()) & SDL_WINDOW_MINIMIZED) {
        // Keep the connection alive (and the clocks running) while minimized.
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double dt = std::min(static_cast<double>(now - lastCounter_) / perfFreq_, kMaxFrameSeconds);
        lastCounter_ = now;
        prevTargetVblankNs_ = 0;
        targetVblankNs_ = 0; // no schedule to continue from when we come back
        if (mode_ == Mode::Game) {
            PlayerInput idle;
            idle.weapon = selectedWeapon_;
            net_->update(dt, idle);
        }
        SDL_Delay(10);
        return pumpEvents(); // restore, quit

    }

    // Wait for the GPU and the swapchain image first, then sample input: keeps
    // input-to-photon latency low (on Metal the vsync wait is in the acquire).
    // The fps cap sleeps first, so input is still sampled right after the wait.
    const std::uint64_t frameStart = SDL_GetPerformanceCounter();
    paceFrame();
    pacedAt_ = SDL_GetPerformanceCounter();
    renderer_.beginFrame();
    const std::uint64_t waited = SDL_GetPerformanceCounter();
    // Before the events: their sounds (menus, shop) count toward this frame's
    // per-sound limit, in every mode.
    audio_.beginFrame();
    // May switch modes. Safe while beginFrame() holds the swapchain image: mode
    // switches do no GPU work, and vsync changes wait for applyPendingVsync().
    // Quitting here is fine too: ~Renderer submits the acquired frame.
    if (const SDL_AppResult r = pumpEvents(); r != SDL_APP_CONTINUE) return r;

    const std::uint64_t now = SDL_GetPerformanceCounter();
    // The frame clock ticks when the frame starts (after the pacing/vsync wait),
    // not after the event pump: macOS's pump time varies by several ms from frame
    // to frame, which would make the steps uneven while frames are shown evenly.
    double frameSeconds = std::min(static_cast<double>(waited - lastCounter_) / perfFreq_, kMaxFrameSeconds);
    lastCounter_ = waited;
    // With display-link pacing every frame is aimed at a known vblank, so step by
    // the time between those vblanks (when the frames are shown) rather than by
    // when the acquire happened to return, which wanders by a few ms on macOS.
    if (targetVblankNs_ != 0 && prevTargetVblankNs_ != 0 && targetVblankNs_ > prevTargetVblankNs_)
        frameSeconds = std::min(static_cast<double>(targetVblankNs_ - prevTargetVblankNs_) / 1e9, kMaxFrameSeconds);
    prevTargetVblankNs_ = targetVblankNs_;

    if (mode_ != Mode::Game) {
        fireBlocked_ = true;
        iterateMenu(frameSeconds);
        submitFrame();
        recordFrame(frameSeconds, frameStart, waited, now, SDL_GetPerformanceCounter());
        return SDL_APP_CONTINUE;
    }

    SampledInput in = inputMapper_.sample(renderer_, listenerPos());
    // The view uses the live cursor for zero aim lag; while paused, hold the last
    // aim so the player sprite and vision cone don't keep turning with the mouse.
    if (paused_) {
        in.input.aimAngle = pausedAim_.aimAngle;
        in.mouseWorld = pausedAim_.mouseWorld;
    } else {
        pausedAim_ = {in.input.aimAngle, in.mouseWorld};
    }

    // Network + prediction. The input is used for every sim tick this frame;
    // events are consumed right after (they only live until the next update).
    PlayerInput send = in.input;
    send.weapon = selectedWeapon_;
    if (paused_ || inShop()) fireBlocked_ = true;
    else if (!in.input.has(InputButton::Fire)) fireBlocked_ = false;
    if (fireBlocked_) {
        constexpr auto fire = static_cast<std::uint8_t>(InputButton::Fire);
        send.buttons &= static_cast<std::uint8_t>(~fire);
        latchedButtons_ &= static_cast<std::uint8_t>(~fire);
    }
    if (paused_) {
        send.moveX = send.moveY = 0.0f;
        send.buttons = 0;
    } else {
        send.buttons |= latchedButtons_;
    }
    net_->update(frameSeconds, send);
    if (net_->ticksSimulated() > 0) latchedButtons_ = 0;
    for (const Event& e : net_->events()) handleSimEvent(e);
    net_->buildView(view_);
    syncMissionState();
    updateViewedPlayer(static_cast<float>(frameSeconds));
    updateCursor();

    if (wasGameOver_ && !view_.gameOver) onRestarted();
    wasGameOver_ = view_.gameOver;
    // Can't pause a finished game: Esc is off on the end screens, so a pause that
    // crossed the end on the wire would stay up.
    const bool ended = view_.gameOver || (inMission() && view_.phase == MatchPhase::MissionComplete);
    if (ended && paused_) {
        paused_ = false;
        if (!online_) net_->request(net::RequestKind::Resume);
    }
    if (const Player* lp = view_.local(); !hadLocal_ && lp != nullptr && lp->alive) {
        cameraBase_ = lp->pos; // first spawn: no pan from the map's corner
        hadLocal_ = true;
    }

    // Single player pause freezes effects too; online the world keeps going.
    const bool frozen = paused_ && !online_;
    const float dt = frozen ? 0.0f : static_cast<float>(frameSeconds);
    vfx_.update(dt);
    hud_.update(dt, view_);
    shop_.update(static_cast<float>(frameSeconds));
    for (float& age : enemyAge_) age += dt;
    {
        const Vec2 listener = listenerPos();
        for (const Vfx::Landing& l : vfx_.casingLandings()) {
            if (l.kind == Vfx::Casing::Shell) audio_.playAt(Sound::ShellCasing, l.pos, listener, 0.35f);
            else audio_.playAt(Sound::Casing, l.pos, listener, 0.3f, l.kind == Vfx::Casing::Pistol ? 1.25f : 1.0f);
        }
    }

    buildFrame(in, net_->predictionAlpha(), dt);
    submitFrame();
    recordFrame(frameSeconds, frameStart, waited, now, SDL_GetPerformanceCounter());
    return SDL_APP_CONTINUE;
}

void App::iterateMenu(double frameSeconds) {
    const auto dt = static_cast<float>(frameSeconds);
    menuTime_ += dt;
    menu_.update(dt);
    hud_.update(dt, view_); // animates the "CONNECTING..." dots

    const Vec2 view = renderer_.virtualSize();
    panCamera();
    renderer_.setFogEnabled(false);
    renderer_.setFocus(cameraBase_);

    renderer_.batch().begin();
    drawTiles();
    if (mode_ == Mode::Connecting) {
        drawConnecting(view);
    } else {
        menu_.draw(renderer_.batch(), renderer_.atlas(), view, mouseVirtual());
    }
}

// Menu / shop background: the map, drifting slowly on a Lissajous path that stays inside it.
void App::panCamera() {
    const Vec2 mapSize{static_cast<float>(map_.tilemap.width()) * kTileSize,
                       static_cast<float>(map_.tilemap.height()) * kTileSize};
    const Vec2 view = renderer_.virtualSize();
    const Vec2 range{std::max(0.0f, (mapSize.x - view.x) * 0.5f), std::max(0.0f, (mapSize.y - view.y) * 0.5f)};
    cameraBase_ = mapSize * 0.5f + Vec2{range.x * std::sin(menuTime_ * kMenuPanRateX),
                                        range.y * std::sin(menuTime_ * kMenuPanRateY + 1.0f)};
    renderer_.camera().position = cameraBase_;
}

void App::drawConnecting(Vec2 viewSize) {
    std::array<char, 96> buf{};
    const auto res = std::format_to_n(buf.data(), buf.size(), "{}:{}", endpoint_.host, endpoint_.port);
    hud_.drawConnection(renderer_.batch(), renderer_.atlas(), viewSize, "CONNECTING",
                        {buf.data(), static_cast<std::size_t>(std::min<std::ptrdiff_t>(res.size, 96))}, false);
}

void App::handleSimEvent(const Event& e) {
    const std::uint8_t slot = net_->localSlot();
    hud_.onEvent(e, slot);
    const Vec2 listener = listenerPos();
    const bool local = e.team == Team::Player && e.entity.index == slot;

    switch (e.type) {
    case EventType::Shot: {
        const bool enemy = e.team != Team::Player;
        const WeaponDef& w = weaponDef(e.weapon);
        if (!enemy && e.value == slot) {
            audio_.play(shootSound(e.weapon), 0.85f);
            vfx_.addKick(e.dir, w.recoilKick);
        } else {
            // Enemies sound like the gun they carry (their rifle has its own variant).
            const Sound sound =
                enemy && e.weapon == WeaponType::AssaultRifle ? Sound::EnemyShoot : shootSound(e.weapon);
            audio_.playAt(sound, e.pos, listener, 0.8f);
        }
        vfx_.muzzleFlash(e.pos, e.dir, enemy || w.pellets > 1);
        // Manual actions eject when cycled (ActionCycled), not on the shot.
        if (enemy || w.pumpTicks == 0) vfx_.ejectCasing(e.pos - e.dir * kMuzzleToPort, e.dir, casingOf(e.weapon));
        break;
    }
    case EventType::ActionCycled: {
        // Pump stroke: rack sound, the spent hull flies out of the port.
        if (local) audio_.play(Sound::ShotgunPump, 0.7f);
        else audio_.playAt(Sound::ShotgunPump, e.pos, listener, 0.5f);
        const float port = std::max(0.0f, weaponDef(e.weapon).muzzleOffset - kMuzzleToPort);
        vfx_.ejectCasing(e.pos + e.dir * port, e.dir, casingOf(e.weapon));
        break;
    }
    case EventType::DryFire:
        if (local) audio_.play(Sound::DryFire, 0.8f);
        break;
    case EventType::Melee:
        if (e.entity.index < meleeAnim_.size()) meleeAnim_[e.entity.index] = kMeleeAnimSeconds;
        if (local) audio_.play(Sound::MeleeSwing, 0.6f);
        else audio_.playAt(Sound::MeleeSwing, e.pos, listener, 0.45f);
        break;
    case EventType::MeleeHit:
        // The victim's hurt event brings the flesh impact and blood; this is the blow itself.
        if (e.source == slot) {
            audio_.play(Sound::MeleeHit, 0.8f);
            vfx_.addTrauma(0.15f);
            vfx_.addKick(e.dir, 1.2f);
        } else {
            audio_.playAt(Sound::MeleeHit, e.pos, listener, 0.7f);
        }
        break;
    case EventType::ReloadStarted:
        if (!local) break;
        if (weaponDef(e.weapon).shellFed()) audio_.play(Sound::WeaponDraw, 0.4f, 0.9f);
        else audio_.play(Sound::ReloadStart, 0.7f, reloadPitch(e.weapon));
        break;
    case EventType::ReloadFinished:
        if (!local) break;
        if (weaponDef(e.weapon).shellFed()) audio_.play(Sound::ShotgunPump, 0.7f); // port load: action racked open, shell dropped in, slammed shut
        else audio_.play(e.value == 1 ? Sound::ReloadEndEmpty : Sound::ReloadEnd, 0.75f, reloadPitch(e.weapon));
        break;
    case EventType::ShellLoaded:
        if (local) audio_.play(Sound::ShellLoad, 0.6f);
        break;
    case EventType::WeaponSwitched:
        if (local) audio_.play(Sound::WeaponDraw, 0.6f);
        break;
    case EventType::ProjectileHitWall:
        audio_.playAt(Sound::ImpactWall, e.pos, listener, 0.45f);
        vfx_.wallImpact(e.pos, e.dir);
        break;
    case EventType::EnemyHurt:
        audio_.playAt(Sound::ImpactFlesh, e.pos, listener, 0.7f);
        vfx_.bloodHit(e.pos, e.dir, 4);
        break;
    case EventType::EnemyDied:
        audio_.playAt(Sound::EnemyDie, e.pos, listener, 0.8f);
        if (e.source == slot) audio_.play(Sound::KillConfirm, 0.55f);
        vfx_.bloodDeath(e.pos, e.dir);
        break;
    case EventType::EnemySpawned:
        if (e.entity.index < enemyAge_.size()) {
            enemyAge_[e.entity.index] = 0.0f;
            enemyTagAlpha_[e.entity.index] = 0.0f;
        }
        break;
    case EventType::PlayerHurt:
        audio_.playAt(Sound::PlayerHurt, e.pos, listener);
        vfx_.bloodHit(e.pos, e.dir, 5);
        if (local) vfx_.addTrauma(0.25f);
        break;
    case EventType::PlayerDied:
        // The death sound is a "you died" cue; other players' deaths are heard
        // through the killing hit's flesh impact.
        if (local) {
            audio_.play(Sound::PlayerDie);
            vfx_.addTrauma(0.5f);
        }
        vfx_.bloodDeath(e.pos, e.dir);
        break;
    case EventType::PlayerSpawned:
        if (local) cameraBase_ = e.pos; // respawn: cut, don't pan across the map
        break;
    case EventType::WaveStarted:
        audio_.play(Sound::WaveStart, 0.7f);
        break;
    case EventType::WaveCleared:
        audio_.play(Sound::WaveClear, 0.6f);
        break;
    case EventType::RoundStarted:
        audio_.play(Sound::WaveStart, 0.7f);
        break;
    case EventType::RoundEnded:
        audio_.play(Sound::WaveClear, 0.6f);
        break;
    case EventType::PlayerKilled:
        if (e.value == slot && e.entity.index != slot) audio_.play(Sound::KillConfirm, 0.55f);
        break; // otherwise HUD kill feed only
    case EventType::StageStarted:
        audio_.play(Sound::WaveStart, 0.7f);
        break;
    case EventType::StageCleared:
    case EventType::MissionComplete:
        audio_.play(Sound::WaveClear, 0.6f);
        break;
    case EventType::MoneyEarned:
        break; // HUD popup only
    case EventType::Purchased:
        if (!local) break;
        audio_.play(Sound::ReloadEnd, 0.6f, 1.3f);
        shop_.onPurchased(static_cast<ShopItem>(e.value));
        break;
    case EventType::Sold:
        if (!local) break;
        audio_.play(Sound::ReloadEnd, 0.6f, 0.8f);
        shop_.onSold(static_cast<ShopItem>(e.value));
        break;
    case EventType::PickedUp: {
        if (e.value < 0 || static_cast<std::size_t>(e.value) >= kPickupTypeCount) break;
        const PickupKind kind = pickupDef(static_cast<PickupType>(e.value)).kind;
        const Sound sound = kind == PickupKind::Weapon  ? Sound::PickupGun
                            : kind == PickupKind::Ammo  ? Sound::PickupAmmo
                            : kind == PickupKind::Armor ? Sound::PickupArmor
                                                        : Sound::PickupMed;
        if (local) audio_.play(sound, 0.7f);
        else audio_.playAt(sound, e.pos, listener, 0.45f);
        break;
    }
    }
}

void App::buildFrame(const SampledInput& in, float alpha, float frameDt) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    batch.begin();

    const Vec2 viewSize = renderer_.virtualSize();
    const bool disconnected = net_->state() == netclient::ConnectionState::Disconnected;
    if (inShop()) {
        // Between stages: the next stage's map drifts behind the shop.
        menuTime_ += frameDt;
        panCamera();
        renderer_.setFogEnabled(false);
        renderer_.setFocus(cameraBase_);
        fogOn_ = false;
        drawTiles();
        shop_.draw(batch, atlas, viewSize, mouseVirtual(), view_, mission_->def);
        if (disconnected) hud_.drawConnection(batch, atlas, viewSize, "DISCONNECTED", net_->disconnectReason(), true);
        else if (paused_) hud_.drawPause(batch, atlas, viewSize, online_, true);
        if (showDebug_) drawDebugOverlay();
        return;
    }

    const Player* player = view_.local();
    const bool alive = player && player->alive;
    // The player on screen: us, or the teammate we spectate.
    const Player* viewed = viewedPlayer();
    const Player* eyes = viewed != nullptr ? viewed : player;
    const Vec2 eyePos = eyes ? lerp(eyes->prevPos, eyes->pos, alpha) : cameraBase_;

    // Camera: follow the interpolated player, leaning toward the cursor. Shake is
    // applied on top so it never accumulates into the follow state.
    if (viewed != nullptr) {
        Vec2 lead = alive ? (in.mouseWorld - eyePos) * kCameraLookAhead : fromAngle(viewed->aim) * kSpectateLead;
        if (const float len = length(lead); len > kCameraMaxLead) lead = lead * (kCameraMaxLead / len);
        gpu::Camera follow{cameraBase_, renderer_.camera().viewSize};
        follow.follow(eyePos + lead, kCameraSharpness, frameDt);
        cameraBase_ = follow.position;
    }
    renderer_.camera().position = cameraBase_ + vfx_.cameraOffset();
    // The live cursor for ourselves, like the player sprite. Fog stays up over our
    // own death too when there's a teammate to cut to.
    updateFog(eyePos, alive ? in.input.aimAngle : eyes ? eyes->aim : 0.0f,
              viewed != nullptr || (deathBeat_ > 0.0f && !view_.gameOver));

    drawTiles();
    vfx_.drawGround(batch, atlas);
    drawEntities(in, alpha, frameDt);
    drawProjectiles(alpha);
    vfx_.drawAir(batch, atlas);

    if (disconnected) {
        hud_.drawConnection(batch, atlas, viewSize, "DISCONNECTED", net_->disconnectReason(), true);
    } else if (online_ && !net_->hasLocalPlayer()) {
        drawConnecting(viewSize);
    } else {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        Hud::Options opt;
        opt.viewSize = viewSize;
        opt.paused = paused_;
        opt.online = online_;
        opt.spectated = spectating() ? viewSlot_ : kNoSlot;
        opt.showScores = keys[SDL_SCANCODE_TAB];
        opt.tuning = net_->tuning();
        opt.stageCount = mission_ ? static_cast<std::uint32_t>(mission_->def.stages.size()) : 0;
        opt.playerScreen = renderer_.camera().worldToVirtual(eyePos);
        hud_.draw(batch, atlas, view_, opt);
        if (alive && !paused_) drawCrosshair(in);
    }

    if (showDebug_) drawDebugOverlay();
}

void App::updateFog(Vec2 eyePos, float aim, bool hasEyes) {
    // With no one alive to look through (or F4 "off") everything is visible.
    const bool on = hasEyes && fogMode_ != FogMode::Off;
    fogOn_ = on;
    renderer_.setFogEnabled(on);
    if (!on) return;

    const gpu::Camera& cam = renderer_.camera();
    const Vec2 tl = cam.snappedTopLeft();
    VisionCone cone;
    cone.aimAngle = aim;
    cone.range = kVisionRange;
    if (fogMode_ == FogMode::Cone) {
        cone.fovHalf = kVisionFovHalf;
        cone.nearRadius = kVisionNearRadius;
    }
    visibility_.compute(map_.tilemap, eyePos, cone, tl, tl + cam.viewSize + Vec2{1.0f, 1.0f});
    renderer_.visibility().begin();
    renderer_.visibility().add(visibility_.triangles());
}

void App::drawCrosshair(const SampledInput& in) {
    // Four ticks around the cursor whose gap matches the current cone of fire at
    // the cursor's distance: bloom and movement visibly open it up.
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    const Player* lp = view_.local();
    if (lp == nullptr) return;
    const Player& p = *lp;
    const float speedFrac = length(p.vel) / net_->tuning().maxSpeed;
    const WeaponDef& w = weaponDef(p.weapon);
    // Shotguns: the pellet pattern widens the cone the crosshair shows.
    const float spread = currentSpread(w, p.bloom, speedFrac) + (w.pellets > 1 ? w.pelletSpread : 0.0f);
    const float dist = length(in.mouseWorld - p.pos);
    const float gap = std::clamp(std::round(dist * std::tan(spread)), 2.0f, 40.0f);
    constexpr float kTick = 3.0f;

    const Vec2 c{std::floor(in.mouseVirtual.x), std::floor(in.mouseVirtual.y)};
    const std::array<std::pair<Vec2, Vec2>, 5> parts{{
        {{c.x - gap - kTick, c.y}, {kTick, 1.0f}},
        {{c.x + gap + 1.0f, c.y}, {kTick, 1.0f}},
        {{c.x, c.y - gap - kTick}, {1.0f, kTick}},
        {{c.x, c.y + gap + 1.0f}, {1.0f, kTick}},
        {c, {1.0f, 1.0f}},
    }};
    for (const auto& [pos, size] : parts) batch.drawRect(gpu::Layer::Ui, atlas, pos + Vec2{1.0f, 1.0f}, size, {0, 0, 0, 150});
    for (const auto& [pos, size] : parts) batch.drawRect(gpu::Layer::Ui, atlas, pos, size, {235, 235, 225, 230});
    hud_.drawHitMarker(batch, atlas, c);
}

void App::drawTiles() {
    const Tilemap& map = map_.tilemap;
    const gpu::Camera& cam = renderer_.camera();
    const Vec2 tl = cam.snappedTopLeft();

    const int x0 = std::max(0, Tilemap::toTile(tl.x));
    const int y0 = std::max(0, Tilemap::toTile(tl.y));
    const int x1 = std::min(map.width() - 1, Tilemap::toTile(tl.x + cam.viewSize.x + 1.0f));
    const int y1 = std::min(map.height() - 1, Tilemap::toTile(tl.y + cam.viewSize.y + 1.0f));

    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    const auto w = static_cast<std::size_t>(map.width());
    for (const mapio::TileLayer& layer : map_.layers) {
        for (int ty = y0; ty <= y1; ++ty) {
            const std::uint32_t* row = layer.gids.data() + static_cast<std::size_t>(ty) * w;
            for (int tx = x0; tx <= x1; ++tx) {
                const std::uint32_t gid = row[tx];
                if (gid < map_.firstGid) continue; // 0 = empty
                const Vec2 pos{static_cast<float>(tx) * kTileSize, static_cast<float>(ty) * kTileSize};
                batch.draw(gpu::Layer::World, atlas,
                           {sprites::tile(gid - map_.firstGid), pos, 0.0f, gpu::kWhite, {0.0f, 0.0f}});
            }
        }
    }
}

void App::drawEntities(const SampledInput& in, float alpha, float frameDt) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    sorted_.clear();
    std::uint32_t order = 0;

    auto shadow = [&](Vec2 pos, float opacity, gpu::Layer layer = gpu::Layer::Actors) {
        const auto a = static_cast<std::uint8_t>(static_cast<float>(kShadowAlpha) * opacity);
        batch.draw(layer, atlas,
                   {sprites::kPuff, roundVec(pos + Vec2{0.0f, 5.0f}), 0.0f, {0, 0, 0, a}, {0.5f, 0.5f}, {2.2f, 1.0f}});
    };

    const float time = static_cast<float>(SDL_GetTicks()) * 0.001f;

    // Pickups: under everyone, with a faint shadow and an occasional glint
    // (staggered per pickup so they don't all flash together).
    const std::vector<PickupSpawn>& pickups = map_.tilemap.pickups();
    for (std::uint64_t m = view_.pickupMask; m != 0; m &= m - 1) {
        const auto i = static_cast<std::size_t>(std::countr_zero(m));
        if (i >= pickups.size()) break;
        const PickupSpawn& pk = pickups[i];
        batch.draw(gpu::Layer::Actors, atlas,
                   {sprites::kPuff, roundVec(pk.pos + Vec2{0.0f, 2.0f}), 0.0f,
                    {0, 0, 0, static_cast<std::uint8_t>(kShadowAlpha / 2)}, {0.5f, 0.5f}, {2.0f, 0.8f}});
        gpu::SpriteDraw d{sprites::kPickupByType[static_cast<std::size_t>(pk.type)], roundVec(pk.pos), 0.0f};
        const float wave = std::sin(time * kPickupGlintRate + static_cast<float>(i) * 1.7f);
        d.flash = wave > 0.0f ? kPickupGlint * wave * wave * wave * wave * wave * wave : 0.0f;
        batch.draw(gpu::Layer::Actors, atlas, d);
        // Label under it (guns, ammo and the vest; the medkit's cross speaks for itself).
        const PickupDef& def = pickupDef(pk.type);
        if (def.tag[0] != '\0')
            ui::drawTextCentered(batch, atlas, def.tag, std::round(pk.pos.x), std::round(pk.pos.y) + 6.0f,
                                 def.kind == PickupKind::Ammo ? kPickupAmmoTag : kPickupWeaponTag, 1, true,
                                 gpu::Layer::Actors);
    }

    for (std::size_t slot = 0; slot < view_.players.size(); ++slot) {
        const Player& p = view_.players[slot];
        if (!p.active || !p.alive) continue;
        const bool local = view_.hasLocal && slot == view_.localSlot;
        // Remote players are already interpolated (prevPos == pos).
        const Vec2 pos = lerp(p.prevPos, p.pos, alpha);
        // Local player aims with the live cursor, not the last sim tick: zero aim lag.
        const float aim = local && !paused_ ? in.input.aimAngle : p.aim;
        // Melee strike: a quick shove along the aim, then a slower return.
        Vec2 shove{};
        if (float& m = meleeAnim_[slot]; m > 0.0f) {
            m = std::max(0.0f, m - frameDt);
            const float u = 1.0f - m / kMeleeAnimSeconds;
            shove = fromAngle(aim) * (kMeleeShove * (u < 0.3f ? u / 0.3f : (1.0f - u) / 0.7f));
        }
        const SpriteRegion& sprite = sprites::kPlayerByWeapon[static_cast<std::size_t>(p.weapon)];
        gpu::SpriteDraw d{sprite, roundVec(pos + shove), aim};
        if (online_) d.color = ui::kSlotTints[slot];
        if (p.invulnTicks > 0) {
            d.color = {255, 90, 90, 255}; // brief red hit flash
            d.flash = 0.8f;
        } else if (p.spawnProtectTicks > 0) {
            // Spawn protection: soft pulsing shimmer.
            d.flash = 0.25f + 0.2f * std::sin(time * 14.0f);
            d.color.a = 190;
        }
        if (slot == viewSlot_) {
            // Own grid, aligned to the exact position: glides with the camera
            // instead of snapping a whole world pixel at a time (see Renderer::setFocus).
            renderer_.setFocus(pos);
            shadow(pos, 1.0f, gpu::Layer::Focus);
            batch.draw(gpu::Layer::Focus, atlas, d);
            continue;
        }
        shadow(pos, 1.0f);
        sorted_.push_back({pos.y, order++, d});
    }

    const std::span<const Enemy> enemies = view_.enemies;
    for (const Enemy& e : enemies) {
        const Vec2 pos = lerp(e.prevPos, e.pos, alpha);
        const float opacity = std::min(1.0f, enemyAge_[e.id.index] / kEnemyFadeIn);
        gpu::SpriteDraw d{sprites::kEnemyByType[static_cast<std::size_t>(e.type)], roundVec(pos), e.aim};
        if (e.flashTicks > 0) {
            d.color = gpu::kWhite;
            d.flash = 0.85f;
        }
        d.color.a = static_cast<std::uint8_t>(255.0f * opacity);
        shadow(pos, opacity);
        sorted_.push_back({pos.y, order++, d});
    }

    std::sort(sorted_.begin(), sorted_.end(), [](const SortedDraw& a, const SortedDraw& b) {
        return a.y != b.y ? a.y < b.y : a.order < b.order;
    });
    for (const SortedDraw& s : sorted_) batch.draw(gpu::Layer::Actors, atlas, s.draw);

    // Overlay opacity: eases toward 1 while the entity is in line of sight, 0 otherwise.
    const float fade = std::min(1.0f, frameDt * kTagFadeRate);
    auto tagAlpha = [&](float& a, Vec2 pos, float halfExtent) {
        const bool seen = !fogOn_ || visibility_.canSee(map_.tilemap, pos, halfExtent - kTagSightInset);
        a += ((seen ? 1.0f : 0.0f) - a) * fade;
        if (a < 0.02f) a = 0.0f;
        return a;
    };

    // Name tags over other players.
    const float playerHalf = net_->tuning().halfExtents.x;
    for (std::size_t slot = 0; slot < view_.players.size() && slot < playerTagAlpha_.size(); ++slot) {
        const Player& p = view_.players[slot];
        if (!online_ || !p.active || !p.alive || slot == viewSlot_) {
            playerTagAlpha_[slot] = 0.0f;
            continue;
        }
        const float a = tagAlpha(playerTagAlpha_[slot], p.pos, playerHalf);
        if (a <= 0.0f) continue;
        const gpu::Color tint = ui::kSlotTints[slot];
        ui::drawTextCentered(batch, atlas, view_.names[slot].view(), std::round(p.pos.x), std::round(p.pos.y) - 16.0f,
                             {tint.r, tint.g, tint.b, static_cast<std::uint8_t>(210.0f * a)}, 1, true,
                             gpu::Layer::Actors);
    }

    // Awareness indicators: "?" while suspicious/searching, "!" right after being spotted.
    for (const Enemy& e : enemies) {
        const Vec2 epos = lerp(e.prevPos, e.pos, alpha);
        const float seen = tagAlpha(enemyTagAlpha_[e.id.index], epos, e.tuning().halfExtent);
        char glyph = 0;
        gpu::Color color{};
        if (e.state == AiState::Chase && e.stateTicks < kTickRate) {
            glyph = '!';
            color = {230, 70, 50, 255};
        } else if (e.noticing || e.state == AiState::Investigate || e.state == AiState::Search) {
            glyph = '?';
            const float a = e.noticing ? 0.45f + 0.55f * e.awareness : 0.8f;
            color = {230, 200, 90, static_cast<std::uint8_t>(255.0f * a)};
        }
        if (!glyph || seen <= 0.0f) continue;
        color.a = static_cast<std::uint8_t>(static_cast<float>(color.a) * seen);
        const Vec2 pos = roundVec(epos) + Vec2{-1.0f, -15.0f};
        batch.draw(gpu::Layer::Actors, atlas, {sprites::glyph(glyph), pos + Vec2{1.0f, 1.0f}, 0.0f, {0, 0, 0, color.a}, {0.0f, 0.0f}});
        batch.draw(gpu::Layer::Actors, atlas, {sprites::glyph(glyph), pos, 0.0f, color, {0.0f, 0.0f}});
    }

    // Debug: vision cones.
    if (showDebug_) {
        for (const Enemy& e : enemies) {
            const EnemyTuning& t = e.tuning();
            const gpu::Color c = e.state == AiState::Chase ? gpu::Color{255, 60, 60, 70} : gpu::Color{255, 255, 255, 45};
            for (const float side : {-1.0f, 1.0f}) {
                batch.draw(gpu::Layer::World, atlas,
                           {sprites::kWhite, e.pos, e.aim + side * t.fovHalf, c, {0.0f, 0.5f}, {t.sightRange, 1.0f}});
            }
        }
    }
}

void App::drawProjectiles(float alpha) {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    for (const Projectile& pr : view_.projectiles) {
        const Vec2 head = lerp(pr.prevPos, pr.pos, alpha);
        const bool player = pr.team == Team::Player;
        const gpu::Color color = player ? kPlayerTracer : kEnemyTracer;
        const float angle = angleOf(pr.vel);
        // Never draw the streak behind the muzzle on the first frames of flight.
        const float len = std::min(player ? kPlayerTracerLen : kEnemyTracerLen, length(head - pr.origin));
        if (len < 1.0f) continue;
        const float headLen = std::min(kTracerHeadLen, len);
        // 1px-thick streaks anchored at the bullet's position, pointing back along its path.
        batch.draw(gpu::Layer::Actors, atlas,
                   {sprites::kWhite, head, angle, {color.r, color.g, color.b, 80}, {1.0f, 0.5f}, {len, 1.0f}});
        batch.draw(gpu::Layer::Actors, atlas, {sprites::kWhite, head, angle, color, {1.0f, 0.5f}, {headLen, 1.0f}});
    }
}

void App::drawDebugOverlay() {
    auto& batch = renderer_.batch();
    SDL_GPUTexture* atlas = renderer_.atlas();
    const float baseY = renderer_.virtualSize().y - 4.0f;
    constexpr float kPxPerMs = 2.0f;
    constexpr float kTargetMs = 1000.0f / 60.0f;

    constexpr float kGraphH = 70.0f;
    const auto graphW = static_cast<float>(frameTimings_.size());
    // Stacked bars, bottom up: our work, event pumping, time outside iterate(),
    // and the wait for the GPU/swapchain (vsync idle). A spike's colour shows
    // which part grew.
    constexpr gpu::Color kWorkColor{240, 150, 50, 255};
    constexpr gpu::Color kEventsColor{220, 90, 220, 255};
    constexpr gpu::Color kOutsideColor{80, 150, 255, 255};
    constexpr gpu::Color kWaitColor{80, 220, 100, 255};
    batch.drawRect(gpu::Layer::Ui, atlas, {4.0f, baseY - kGraphH}, {graphW, kGraphH}, {0, 0, 0, 140});
    for (std::size_t i = 0; i < frameTimings_.size(); ++i) {
        const FrameTiming& f = frameTimings_[(frameTimeHead_ + i) % frameTimings_.size()];
        const float x = 4.0f + static_cast<float>(i);
        float y = baseY;
        const auto segment = [&](float segMs, gpu::Color c) {
            const float top = std::max(y - segMs * kPxPerMs, baseY - kGraphH);
            if (top < y) batch.drawRect(gpu::Layer::Ui, atlas, {x, top}, {1.0f, y - top}, c);
            y = top;
        };
        segment(f.work, kWorkColor);
        segment(f.events, kEventsColor);
        segment(f.outside, kOutsideColor);
        segment(f.wait, kWaitColor);
    }
    // 60 fps reference line, plus the display's refresh interval when faster.
    batch.drawRect(gpu::Layer::Ui, atlas, {4.0f, std::round(baseY - kTargetMs * kPxPerMs)}, {graphW, 1.0f},
                   {255, 255, 255, 120});
    if (refreshMs_ < static_cast<double>(kTargetMs) - 0.5)
        batch.drawRect(gpu::Layer::Ui, atlas,
                       {4.0f, std::round(baseY - static_cast<float>(refreshMs_) * kPxPerMs)}, {graphW, 1.0f},
                       {255, 255, 255, 50});
    {
        float lx = 4.0f;
        const float ly = baseY - kGraphH + 2.0f;
        for (const auto& [label, color] : {std::pair{std::string_view{"WORK"}, kWorkColor},
                                           std::pair{std::string_view{"EVENTS"}, kEventsColor},
                                           std::pair{std::string_view{"OUTSIDE"}, kOutsideColor},
                                           std::pair{std::string_view{"WAIT"}, kWaitColor}}) {
            ui::drawText(batch, atlas, label, {lx + 2.0f, ly}, color);
            lx += ui::textWidth(label) + 8.0f;
        }
    }

    // Net stats.
    const netclient::NetStats& ns = net_->stats();
    std::array<char, 96> buf{};
    const auto line = [&](float y, std::format_to_n_result<char*> res) {
        const std::string_view text{buf.data(), static_cast<std::size_t>(std::min<std::ptrdiff_t>(res.size, 96))};
        ui::drawText(batch, atlas, text, {4.0f, y}, {200, 230, 200, 255});
    };
    const float y0 = baseY - 70.0f - 34.0f;
    // Pacing: how long before the target vblank the frame starts, how much of
    // that was still left when it was presented, and how often it missed.
    if (targetVblankNs_ != 0)
        line(y0 - 16.0f, std::format_to_n(buf.data(), buf.size(), "PACE LEAD {:.1f}MS  SLACK {:.1f}MS  MISS {:.0f}%",
                                          static_cast<double>(paceLeadNs_) / 1e6, paceSlackMs_,
                                          paceMissRate_ * 100.0));
    // Frame stats (the window title shows them too, except on macOS: titleStats_).
    line(y0 - 8.0f, std::format_to_n(buf.data(), buf.size(), "FPS {}  AVG {:.2f}MS  WORST {:.2f}MS  CPU {:.2f}MS",
                                     shownStats_.fps, shownStats_.avgMs, shownStats_.worstMs, shownStats_.cpuMs));
    line(y0, std::format_to_n(buf.data(), buf.size(), "RTT {:.0f}MS  LOSS {:.1f}%  SNAP {:.0f}/S", ns.rttMs,
                              ns.lossPct, ns.snapshotsPerSec));
    line(y0 + 8.0f, std::format_to_n(buf.data(), buf.size(), "INTERP {:.1f}T  SLACK {:.1f}T  RATE {:.3f}",
                                     ns.interpDelayTicks, ns.inputSlack, ns.clockRate));
    line(y0 + 16.0f, std::format_to_n(buf.data(), buf.size(), "CORRECTIONS {:.1f}/S  MAX {:.1f}PX  TOTAL {}",
                                      ns.correctionsPerSec, ns.maxCorrectionPx, net_->totalCorrections()));
}

void App::setFullscreen(bool on) {
    if (!SDL_SetWindowFullscreen(gpu_.window(), on)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "SDL_SetWindowFullscreen: %s", SDL_GetError());
        return;
    }
    menu_.setFullscreen(on);
}

void App::applyPendingVsync() {
    if (!vsyncDirty_) return;
    vsyncDirty_ = false;
    gpu_.setVsync(menu_.vsync());
}

SDL_AppResult App::pumpEvents() {
    // Our own loop (main.cpp), so this is the only pump per frame and events are
    // handled right here, after the frame wait, rather than a frame later.
    const std::uint64_t pumpStart = SDL_GetPerformanceCounter();
    SDL_PumpEvents();
    pumpTicks_ = SDL_GetPerformanceCounter() - pumpStart;
    SDL_Event event;
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0)
        if (const SDL_AppResult r = handleEvent(event); r != SDL_APP_CONTINUE) return r;
    return SDL_APP_CONTINUE;
}

void App::submitFrame() {
    renderer_.render();
    presentedNs_ = SDL_GetTicksNS();
    applyPendingVsync();
}

void App::paceFrame() noexcept {
    const std::uint64_t prevTarget = targetVblankNs_; // set for the previous frame
    paceRequestedNs_ = 0;
    targetVblankNs_ = 0;
    paceLeadNs_ = 0;
    const std::uint64_t now = SDL_GetTicksNS();
    const std::uint64_t capPeriod =
        fpsCap_ > 0 ? std::uint64_t{1'000'000'000} / static_cast<std::uint64_t>(fpsCap_) : 0;
    // What the previous frame did after presenting (stats, the window title once
    // a second): it delays this frame's start, so the lead has to cover it too.
    if (presentedNs_ != 0 && now > presentedNs_) {
        const std::uint64_t tail = now - presentedNs_;
        frameTailNs_ = tail > frameTailNs_
                           ? tail
                           : frameTailNs_ - static_cast<std::uint64_t>(
                                                kFrameCostGain * static_cast<double>(frameTailNs_ - tail));
    }

    // Vblank pacing (macOS 14+): one frame per refresh (or per n-th, under a lower
    // cap), started just late enough that its present lands shortly before the
    // vblank it is meant for. The display never shows more than one frame per
    // refresh, so rendering faster only adds queued frames and makes nextDrawable
    // block at random points; presenting *just* before the vblank instead gives
    // both an even cadence and the lowest latency, with vsync on or off.
    gpu::DisplayTiming dt;
    if (vblankPace_ && displayLink_.timing(now, dt) && dt.vblankNs > dt.periodNs)
        vblank_.sample(dt.vblankNs, dt.periodNs);
    if (vblank_.valid()) {
        nextFrameNs_ = 0;
        const auto refresh = static_cast<std::uint64_t>(vblank_.periodNs());
        const std::uint64_t n = capPeriod > refresh ? (capPeriod + refresh / 2) / refresh : 1;
        const std::uint64_t interval = n * refresh;
        paceLeadNs_ = gpu::paceLead(frameCostNs_ + frameTailNs_, interval);
        // Stuck behind the vblank (see gpu::Rephaser): aim a refresh further out for
        // one frame, so the queued picture gets its refresh and the acquire stops
        // blocking.
        std::uint64_t from = prevTarget;
        if (rephaser_.takeSkip() && from != 0) {
            from += interval;
            if (debugLog_)
                SDL_Log("debug: pacing skipped a refresh to re-phase (present was %.2f ms late)",
                        -paceSlackMs_);
        }
        const gpu::PacePlan plan = gpu::planFrame(vblank_, now, from, interval, paceLeadNs_);
        if (plan.wakeNs > now) {
            paceRequestedNs_ = plan.wakeNs - now;
            SDL_DelayPrecise(paceRequestedNs_);
        }
        targetVblankNs_ = plan.targetNs;
        if (debugLog_ && prevTarget == 0)
            SDL_Log("debug: vblank pacing: refresh %.2f ms, a frame every %u refresh(es)",
                    static_cast<double>(refresh) / 1e6, static_cast<unsigned>(n));
        return;
    }

    rephaser_.reset();
    // One limiter at a time: with vsync on, a cap at or above the display's refresh
    // would only fight the vsync wait (drifting in and out of phase), so vsync rules.
    if (capPeriod == 0 || (gpu_.vsync() && 1000.0 / fpsCap_ <= refreshMs_ + 0.1)) {
        nextFrameNs_ = 0;
        return;
    }
    // Fixed schedule (no drift), but a frame more than one period late restarts it
    // instead of rushing the following frames to catch up.
    if (nextFrameNs_ == 0 || now > nextFrameNs_ + capPeriod) nextFrameNs_ = now;
    else if (now < nextFrameNs_) {
        paceRequestedNs_ = nextFrameNs_ - now;
        SDL_DelayPrecise(paceRequestedNs_);
    }
    nextFrameNs_ += capPeriod;
}

void App::recordFrame(double frameSeconds, std::uint64_t t0, std::uint64_t t1, std::uint64_t t2, std::uint64_t t3) {
    const auto ms = [this](std::uint64_t a, std::uint64_t b) {
        return static_cast<float>(static_cast<double>(b - a) * 1000.0 / perfFreq_);
    };
    FrameTiming& f = frameTimings_[frameTimeHead_];
    f.outside = prevFrameEnd_ != 0 && t0 >= prevFrameEnd_ ? ms(prevFrameEnd_, t0) : 0.0f;
    f.wait = ms(t0, t1);
    f.pace = pacedAt_ >= t0 && pacedAt_ <= t1 ? ms(t0, pacedAt_) : 0.0f;
    f.events = ms(t1, t2);
    f.pump = static_cast<float>(static_cast<double>(pumpTicks_) * 1000.0 / perfFreq_);
    f.work = ms(t2, t3);
    prevFrameEnd_ = t3;
    frameTimeHead_ = (frameTimeHead_ + 1) % frameTimings_.size();

    // What this frame cost from the pacing wake to the present, which is what the
    // next frame's lead has to cover. It rises at once (a frame that ran long
    // means the next one needs more room) and decays slowly, so the schedule
    // doesn't swing around a single spike. The acquire's share is capped
    // (kAcquireBudgetNs): a block on a full drawable queue is not a cost waking up
    // earlier can pay, and feeding it in here used to pin the lead at its maximum.
    if (pacedAt_ >= t0 && t1 >= pacedAt_ && t3 > t1) {
        const auto ns = [this](std::uint64_t a, std::uint64_t b) {
            return static_cast<std::uint64_t>(static_cast<double>(b - a) * 1e9 / perfFreq_);
        };
        const std::uint64_t costNs = std::min(ns(pacedAt_, t1), kAcquireBudgetNs) + ns(t1, t3);
        frameCostNs_ = costNs > frameCostNs_
                           ? costNs
                           : frameCostNs_ - static_cast<std::uint64_t>(
                                                kFrameCostGain * static_cast<double>(frameCostNs_ - costNs));
    }
    // How close the present landed to the vblank it was aimed at. Negative means
    // it missed and the picture waits a whole refresh.
    if (targetVblankNs_ != 0 && presentedNs_ != 0) {
        const double slackMs =
            (static_cast<double>(targetVblankNs_) - static_cast<double>(presentedNs_)) / 1e6;
        paceSlackMs_ += kPaceStatGain * (slackMs - paceSlackMs_);
        paceMissRate_ += kPaceStatGain * ((slackMs < 0.0 ? 1.0 : 0.0) - paceMissRate_);
        // The start of each miss run, with where the frame's time went. One line per
        // episode rather than per frame: a dropped frame every few seconds shows up
        // on the Metal HUD but stays well under the slow-frame threshold below.
        const bool missed = slackMs < 0.0;
        if (debugLog_ && missed && !prevMissed_)
            SDL_Log("debug: missed the vblank by %.1f ms: wait %.1f (cap %.1f, acquire %.1f) "
                    "events %.1f (pump %.1f) work %.1f outside %.1f",
                    -slackMs, static_cast<double>(f.wait), static_cast<double>(f.pace),
                    static_cast<double>(f.wait - f.pace), static_cast<double>(f.events),
                    static_cast<double>(f.pump), static_cast<double>(f.work),
                    static_cast<double>(f.outside));
        prevMissed_ = missed;
        rephaser_.present(missed);
    }

    // A frame that took over 1.5 refreshes missed at least one; a 2 ms event pump is
    // logged even when the frame still made it (it eats into the budget).
    const double budgetMs = fpsCap_ > 0 ? std::max(refreshMs_, 1000.0 / fpsCap_) : refreshMs_;
    if (debugLog_ && (f.total() > 1.5f * static_cast<float>(budgetMs) || f.events > 2.0f))
        SDL_Log("debug: slow frame %.1f ms (budget %.1f): wait %.1f (cap %.1f of %.1f requested, acquire %.1f) events %.1f (pump %.1f) work %.1f outside %.1f",
                static_cast<double>(f.total()), budgetMs, static_cast<double>(f.wait),
                static_cast<double>(f.pace), static_cast<double>(paceRequestedNs_) / 1e6,
                static_cast<double>(f.wait - f.pace), static_cast<double>(f.events),
                static_cast<double>(f.pump), static_cast<double>(f.work),
                static_cast<double>(f.outside));
    updateFrameStats(frameSeconds, static_cast<double>(f.work) / 1000.0);
}

void App::updateFrameStats(double frameSeconds, double cpuSeconds) {

    ++statsFrames_;
    statsTimer_ += frameSeconds;
    statsCpu_ += cpuSeconds;
    statsWorstFrame_ = std::max(statsWorstFrame_, frameSeconds);
    if (statsTimer_ < 1.0) return;

    shownStats_ = {statsFrames_, 1000.0 * statsTimer_ / statsFrames_, 1000.0 * statsWorstFrame_,
                   1000.0 * statsCpu_ / statsFrames_};
    if (titleStats_) {
        std::array<char, 192> title{};
        const int n = std::snprintf(title.data(), title.size(),
                      "TD Shooter | %u fps | avg %.2f ms | worst %.2f ms | cpu %.2f ms | %u sprites | vsync %s | cap %d",
                      shownStats_.fps, shownStats_.avgMs, shownStats_.worstMs, shownStats_.cpuMs,
                      renderer_.batch().count(), gpu_.vsync() ? "on" : "off", fpsCap_);
        if (online_ && net_ && n > 0 && static_cast<std::size_t>(n) < title.size())
            std::snprintf(title.data() + n, title.size() - static_cast<std::size_t>(n), " | ping %.0f ms",
                          static_cast<double>(net_->stats().rttMs));
        SDL_SetWindowTitle(gpu_.window(), title.data());
    }
    if (debugLog_ && targetVblankNs_ != 0)
        SDL_Log("debug: pacing %u fps, refresh %.2f ms, lead %.2f ms, present %.2f ms before the vblank, missed %.1f%%",
                statsFrames_, vblank_.periodNs() / 1e6, static_cast<double>(paceLeadNs_) / 1e6, paceSlackMs_,
                paceMissRate_ * 100.0);

    statsTimer_ = 0.0;
    if (const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(gpu_.window()));
        dm != nullptr && dm->refresh_rate > 0.0f)
        refreshMs_ = 1000.0 / static_cast<double>(dm->refresh_rate);
    statsCpu_ = 0.0;
    statsFrames_ = 0;
    statsWorstFrame_ = 0.0;
}

} // namespace td

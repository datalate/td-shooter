#pragma once

// Wire protocol between td_server and clients. Every message starts with a
// MsgType byte. Encoders write into a caller-owned, reused byte vector; decoders
// fill caller-owned structs (vectors inside keep their capacity), so steady-state
// traffic does not allocate. Decoders never trust input: malformed packets
// return false and must be dropped.

#include "core/events.hpp"
#include "core/input.hpp"
#include "core/player.hpp"
#include "core/world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace td::net {

inline constexpr std::uint32_t kProtocolMagic = 0x48534454u; // "TDSH"
inline constexpr std::uint16_t kProtocolVersion = 12; // v12: co-op ready flag, Ready arg (v11: stowed weapon cooldowns)
inline constexpr std::uint16_t kDefaultPort = 25015;
inline constexpr std::size_t kMaxNameLen = 16;
inline constexpr std::size_t kMaxMapNameLen = 64;
inline constexpr std::size_t kMaxInputsPerPacket = 8; // redundancy against loss
inline constexpr std::size_t kMaxSnapshotEvents = 255;

enum class MsgType : std::uint8_t {
    Hello = 1,    // C->S reliable
    Welcome,      // S->C reliable
    Reject,       // S->C reliable, followed by a disconnect
    PlayerJoined, // S->C reliable (also sent for every existing player on join)
    PlayerLeft,   // S->C reliable
    Request,      // C->S reliable
    Input,        // C->S unreliable
    Snapshot,     // S->C unreliable
};

// Fixed-size, NUL-padded name (no allocation).
struct Name {
    std::array<char, kMaxNameLen> chars{};
    std::uint8_t len = 0;
    std::string_view view() const noexcept { return {chars.data(), len}; }
    void set(std::string_view s) noexcept;
};

struct Hello {
    std::uint16_t version = kProtocolVersion;
    Name name;
};

struct Welcome {
    std::uint8_t slot = 0;
    std::uint32_t serverTick = 0;
    std::uint64_t matchSeed = 0;
    MatchRules rules;
    std::uint64_t mapHash = 0;
    std::array<char, kMaxMapNameLen> mapName{};
    std::uint8_t mapNameLen = 0;
    std::uint8_t snapshotInterval = 1; // ticks between snapshots
    std::string_view mapNameView() const noexcept { return {mapName.data(), mapNameLen}; }
};

enum class RejectReason : std::uint8_t { ServerFull, VersionMismatch, BadHello };
struct Reject {
    RejectReason reason = RejectReason::BadHello;
};
std::string_view rejectReasonText(RejectReason r) noexcept;

struct PlayerJoined {
    std::uint8_t slot = 0;
    Name name;
};

struct PlayerLeft {
    std::uint8_t slot = 0;
};

// Pause/Resume/God: single player (Waves or Mission, one local client) only.
// Restart: single player, or anyone in a mission that failed or was completed.
// Buy/Sell (arg = ShopItem) and Ready (arg = 1 ready, 0 not): Mission mode, Shop
// phase. The stage starts when every player is ready.
enum class RequestKind : std::uint8_t { Pause, Resume, Restart, Buy, Ready, God, Sell };
struct Request {
    RequestKind kind = RequestKind::Pause;
    std::uint8_t arg = 0;
};

// The client's inputs for ticks firstTick .. firstTick+count-1 (the newest last).
struct InputMsg {
    std::uint32_t ackSnapshotTick = 0; // newest snapshot received (event redundancy)
    std::uint32_t viewTick = 0;        // tick the client was rendering remote entities at (lag compensation)
    std::uint32_t firstTick = 0;
    std::uint8_t count = 0;
    std::array<PlayerInput, kMaxInputsPerPacket> inputs{};
};

// Rounds input fields to exactly what survives the wire. The client applies this
// before predicting, so prediction and server simulate bit-identical inputs.
void quantizeInput(PlayerInput& in) noexcept;

// ---- Snapshot ---------------------------------------------------------------

// SnapshotFlags
inline constexpr std::uint8_t kSnapPaused = 1u << 0;
inline constexpr std::uint8_t kSnapGameOver = 1u << 1; // Waves/Mission: everyone is dead

// NetPlayerFlags
inline constexpr std::uint8_t kPlayerAlive = 1u << 0;
inline constexpr std::uint8_t kPlayerProtected = 1u << 1; // spawn protection
inline constexpr std::uint8_t kPlayerReloading = 1u << 2;
inline constexpr std::uint8_t kPlayerHurt = 1u << 3; // just took damage (flash)
inline constexpr std::uint8_t kPlayerReady = 1u << 4; // mission shop: ready for the next stage

// Remote player, quantized for rendering and the scoreboard.
struct NetPlayer {
    std::uint8_t slot = 0;
    std::uint32_t generation = 0;
    std::uint8_t flags = 0;
    WeaponType weapon = WeaponType::AssaultRifle;
    Vec2 pos;
    float aim = 0.0f;
    std::int16_t hp = 0;
    std::uint16_t kills = 0;
    std::uint16_t deaths = 0;
    std::uint16_t respawnTicks = 0;
};

// NetEnemyFlags
inline constexpr std::uint8_t kEnemySeesTarget = 1u << 0;
inline constexpr std::uint8_t kEnemyNoticing = 1u << 1;
inline constexpr std::uint8_t kEnemyFlash = 1u << 2;

struct NetEnemy {
    std::uint16_t index = 0;
    std::uint32_t generation = 0;
    EnemyType type = EnemyType::Grunt;
    AiState state = AiState::Idle;
    std::uint8_t flags = 0;
    Vec2 pos;
    float aim = 0.0f;
    float awareness = 0.0f;
    std::uint16_t stateTicks = 0;
    std::int16_t hp = 0;
};

struct NetProjectile {
    std::uint16_t id = 0;
    Team team = Team::Player;
    std::uint8_t ownerSlot = 0;
    Vec2 pos;
    Vec2 origin;
    float angle = 0.0f;
};

struct SnapEvent {
    Tick tick = 0;
    Event event;
};

struct Snapshot {
    std::uint32_t tick = 0;         // world tick after the step (the local player is the result of input tick-1)
    std::uint32_t ackInputTick = 0; // newest input tick the server has received from this client
    std::int8_t inputSlack = 0;     // newest received input tick - tick (negative: inputs arrive late)
    std::uint8_t flags = 0;         // SnapshotFlags
    MatchPhase phase = MatchPhase::Playing;
    std::uint32_t phaseTicks = 0;
    std::uint16_t wave = 0;
    std::uint16_t enemiesRemaining = 0; // alive + pending spawn
    std::uint8_t stage = 0;             // Mission: current stage index
    std::uint64_t pickupMask = 0;       // World::pickupMask(): bit i = map pickup i is available
    bool hasLocal = false;
    Player local; // full precision: exact reconciliation
    std::vector<NetPlayer> players; // every active player, including the local one
    std::vector<NetEnemy> enemies;
    std::vector<NetProjectile> projectiles;
    std::vector<SnapEvent> events; // oldest first

    void clear() noexcept;
};

// ---- Encode / decode -------------------------------------------------------

// Returns false for an empty packet.
bool peekType(std::span<const std::byte> data, MsgType& out) noexcept;

void encode(const Hello& m, std::vector<std::byte>& out);
void encode(const Welcome& m, std::vector<std::byte>& out);
void encode(const Reject& m, std::vector<std::byte>& out);
void encode(const PlayerJoined& m, std::vector<std::byte>& out);
void encode(const PlayerLeft& m, std::vector<std::byte>& out);
void encode(const Request& m, std::vector<std::byte>& out);
void encode(const InputMsg& m, std::vector<std::byte>& out);
void encode(const Snapshot& m, std::vector<std::byte>& out);

bool decode(std::span<const std::byte> data, Hello& out) noexcept;
bool decode(std::span<const std::byte> data, Welcome& out) noexcept;
bool decode(std::span<const std::byte> data, Reject& out) noexcept;
bool decode(std::span<const std::byte> data, PlayerJoined& out) noexcept;
bool decode(std::span<const std::byte> data, PlayerLeft& out) noexcept;
bool decode(std::span<const std::byte> data, Request& out) noexcept;
bool decode(std::span<const std::byte> data, InputMsg& out) noexcept;
// Not noexcept: may grow the vectors the first few times.
bool decode(std::span<const std::byte> data, Snapshot& out);

// Snapshot building helpers (server side) and the inverse.
NetPlayer toNet(const Player& p) noexcept;
NetEnemy toNet(const Enemy& e) noexcept;
NetProjectile toNet(const Projectile& p) noexcept;

} // namespace td::net

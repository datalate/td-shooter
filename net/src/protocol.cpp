#include "net/protocol.hpp"

#include "net/serialize.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace td::net {

namespace {

constexpr std::uint16_t kNoIndex = 0xffff;

template <typename E>
bool enumInRange(std::uint8_t v, E count) noexcept {
    return v < static_cast<std::uint8_t>(count);
}

std::int16_t clampI16(std::int64_t v) noexcept {
    return static_cast<std::int16_t>(std::clamp<std::int64_t>(v, std::numeric_limits<std::int16_t>::min(),
                                                             std::numeric_limits<std::int16_t>::max()));
}
std::uint16_t clampU16(std::uint64_t v) noexcept {
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(v, 0xffff));
}

std::int16_t quantizeDir(float v) noexcept {
    return static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
}
float dequantizeDir(std::int16_t q) noexcept { return static_cast<float>(q) / 32767.0f; }

void writePos(ByteWriter& w, Vec2 p) {
    w.u16(quantizePos(p.x));
    w.u16(quantizePos(p.y));
}
Vec2 readPos(ByteReader& r) noexcept {
    const float x = dequantizePos(r.u16());
    return {x, dequantizePos(r.u16())};
}

void writeName(ByteWriter& w, const Name& n) { w.str(n.view(), kMaxNameLen); }
void readName(ByteReader& r, Name& n) noexcept {
    // Through set(): a modified client can put anything on the wire (terminal
    // escape codes would end up in the server log).
    std::array<char, kMaxNameLen> raw{};
    const std::size_t len = r.str(raw);
    n.set({raw.data(), len});
}

bool finish(MsgType expected, ByteReader& r, std::uint8_t type) noexcept {
    return r.ok() && r.atEnd() && type == static_cast<std::uint8_t>(expected);
}

// Full-precision player (the receiving client's own; exact reconciliation).
void writePlayerFull(ByteWriter& w, const Player& p) {
    w.u32(p.id.index);
    w.u32(p.id.generation);
    w.vec2(p.pos);
    w.vec2(p.prevPos);
    w.vec2(p.vel);
    w.f32(p.aim);
    w.u8(static_cast<std::uint8_t>((p.active ? 1u : 0u) | (p.alive ? 2u : 0u) | (p.god ? 4u : 0u)));
    w.i32(p.hp);
    for (const std::int32_t a : p.ammo) w.i32(a);
    w.u8(static_cast<std::uint8_t>(p.weapon));
    w.u8(static_cast<std::uint8_t>((p.reloadEmpty ? 1u : 0u) | (p.triggerReleased ? 2u : 0u) |
                                   (p.meleeReleased ? 4u : 0u)));
    w.u16(p.fireCooldown);
    for (const std::uint16_t c : p.stowedCooldown) w.u16(c);
    w.u8(p.unpumpedMask);
    w.u16(p.meleeCooldown);
    w.u16(p.switchTicks);
    w.u16(p.reloadTicks);
    w.u16(p.reloadTotal);
    w.u16(p.ticksSinceShot);
    w.f32(p.bloom);
    w.u16(p.invulnTicks);
    w.u16(p.spawnProtectTicks);
    w.u16(p.respawnTicks);
    w.u32(p.kills);
    w.u32(p.deaths);
    w.i32(p.money);
    w.i32(p.maxHp);
    w.u8(p.hpUpgrades);
    w.i32(p.armor);
    w.u8(p.ownedMask);
    for (const std::int32_t a : p.reserve) w.i32(a);
}

void readPlayerFull(ByteReader& r, Player& p) noexcept {
    p.id.index = r.u32();
    p.id.generation = r.u32();
    p.pos = r.vec2();
    p.prevPos = r.vec2();
    p.vel = r.vec2();
    p.aim = r.f32();
    const std::uint8_t flags = r.u8();
    p.active = (flags & 1u) != 0;
    p.alive = (flags & 2u) != 0;
    p.god = (flags & 4u) != 0;
    p.hp = r.i32();
    for (std::int32_t& a : p.ammo) a = r.i32();
    const std::uint8_t weapon = r.u8();
    if (!enumInRange(weapon, WeaponType::Count)) r.invalidate();
    p.weapon = static_cast<WeaponType>(weapon);
    const std::uint8_t weaponFlags = r.u8();
    p.reloadEmpty = (weaponFlags & 1u) != 0;
    p.triggerReleased = (weaponFlags & 2u) != 0;
    p.meleeReleased = (weaponFlags & 4u) != 0;
    p.fireCooldown = r.u16();
    for (std::uint16_t& c : p.stowedCooldown) c = r.u16();
    p.unpumpedMask = r.u8();
    p.meleeCooldown = r.u16();
    p.switchTicks = r.u16();
    p.reloadTicks = r.u16();
    p.reloadTotal = r.u16();
    p.ticksSinceShot = r.u16();
    p.bloom = r.f32();
    p.invulnTicks = r.u16();
    p.spawnProtectTicks = r.u16();
    p.respawnTicks = r.u16();
    p.kills = r.u32();
    p.deaths = r.u32();
    p.money = r.i32();
    p.maxHp = r.i32();
    p.hpUpgrades = r.u8();
    p.armor = r.i32();
    p.ownedMask = r.u8();
    for (std::int32_t& a : p.reserve) a = r.i32();
    if (p.id.index >= World::kMaxPlayers) r.invalidate();
}

void writeRules(ByteWriter& w, const MatchRules& m) {
    w.u8(static_cast<std::uint8_t>(m.mode));
    w.u16(m.fragLimit);
    w.u32(m.timeLimitTicks);
    w.u16(m.respawnTicks);
    w.u16(m.spawnProtectTicks);
    w.u16(m.intermissionTicks);
}

void readRules(ByteReader& r, MatchRules& m) noexcept {
    const std::uint8_t mode = r.u8();
    if (mode > static_cast<std::uint8_t>(GameMode::Mission)) r.invalidate();
    m.mode = static_cast<GameMode>(mode);
    m.fragLimit = r.u16();
    m.timeLimitTicks = r.u32();
    m.respawnTicks = r.u16();
    m.spawnProtectTicks = r.u16();
    m.intermissionTicks = r.u16();
}

} // namespace

void Name::set(std::string_view s) noexcept {
    chars.fill('\0');
    len = 0;
    for (char c : s) {
        if (len == kMaxNameLen) break;
        // Printable ASCII only: names end up in the bitmap-font HUD.
        if (c < 0x20 || c > 0x7e) continue;
        chars[len++] = c;
    }
}

std::string_view rejectReasonText(RejectReason r) noexcept {
    switch (r) {
    case RejectReason::ServerFull: return "server is full";
    case RejectReason::VersionMismatch: return "version mismatch";
    case RejectReason::BadHello: return "bad handshake";
    }
    return "rejected";
}

void quantizeInput(PlayerInput& in) noexcept {
    in.moveX = dequantizeAxis(quantizeAxis(in.moveX));
    in.moveY = dequantizeAxis(quantizeAxis(in.moveY));
    in.aimAngle = dequantizeAngle(quantizeAngle(in.aimAngle));
    in.buttons &= static_cast<std::uint8_t>(InputButton::Fire) | static_cast<std::uint8_t>(InputButton::Reload) |
                  static_cast<std::uint8_t>(InputButton::Walk) | static_cast<std::uint8_t>(InputButton::Melee);
    if (in.weapon >= kWeaponCount) in.weapon = 0;
}

void Snapshot::clear() noexcept {
    tick = 0;
    ackInputTick = 0;
    inputSlack = 0;
    flags = 0;
    phase = MatchPhase::Playing;
    phaseTicks = 0;
    wave = 0;
    enemiesRemaining = 0;
    stage = 0;
    pickupMask = 0;
    hasLocal = false;
    local = {};
    players.clear();
    enemies.clear();
    projectiles.clear();
    events.clear();
}

bool peekType(std::span<const std::byte> data, MsgType& out) noexcept {
    if (data.empty()) return false;
    out = static_cast<MsgType>(data[0]);
    return true;
}

// ---- Small messages --------------------------------------------------------

void encode(const Hello& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Hello));
    w.u32(kProtocolMagic);
    w.u16(m.version);
    writeName(w, m.name);
}

bool decode(std::span<const std::byte> data, Hello& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    if (r.u32() != kProtocolMagic) return false;
    out.version = r.u16();
    readName(r, out.name);
    return finish(MsgType::Hello, r, type);
}

void encode(const Welcome& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Welcome));
    w.u8(m.slot);
    w.u32(m.serverTick);
    w.u64(m.matchSeed);
    writeRules(w, m.rules);
    w.u64(m.mapHash);
    w.str(m.mapNameView(), kMaxMapNameLen);
    w.u8(m.snapshotInterval);
}

bool decode(std::span<const std::byte> data, Welcome& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    out.slot = r.u8();
    out.serverTick = r.u32();
    out.matchSeed = r.u64();
    readRules(r, out.rules);
    out.mapHash = r.u64();
    out.mapName.fill('\0');
    out.mapNameLen = static_cast<std::uint8_t>(r.str(out.mapName));
    out.snapshotInterval = r.u8();
    if (out.slot >= World::kMaxPlayers || out.snapshotInterval == 0) r.invalidate();
    return finish(MsgType::Welcome, r, type);
}

void encode(const Reject& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Reject));
    w.u8(static_cast<std::uint8_t>(m.reason));
}

bool decode(std::span<const std::byte> data, Reject& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    const std::uint8_t reason = r.u8();
    if (reason > static_cast<std::uint8_t>(RejectReason::BadHello)) r.invalidate();
    out.reason = static_cast<RejectReason>(reason);
    return finish(MsgType::Reject, r, type);
}

void encode(const PlayerJoined& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::PlayerJoined));
    w.u8(m.slot);
    writeName(w, m.name);
}

bool decode(std::span<const std::byte> data, PlayerJoined& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    out.slot = r.u8();
    readName(r, out.name);
    if (out.slot >= World::kMaxPlayers) r.invalidate();
    return finish(MsgType::PlayerJoined, r, type);
}

void encode(const PlayerLeft& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::PlayerLeft));
    w.u8(m.slot);
}

bool decode(std::span<const std::byte> data, PlayerLeft& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    out.slot = r.u8();
    if (out.slot >= World::kMaxPlayers) r.invalidate();
    return finish(MsgType::PlayerLeft, r, type);
}

void encode(const Request& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Request));
    w.u8(static_cast<std::uint8_t>(m.kind));
    w.u8(m.arg);
}

bool decode(std::span<const std::byte> data, Request& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    const std::uint8_t kind = r.u8();
    if (kind > static_cast<std::uint8_t>(RequestKind::Sell)) r.invalidate();
    out.kind = static_cast<RequestKind>(kind);
    out.arg = r.u8();
    return finish(MsgType::Request, r, type);
}

// ---- Input -----------------------------------------------------------------

void encode(const InputMsg& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Input));
    w.u32(m.ackSnapshotTick);
    w.u32(m.viewTick);
    w.u32(m.firstTick);
    const std::uint8_t n = std::min<std::uint8_t>(m.count, kMaxInputsPerPacket);
    w.u8(n);
    for (std::uint8_t i = 0; i < n; ++i) {
        const PlayerInput& in = m.inputs[i];
        w.i8(quantizeAxis(in.moveX));
        w.i8(quantizeAxis(in.moveY));
        w.u16(quantizeAngle(in.aimAngle));
        w.u8(in.buttons);
        w.u8(in.weapon);
    }
}

bool decode(std::span<const std::byte> data, InputMsg& out) noexcept {
    ByteReader r(data);
    const std::uint8_t type = r.u8();
    out.ackSnapshotTick = r.u32();
    out.viewTick = r.u32();
    out.firstTick = r.u32();
    out.count = r.u8();
    if (out.count > kMaxInputsPerPacket) return false;
    for (std::uint8_t i = 0; i < out.count; ++i) {
        PlayerInput& in = out.inputs[i];
        in.tick = out.firstTick + i;
        in.moveX = dequantizeAxis(r.i8());
        in.moveY = dequantizeAxis(r.i8());
        in.aimAngle = dequantizeAngle(r.u16());
        in.buttons = r.u8();
        in.weapon = r.u8();
        quantizeInput(in); // clamps -128 to -1, masks unknown buttons and weapons
    }
    return finish(MsgType::Input, r, type);
}

// ---- Snapshot ---------------------------------------------------------------

NetPlayer toNet(const Player& p) noexcept {
    NetPlayer n;
    n.slot = static_cast<std::uint8_t>(p.id.index);
    n.generation = p.id.generation;
    n.flags = static_cast<std::uint8_t>((p.alive ? kPlayerAlive : 0u) | (p.spawnProtectTicks > 0 ? kPlayerProtected : 0u) |
                                        (p.reloadTicks > 0 ? kPlayerReloading : 0u) |
                                        (p.invulnTicks > 0 ? kPlayerHurt : 0u) |
                                        (p.ready ? kPlayerReady : 0u));
    n.weapon = p.weapon;
    n.pos = p.pos;
    n.aim = p.aim;
    n.hp = clampI16(p.hp);
    n.kills = clampU16(p.kills);
    n.deaths = clampU16(p.deaths);
    n.respawnTicks = p.respawnTicks;
    return n;
}

NetEnemy toNet(const Enemy& e) noexcept {
    NetEnemy n;
    n.index = static_cast<std::uint16_t>(e.id.index);
    n.generation = e.id.generation;
    n.type = e.type;
    n.state = e.state;
    n.flags = static_cast<std::uint8_t>((e.seesTarget ? kEnemySeesTarget : 0u) | (e.noticing ? kEnemyNoticing : 0u) |
                                        (e.flashTicks > 0 ? kEnemyFlash : 0u));
    n.pos = e.pos;
    n.aim = e.aim;
    n.awareness = e.awareness;
    n.stateTicks = e.stateTicks;
    n.hp = clampI16(e.hp);
    return n;
}

NetProjectile toNet(const Projectile& p) noexcept {
    NetProjectile n;
    n.id = p.id;
    n.team = p.team;
    n.ownerSlot = p.ownerSlot;
    n.pos = p.pos;
    n.origin = p.origin;
    n.angle = std::atan2(p.vel.y, p.vel.x);
    return n;
}

void encode(const Snapshot& m, std::vector<std::byte>& out) {
    ByteWriter w(out);
    w.u8(static_cast<std::uint8_t>(MsgType::Snapshot));
    w.u32(m.tick);
    w.u32(m.ackInputTick);
    w.i8(m.inputSlack);
    w.u8(m.flags);
    w.u8(static_cast<std::uint8_t>(m.phase));
    w.u32(m.phaseTicks);
    w.u16(m.wave);
    w.u16(m.enemiesRemaining);
    w.u8(m.stage);
    w.u64(m.pickupMask);
    w.u8(m.hasLocal ? 1 : 0);
    if (m.hasLocal) writePlayerFull(w, m.local);

    const auto nPlayers = static_cast<std::uint8_t>(std::min(m.players.size(), World::kMaxPlayers));
    w.u8(nPlayers);
    for (std::size_t i = 0; i < nPlayers; ++i) {
        const NetPlayer& p = m.players[i];
        w.u8(p.slot);
        w.u32(p.generation);
        w.u8(p.flags);
        w.u8(static_cast<std::uint8_t>(p.weapon));
        writePos(w, p.pos);
        w.u16(quantizeAngle(p.aim));
        w.i16(p.hp);
        w.u16(p.kills);
        w.u16(p.deaths);
        w.u16(p.respawnTicks);
    }

    const auto nEnemies = static_cast<std::uint16_t>(std::min(m.enemies.size(), World::kMaxEnemies));
    w.u16(nEnemies);
    for (std::size_t i = 0; i < nEnemies; ++i) {
        const NetEnemy& e = m.enemies[i];
        w.u16(e.index);
        w.u32(e.generation);
        w.u8(static_cast<std::uint8_t>(e.type));
        w.u8(static_cast<std::uint8_t>(e.state));
        w.u8(e.flags);
        writePos(w, e.pos);
        w.u16(quantizeAngle(e.aim));
        w.u8(quantizeUnit(e.awareness));
        w.u16(e.stateTicks);
        w.i16(e.hp);
    }

    const auto nProjectiles = static_cast<std::uint16_t>(std::min(m.projectiles.size(), World::kMaxProjectiles));
    w.u16(nProjectiles);
    for (std::size_t i = 0; i < nProjectiles; ++i) {
        const NetProjectile& p = m.projectiles[i];
        w.u16(p.id);
        w.u8(static_cast<std::uint8_t>(p.team));
        w.u8(p.ownerSlot);
        writePos(w, p.pos);
        writePos(w, p.origin);
        w.u16(quantizeAngle(p.angle));
    }

    const auto nEvents = static_cast<std::uint8_t>(std::min(m.events.size(), kMaxSnapshotEvents));
    w.u8(nEvents);
    // Keep the newest if there are too many.
    for (std::size_t i = m.events.size() - nEvents; i < m.events.size(); ++i) {
        const SnapEvent& se = m.events[i];
        const Event& e = se.event;
        w.u16(clampU16(se.tick <= m.tick ? m.tick - se.tick : 0));
        w.u8(static_cast<std::uint8_t>(e.type));
        w.u8(static_cast<std::uint8_t>(e.team));
        w.u16(e.entity.valid() && e.entity.index < kNoIndex ? static_cast<std::uint16_t>(e.entity.index) : kNoIndex);
        w.u32(e.entity.generation);
        writePos(w, e.pos);
        w.i16(quantizeDir(e.dir.x));
        w.i16(quantizeDir(e.dir.y));
        w.i16(clampI16(e.value));
        w.u8(static_cast<std::uint8_t>(e.weapon));
        w.u8(e.source);
    }
}

bool decode(std::span<const std::byte> data, Snapshot& out) {
    ByteReader r(data);
    out.players.clear();
    out.enemies.clear();
    out.projectiles.clear();
    out.events.clear();

    const std::uint8_t type = r.u8();
    if (type != static_cast<std::uint8_t>(MsgType::Snapshot)) return false;
    out.tick = r.u32();
    out.ackInputTick = r.u32();
    out.inputSlack = r.i8();
    out.flags = r.u8();
    const std::uint8_t phase = r.u8();
    if (phase > static_cast<std::uint8_t>(MatchPhase::MissionComplete)) return false;
    out.phase = static_cast<MatchPhase>(phase);
    out.phaseTicks = r.u32();
    out.wave = r.u16();
    out.enemiesRemaining = r.u16();
    out.stage = r.u8();
    out.pickupMask = r.u64();
    out.hasLocal = r.u8() != 0;
    if (out.hasLocal) readPlayerFull(r, out.local);
    if (!r.ok()) return false;

    const std::uint8_t nPlayers = r.u8();
    if (nPlayers > World::kMaxPlayers) return false;
    for (std::uint8_t i = 0; i < nPlayers; ++i) {
        NetPlayer& p = out.players.emplace_back();
        p.slot = r.u8();
        p.generation = r.u32();
        p.flags = r.u8();
        const std::uint8_t weapon = r.u8();
        if (!enumInRange(weapon, WeaponType::Count) || p.slot >= World::kMaxPlayers) return false;
        p.weapon = static_cast<WeaponType>(weapon);
        p.pos = readPos(r);
        p.aim = dequantizeAngle(r.u16());
        p.hp = r.i16();
        p.kills = r.u16();
        p.deaths = r.u16();
        p.respawnTicks = r.u16();
    }

    const std::uint16_t nEnemies = r.u16();
    if (nEnemies > World::kMaxEnemies || static_cast<std::size_t>(nEnemies) * 18 > r.remaining()) return false;
    for (std::uint16_t i = 0; i < nEnemies; ++i) {
        NetEnemy& e = out.enemies.emplace_back();
        e.index = r.u16();
        e.generation = r.u32();
        const std::uint8_t et = r.u8();
        const std::uint8_t st = r.u8();
        if (!enumInRange(et, EnemyType::Count) || st > static_cast<std::uint8_t>(AiState::Chase) ||
            e.index >= World::kMaxEnemies)
            return false;
        e.type = static_cast<EnemyType>(et);
        e.state = static_cast<AiState>(st);
        e.flags = r.u8();
        e.pos = readPos(r);
        e.aim = dequantizeAngle(r.u16());
        e.awareness = dequantizeUnit(r.u8());
        e.stateTicks = r.u16();
        e.hp = r.i16();
    }

    const std::uint16_t nProjectiles = r.u16();
    if (nProjectiles > World::kMaxProjectiles || static_cast<std::size_t>(nProjectiles) * 14 > r.remaining())
        return false;
    for (std::uint16_t i = 0; i < nProjectiles; ++i) {
        NetProjectile& p = out.projectiles.emplace_back();
        p.id = r.u16();
        const std::uint8_t team = r.u8();
        if (team > static_cast<std::uint8_t>(Team::Enemy)) return false;
        p.team = static_cast<Team>(team);
        p.ownerSlot = r.u8();
        p.pos = readPos(r);
        p.origin = readPos(r);
        p.angle = dequantizeAngle(r.u16());
    }

    const std::uint8_t nEvents = r.u8();
    if (static_cast<std::size_t>(nEvents) * 22 > r.remaining()) return false;
    for (std::uint8_t i = 0; i < nEvents; ++i) {
        SnapEvent& se = out.events.emplace_back();
        const std::uint16_t age = r.u16();
        if (age > out.tick) return false;
        se.tick = out.tick - age;
        Event& e = se.event;
        const std::uint8_t et = r.u8();
        const std::uint8_t team = r.u8();
        if (et >= kEventTypeCount || team > static_cast<std::uint8_t>(Team::Enemy)) return false;
        e.type = static_cast<EventType>(et);
        e.team = static_cast<Team>(team);
        const std::uint16_t index = r.u16();
        e.entity.index = index == kNoIndex ? 0xffffffffu : index;
        e.entity.generation = r.u32();
        e.pos = readPos(r);
        const float dx = dequantizeDir(r.i16());
        e.dir = {dx, dequantizeDir(r.i16())};
        e.value = r.i16();
        const std::uint8_t weapon = r.u8();
        if (!enumInRange(weapon, WeaponType::Count)) return false;
        e.weapon = static_cast<WeaponType>(weapon);
        e.source = r.u8();
    }
    return r.ok() && r.atEnd();
}

} // namespace td::net

#include "core/mission.hpp"

#include "core/rng.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>

namespace td {

namespace {
constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

void hashU64(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        h ^= (v >> (i * 8)) & 0xffu;
        h *= kFnvPrime;
    }
}
void hashF(std::uint64_t& h, float f) noexcept { hashU64(h, std::bit_cast<std::uint32_t>(f)); }
} // namespace

std::array<std::uint32_t, kEnemyTypeCount> StageDef::roster() const noexcept {
    std::array<std::uint32_t, kEnemyTypeCount> r{};
    for (const EnemyPlacement& e : placed) ++r[static_cast<std::size_t>(e.type)];
    for (const RandomSpawn& s : random) r[static_cast<std::size_t>(s.type)] += s.count;
    return r;
}

std::uint32_t StageDef::enemyCount() const noexcept {
    std::uint32_t n = 0;
    for (const std::uint32_t c : roster()) n += c;
    return n;
}

namespace {
constexpr std::uint16_t kRandomPickupMinTiles = 8;      // path distance from the player spawn
constexpr std::uint16_t kRandomPickupFallbackTiles = 3; // small maps: accept closer after a while
constexpr int kRandomPickupSpacingTiles = 4;           // Chebyshev distance to any other pickup
constexpr int kRandomPickupAttempts = 512;
constexpr std::uint16_t kUnreached = 0xffff;
} // namespace

void placeRandomPickups(Tilemap& map, const StageDef& stage, std::uint64_t seed, std::size_t stageIndex) {
    if (stage.randomPickups.empty()) return;
    const int w = map.width();
    const int h = map.height();
    if (w <= 0 || h <= 0) return;
    const auto tiles = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);

    // BFS (4-neighbour) path distance from the player spawn.
    std::vector<std::uint16_t> dist(tiles, kUnreached);
    std::vector<std::uint32_t> queue;
    queue.reserve(tiles);
    const Vec2 spawn = map.spawnPoint();
    const int sx = static_cast<int>(spawn.x / kTileSize);
    const int sy = static_cast<int>(spawn.y / kTileSize);
    if (!map.inBounds(sx, sy) || map.solid(sx, sy)) return;
    dist[static_cast<std::size_t>(sy * w + sx)] = 0;
    queue.push_back(static_cast<std::uint32_t>(sy * w + sx));
    for (std::size_t head = 0; head < queue.size(); ++head) {
        const int idx = static_cast<int>(queue[head]);
        const int x = idx % w;
        const int y = idx / w;
        const std::uint16_t d = dist[static_cast<std::size_t>(idx)];
        constexpr int kDx[4] = {1, -1, 0, 0};
        constexpr int kDy[4] = {0, 0, 1, -1};
        for (int k = 0; k < 4; ++k) {
            const int nx = x + kDx[k];
            const int ny = y + kDy[k];
            if (!map.inBounds(nx, ny) || map.solid(nx, ny)) continue;
            const auto n = static_cast<std::size_t>(ny * w + nx);
            if (dist[n] != kUnreached) continue;
            dist[n] = static_cast<std::uint16_t>(d + 1);
            queue.push_back(static_cast<std::uint32_t>(n));
        }
    }

    // Own stream per (match, stage): independent of the World's RNG, so the
    // client can reproduce it without any sim state.
    Rng rng(mixBits(seed ^ 0x5049434b55505321ULL), mixBits(static_cast<std::uint64_t>(stageIndex) + 1u));
    const auto farFromPickups = [&](int tx, int ty) {
        for (const PickupSpawn& p : map.pickups()) {
            const int px = static_cast<int>(p.pos.x / kTileSize);
            const int py = static_cast<int>(p.pos.y / kTileSize);
            if (std::abs(px - tx) < kRandomPickupSpacingTiles && std::abs(py - ty) < kRandomPickupSpacingTiles)
                return false;
        }
        return true;
    };
    for (const RandomPickup& rp : stage.randomPickups) {
        for (std::uint16_t n = 0; n < rp.count && map.pickups().size() < kMaxPickups; ++n) {
            for (int attempt = 0; attempt < kRandomPickupAttempts; ++attempt) {
                const auto idx = static_cast<int>(rng.next() % static_cast<std::uint32_t>(tiles));
                const std::uint16_t d = dist[static_cast<std::size_t>(idx)];
                const std::uint16_t minDist =
                    attempt < kRandomPickupAttempts / 2 ? kRandomPickupMinTiles : kRandomPickupFallbackTiles;
                if (d == kUnreached || d < minDist) continue;
                const int tx = idx % w;
                const int ty = idx / w;
                if (!farFromPickups(tx, ty)) continue;
                map.addPickup({rp.type, {(static_cast<float>(tx) + 0.5f) * kTileSize, (static_cast<float>(ty) + 0.5f) * kTileSize}});
                break;
            }
        }
    }
}

std::uint64_t missionHash(const MissionDef& m) noexcept {
    std::uint64_t h = kFnvOffset;
    hashU64(h, static_cast<std::uint64_t>(m.startMoney));
    hashU64(h, static_cast<std::uint64_t>(m.startHp));
    hashU64(h, m.startOwned);
    for (const std::int32_t r : m.startReserve) hashU64(h, static_cast<std::uint64_t>(r));
    hashU64(h, m.stages.size());
    for (const StageDef& s : m.stages) {
        hashU64(h, s.map.contentHash());
        hashF(h, s.map.spawnPoint().x);
        hashF(h, s.map.spawnPoint().y);
        hashU64(h, s.placed.size());
        for (const EnemyPlacement& e : s.placed) {
            hashU64(h, static_cast<std::uint64_t>(e.type));
            hashF(h, e.pos.x);
            hashF(h, e.pos.y);
            hashF(h, e.facing);
        }
        hashU64(h, s.random.size());
        for (const RandomSpawn& r : s.random) {
            hashU64(h, static_cast<std::uint64_t>(r.type));
            hashU64(h, r.count);
        }
        hashU64(h, s.randomPickups.size());
        for (const RandomPickup& r : s.randomPickups) {
            hashU64(h, static_cast<std::uint64_t>(r.type));
            hashU64(h, r.count);
        }
    }
    return h;
}

std::int32_t shopPrice(const Player& p, ShopItem item) noexcept {
    const ShopItemDef& d = shopItem(item);
    if (d.kind != ShopKind::MaxHp) return d.price;
    return kMaxHpPrices[std::min<std::size_t>(p.hpUpgrades, kMaxHpPrices.size() - 1)];
}

ShopStatus shopCheck(const Player& p, ShopItem item) noexcept {
    if (static_cast<std::size_t>(item) >= kShopItemCount) return ShopStatus::Maxed;
    const ShopItemDef& d = shopItem(item);
    switch (d.kind) {
    case ShopKind::Weapon:
        if (p.owns(d.weapon)) return ShopStatus::AlreadyOwned;
        break;
    case ShopKind::Ammo: {
        if (!usesAmmo(p, d.ammo)) return ShopStatus::NotOwned;
        const std::int32_t r = p.reserve[static_cast<std::size_t>(d.ammo)];
        if (r < 0 || r >= maxReserve(d.ammo)) return ShopStatus::Full;
        break;
    }
        break;
    case ShopKind::MaxHp:
        if (p.hpUpgrades >= kMaxHpUpgrades) return ShopStatus::Maxed;
        break;
    case ShopKind::Armor:
        if (p.armor >= kMaxArmor) return ShopStatus::Full;
        break;
    }
    if (p.money < shopPrice(p, item)) return ShopStatus::TooExpensive;
    return ShopStatus::Ok;
}

bool applyPurchase(Player& p, ShopItem item) noexcept {
    if (shopCheck(p, item) != ShopStatus::Ok) return false;
    p.money -= shopPrice(p, item);
    const ShopItemDef& d = shopItem(item);
    switch (d.kind) {
    case ShopKind::Weapon: {
        p.ownedMask = static_cast<std::uint8_t>(p.ownedMask | weaponBit(d.weapon));
        p.ammo[static_cast<std::size_t>(d.weapon)] = weaponDef(d.weapon).magazine; // comes loaded
        std::int32_t& spare = p.spareFor(d.weapon);
        if (spare < 0) spare = 0;
        break;
    }
    case ShopKind::Ammo: {
        std::int32_t& r = p.reserve[static_cast<std::size_t>(d.ammo)];
        r = std::min(maxReserve(d.ammo), r + ammoPackRounds(d.ammo));
        break;
    }
    case ShopKind::MaxHp:
        ++p.hpUpgrades;
        p.maxHp += kMaxHpStep;
        p.hp = p.maxHp;
        break;
    case ShopKind::Armor:
        p.armor = kMaxArmor;
        break;
    }
    return true;
}

std::int32_t sellPrice(ShopItem item) noexcept {
    if (static_cast<std::size_t>(item) >= kShopItemCount) return 0;
    return shopItem(item).price * kSellPercent / 100;
}

SellStatus sellCheck(const Player& p, ShopItem item) noexcept {
    if (static_cast<std::size_t>(item) >= kShopItemCount) return SellStatus::NotWeapon;
    const ShopItemDef& d = shopItem(item);
    if (d.kind != ShopKind::Weapon) return SellStatus::NotWeapon;
    if (!p.owns(d.weapon)) return SellStatus::NotOwned;
    if ((p.ownedMask & ~weaponBit(d.weapon)) == 0) return SellStatus::LastGun;
    return SellStatus::Ok;
}

bool applySale(Player& p, ShopItem item) noexcept {
    if (sellCheck(p, item) != SellStatus::Ok) return false;
    const ShopItemDef& d = shopItem(item);
    p.money += sellPrice(item);
    p.ownedMask = static_cast<std::uint8_t>(p.ownedMask & ~weaponBit(d.weapon));
    // Unload the magazine into the shared reserve.
    std::int32_t& loaded = p.ammo[static_cast<std::size_t>(d.weapon)];
    std::int32_t& spare = p.spareFor(d.weapon);
    if (spare >= 0) spare = std::min(maxReserve(weaponDef(d.weapon).ammo), spare + loaded);
    loaded = 0;
    // Hold an owned gun (the spawn does the same; this keeps the snapshot tidy).
    if (p.weapon == d.weapon)
        for (std::size_t w = 0; w < kWeaponCount; ++w)
            if (p.owns(static_cast<WeaponType>(w))) {
                p.weapon = static_cast<WeaponType>(w);
                break;
            }
    return true;
}

} // namespace td

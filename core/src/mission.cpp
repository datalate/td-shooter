#include "core/mission.hpp"

#include <algorithm>
#include <bit>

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
    }
    return true;
}

} // namespace td

#include "core/pickups.hpp"

#include <algorithm>

namespace td {

namespace {

// Adds up to `rounds` spare rounds of `ammo`, capped at the carry limit.
bool addReserve(Player& p, AmmoType ammo, std::int32_t rounds) noexcept {
    std::int32_t& r = p.reserve[static_cast<std::size_t>(ammo)];
    const std::int32_t cap = ammoDef(ammo).maxReserve;
    if (r < 0 || r >= cap || rounds <= 0) return false;
    r = std::min(cap, r + rounds);
    return true;
}

} // namespace

bool applyPickup(Player& p, PickupType type) noexcept {
    if (type >= PickupType::Count) return false;
    const PickupDef& d = pickupDef(type);
    switch (d.kind) {
    case PickupKind::Weapon: {
        const WeaponDef& w = weaponDef(d.weapon);
        if (!p.owns(d.weapon)) {
            p.ownedMask = static_cast<std::uint8_t>(p.ownedMask | (1u << static_cast<unsigned>(d.weapon)));
            p.ammo[static_cast<std::size_t>(d.weapon)] = w.magazine;
            addReserve(p, w.ammo, w.magazine); // comes with a spare magazine
            return true;
        }
        return addReserve(p, w.ammo, w.magazine);
    }
    case PickupKind::Ammo:
        return addReserve(p, d.ammo, d.amount);
    case PickupKind::Health:
        if (p.hp >= medkitHpCap(p.maxHp)) return false;
        p.hp = std::min(medkitHpCap(p.maxHp), p.hp + d.amount);
        return true;
    case PickupKind::Armor:
        if (p.armor >= kMaxArmor) return false;
        p.armor = std::min(kMaxArmor, p.armor + d.amount);
        return true;
    }
    return false;
}

} // namespace td

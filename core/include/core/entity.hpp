#pragma once

#include <cstdint>

namespace td {

// Stable handle: slot index + generation, so stale references (and later,
// network-replicated ids) can be detected after a slot is reused.
struct EntityId {
    std::uint32_t index = 0xffffffffu;
    std::uint32_t generation = 0;

    constexpr bool valid() const noexcept { return index != 0xffffffffu; }
    constexpr bool operator==(const EntityId&) const noexcept = default;
};

} // namespace td

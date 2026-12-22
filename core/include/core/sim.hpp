#pragma once

#include <cstdint>

namespace td {

// Fixed simulation rate shared by client and server. The simulation never reads
// wall-clock time; it only advances in whole ticks of kTickDt seconds.
inline constexpr std::uint32_t kTickRate = 60;
inline constexpr float kTickDt = 1.0f / static_cast<float>(kTickRate);
inline constexpr double kTickDtSeconds = 1.0 / static_cast<double>(kTickRate);

using Tick = std::uint32_t;

} // namespace td

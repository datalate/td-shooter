#pragma once

// Strict number options for td_server and td_bots: a value that doesn't fit is
// an error, never silently wrapped or clamped.

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <print>
#include <string_view>
#include <system_error>

namespace td::cli {

// Decimal digits only (no sign, spaces or suffix), within [min, max].
inline std::optional<std::uint64_t> parseNumber(std::string_view text, std::uint64_t min, std::uint64_t max) noexcept {
    std::uint64_t v = 0;
    const char* const end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, v);
    if (ec != std::errc{} || ptr != end || v < min || v > max) return std::nullopt;
    return v;
}

// parseNumber for a command-line option: says what is wrong and exits on a bad value.
inline std::uint64_t numberOption(std::string_view program, std::string_view option, std::string_view text,
                                  std::uint64_t min, std::uint64_t max) {
    if (const auto v = parseNumber(text, min, max)) return *v;
    std::println(stderr, "{}: {} must be a whole number from {} to {}, got '{}'", program, option, min, max, text);
    std::exit(2);
}

} // namespace td::cli

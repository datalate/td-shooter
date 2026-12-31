#include "cli.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

using td::cli::parseNumber;

TEST_CASE("cli: number options take plain decimals inside their range") {
    CHECK(parseNumber("1", 1, 65535) == 1u);
    CHECK(parseNumber("65535", 1, 65535) == 65535u);
    CHECK_FALSE(parseNumber("0", 1, 65535));
    CHECK_FALSE(parseNumber("70000", 1, 65535)); // used to wrap to 4464

    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    CHECK(parseNumber("18446744073709551615", 0, kMax) == kMax);
    CHECK_FALSE(parseNumber("18446744073709551616", 0, kMax));
    for (const char* bad : {"", "-1", "+1", " 1", "1 ", "12x", "0x10", "1.5"}) {
        CAPTURE(bad);
        CHECK_FALSE(parseNumber(bad, 0, kMax));
    }
}

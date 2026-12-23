#include "address.hpp"

#include <doctest/doctest.h>

using td::parseEndpoint;

TEST_CASE("parseEndpoint: host only uses the default port") {
    const auto e = parseEndpoint("example.com", 27015);
    REQUIRE(e);
    CHECK(e->host == "example.com");
    CHECK(e->port == 27015);
}

TEST_CASE("parseEndpoint: host and port") {
    const auto e = parseEndpoint("127.0.0.1:1234", 27015);
    REQUIRE(e);
    CHECK(e->host == "127.0.0.1");
    CHECK(e->port == 1234);
}

TEST_CASE("parseEndpoint: surrounding whitespace is trimmed") {
    const auto e = parseEndpoint("  play.example.com:65535 \n", 27015);
    REQUIRE(e);
    CHECK(e->host == "play.example.com");
    CHECK(e->port == 65535);
}

TEST_CASE("parseEndpoint: rejects bad input") {
    CHECK_FALSE(parseEndpoint("", 27015));
    CHECK_FALSE(parseEndpoint("   ", 27015));
    CHECK_FALSE(parseEndpoint(":27015", 27015));
    CHECK_FALSE(parseEndpoint("host:", 27015));
    CHECK_FALSE(parseEndpoint("host:0", 27015));
    CHECK_FALSE(parseEndpoint("host:65536", 27015));
    CHECK_FALSE(parseEndpoint("host:12ab", 27015));
    CHECK_FALSE(parseEndpoint("host:-1", 27015));
    CHECK_FALSE(parseEndpoint("my host:1", 27015));
}

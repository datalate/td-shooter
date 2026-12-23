#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace td {

struct Endpoint {
    std::string host;
    std::uint16_t port = 0;
};

// Parses "host" or "host:port" (surrounding whitespace ignored). The host must be
// non-empty; the port, when present, must be a decimal 1..65535.
inline std::optional<Endpoint> parseEndpoint(std::string_view text, std::uint16_t defaultPort) {
    constexpr std::string_view kSpace = " \t\r\n";
    const auto first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos) return std::nullopt;
    text = text.substr(first, text.find_last_not_of(kSpace) - first + 1);

    Endpoint out;
    out.port = defaultPort;
    const auto colon = text.rfind(':');
    std::string_view host = text;
    if (colon != std::string_view::npos) {
        host = text.substr(0, colon);
        const std::string_view portStr = text.substr(colon + 1);
        unsigned port = 0;
        const char* end = portStr.data() + portStr.size();
        const auto [ptr, ec] = std::from_chars(portStr.data(), end, port);
        if (portStr.empty() || ec != std::errc{} || ptr != end || port == 0 || port > 65535) return std::nullopt;
        out.port = static_cast<std::uint16_t>(port);
    }
    if (host.empty() || host.find_first_of(kSpace) != std::string_view::npos) return std::nullopt;
    out.host = std::string(host);
    return out;
}

} // namespace td

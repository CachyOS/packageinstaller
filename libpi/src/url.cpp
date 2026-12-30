// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/url.hpp"
#include "pi/cctype_wrapper.hpp"

#include <algorithm>  // for ranges::all_of

namespace pi::utils {

auto normalized_aur_address(std::string_view address) noexcept -> std::optional<std::string> {
    constexpr std::string_view kScheme = "https://";
    // the scheme is case-insensitive, everything after it is not
    if (address.size() < kScheme.size()
        || !std::ranges::equal(address.substr(0, kScheme.size()), kScheme, {}, to_lower, to_lower)) {
        return std::nullopt;
    }
    // after the scheme: the authority up to the first path, query or fragment marker
    const auto rest      = address.substr(kScheme.size());
    const auto authority = rest.substr(0, rest.find_first_of("/?#"));
    const auto path      = rest.substr(authority.size());
    if (!path.empty() && path != "/") {
        return std::nullopt;
    }
    // a user name or password never belongs into a stored address
    if (authority.empty() || authority.contains('@')) {
        return std::nullopt;
    }

    auto host = authority;
    std::string_view port;
    bool has_port = false;
    if (host.front() == '[') {
        // an IP literal keeps its brackets; a port may follow
        const auto end = host.find(']');
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        if (end + 1 < host.size()) {
            if (host[end + 1] != ':') {
                return std::nullopt;
            }
            has_port = true;
            port     = host.substr(end + 2);
            host     = host.substr(0, end + 1);
        }
    } else if (const auto colon = host.find(':'); colon != std::string_view::npos) {
        has_port = true;
        port     = host.substr(colon + 1);
        host     = host.substr(0, colon);
    }
    // names, IPv4 addresses and bracketed IPv6 addresses need no other characters
    const bool literal = host.starts_with('[');
    if (!std::ranges::all_of(literal ? host.substr(1, host.find(']') - 1) : host, [literal](char ch) {
            return is_alnum(ch) || ch == '.' || ch == (literal ? ':' : '-');
        })) {
        return std::nullopt;
    }
    if (host.empty() || host == "[]" || (has_port && (port.empty() || !std::ranges::all_of(port, is_digit)))) {
        return std::nullopt;
    }

    std::string normalized{kScheme};
    for (const char ch : host) {
        normalized += to_lower(ch);
    }
    if (has_port) {
        normalized += ':';
        normalized += port;
    }
    return normalized;
}

}  // namespace pi::utils

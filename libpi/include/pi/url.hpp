// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>      // for optional
#include <string>        // for string
#include <string_view>   // for string_view

namespace pi::utils {

/// The service recipes and package information come from, unless the user sets another.
inline constexpr std::string_view kDefaultAurAddress = "https://aur.archlinux.org";

/// Validates and normalizes an AUR(-compatible) address: https only, without user
/// names, passwords, query or fragment, and without a path beyond "/". Returns the
/// address with a lowercase scheme and host and no trailing slash, or nullopt.
[[nodiscard]] auto normalized_aur_address(std::string_view address) noexcept -> std::optional<std::string>;

}  // namespace pi::utils

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/cctype_wrapper.hpp"

#include <cstddef>  // for size_t

#include <algorithm>    // for all_of
#include <optional>     // for optional
#include <string>       // for string
#include <string_view>  // for string_view

namespace pi::utils::detail {

[[nodiscard]] constexpr auto is_alnum_or_dash(char ch) noexcept -> bool {
    return is_alnum(ch) || ch == '-';
}

[[nodiscard]] constexpr auto is_safe_name_char(char ch) noexcept -> bool {
    return is_alnum(ch) || std::string_view{"._+-"}.contains(ch);
}

}  // namespace pi::utils::detail

namespace pi::utils {

struct NameRules {
    std::size_t max_size{};
    bool upper{};
};

inline constexpr NameRules kPackageName{.max_size = 255, .upper = true};
// an AUR package base ends up in a directory name and in URLs
inline constexpr NameRules kPkgbase{.max_size = 128, .upper = false};
// a source or install file a PKGBUILD names next to itself
inline constexpr NameRules kLocalFileName{.max_size = 128, .upper = true};
inline constexpr std::size_t kSafeNameMax    = 120;
inline constexpr std::size_t kGithubOwnerMax = 39;
inline constexpr std::size_t kGithubRepoMax  = 100;

/// Letters, digits and "@._+-", not starting with "." or "-": a name that stays inside its directory.
[[nodiscard]] constexpr auto is_plain_name(std::string_view name, NameRules rules) noexcept -> bool {
    const auto allowed = [rules](char ch) {
        return is_lower(ch) || is_digit(ch) || (rules.upper && is_upper(ch)) || std::string_view{"@._+-"}.contains(ch);
    };
    return !name.empty() && name.size() <= rules.max_size && name.front() != '.' && name.front() != '-'
        && std::ranges::all_of(name, allowed);
}

[[nodiscard]] constexpr auto is_package_name(std::string_view name) noexcept -> bool {
    return is_plain_name(name, kPackageName);
}

/// "name" or "repo/name".
[[nodiscard]] constexpr auto is_repo_target(std::string_view target) noexcept -> bool {
    const auto slash = target.find('/');
    if (slash == std::string_view::npos) {
        return is_package_name(target);
    }
    return is_package_name(target.substr(0, slash)) && is_package_name(target.substr(slash + 1));
}

/// Extracts `name` from a pacman `name-pkgver-pkgrel` entry (local DB directory or conflict token).
[[nodiscard]] constexpr auto strip_pkg_version(std::string_view name_ver) noexcept -> std::optional<std::string_view> {
    const auto rel_dash = name_ver.rfind('-');
    if (rel_dash == std::string_view::npos || rel_dash == 0 || rel_dash + 1 >= name_ver.size()) {
        return std::nullopt;
    }
    const auto ver_dash = name_ver.rfind('-', rel_dash - 1);
    if (ver_dash == std::string_view::npos || ver_dash == 0 || ver_dash + 1 >= rel_dash) {
        return std::nullopt;
    }
    return name_ver.substr(0, ver_dash);
}

/// A GitHub user or organisation.
[[nodiscard]] constexpr auto is_github_owner(std::string_view owner) noexcept -> bool {
    return !owner.empty() && owner.size() <= kGithubOwnerMax && is_alnum(owner.front())
        && std::ranges::all_of(owner.substr(1), detail::is_alnum_or_dash);
}

/// A GitHub repository name.
[[nodiscard]] constexpr auto is_github_repo(std::string_view repo) noexcept -> bool {
    return !repo.empty() && repo.size() <= kGithubRepoMax && repo != "." && repo != ".."
        && std::ranges::all_of(repo, [](char ch) { return is_alnum(ch) || std::string_view{"._-"}.contains(ch); });
}

/// Whatever another program called a file, as long as it stays in the folder it is put into.
[[nodiscard]] constexpr auto is_plain_file_name(std::string_view name) noexcept -> bool {
    return !name.empty() && !name.contains('/') && !name.contains('\0') && name != "." && name != "..";
}

/// The name of an action in a desktop entry, as it appears in a group header.
[[nodiscard]] constexpr auto is_desktop_action_name(std::string_view name) noexcept -> bool {
    return !name.empty() && std::ranges::all_of(name, detail::is_alnum_or_dash);
}

/// UTF-16 units of the character UTF-8 @p byte starts.
[[nodiscard]] constexpr auto utf16_units(char byte) noexcept -> std::size_t {
    // NOTE: legacy shit for Qt code
    const auto value = static_cast<unsigned char>(byte);
    if ((value & 0xc0U) == 0x80) {
        return 0;
    }
    return value >= 0xf0 && value <= 0xf4 ? 2 : 1;
}

[[nodiscard]] constexpr auto is_safe_name(std::string_view name) noexcept -> bool {
    return name.size() <= kSafeNameMax && !name.starts_with('.') && !name.starts_with('-')
        && std::ranges::all_of(name, detail::is_safe_name_char);
}

/// A file name made of letters, digits and "._+-" only.
[[nodiscard]] constexpr auto safe_name(std::string_view name) -> std::string {
    std::string safe;
    for (const char ch : name) {
        if (safe.empty() && (ch == '.' || ch == '-')) {
            continue;
        }
        if (detail::is_safe_name_char(ch)) {
            safe += ch;
        } else {
            safe.append(std::min(utf16_units(ch), kSafeNameMax - safe.size()), '_');
        }
        if (safe.size() == kSafeNameMax) {
            break;
        }
    }
    return safe;
}

}  // namespace pi::utils

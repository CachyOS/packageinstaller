// Copyright (C) 2024-2026 Vladislav Nepogodin
//
// This file is part of CachyOS GUCC.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

#pragma once

#include "pi/string_utils.hpp"

#include <cstdint>  // for uint8_t

#include <concepts>     // for predicate
#include <optional>     // for optional
#include <span>         // for span
#include <string>       // for string
#include <string_view>  // for string_view
#include <utility>      // for pair
#include <vector>       // for vector

#include <fmt/compile.h>
#include <fmt/format.h>

/// Line-level helpers for the common key value pairs in config files for certain software.
namespace pi::conf {

struct Line {
    /// Text after the comment marker, not trimmed.
    std::string_view body;
    bool commented{};
};

/// Desktop entries use the defaults. Theme indexes also accept ';' comment lines.
struct Dialect {
    std::string_view comment_markers{"#"};
    /// The first of these in a line ends the key.
    std::string_view separators{"="};
    bool lowercase_keys{};
    bool skip_indented{};
};

struct Group {
    std::string name;
    /// In file order.
    std::vector<std::pair<std::string, std::string>> entries;

    [[nodiscard]] auto value(std::string_view key) const noexcept -> std::optional<std::string_view>;
};

inline constexpr Dialect kConfigParser{.comment_markers = "#;", .separators = "=:", .lowercase_keys = true, .skip_indented = true};

[[nodiscard]] constexpr auto classify(std::string_view line, std::string_view markers = "#") noexcept -> std::optional<Line> {
    line = utils::ltrim(line);
    if (utils::rtrim(line).empty()) {
        return std::nullopt;
    }
    if (markers.contains(line.front())) {
        return Line{.body = line.substr(1), .commented = true};
    }
    return Line{.body = line, .commented = false};
}

/// Text of an uncommented, non-blank line.
[[nodiscard]] constexpr auto active(std::string_view line, std::string_view markers = "#") noexcept -> std::optional<std::string_view> {
    const auto parsed = classify(line, markers);
    return parsed && !parsed->commented ? std::optional{parsed->body} : std::nullopt;
}

/// `[name]` sort of field.
[[nodiscard]] constexpr auto section_name(std::string_view line) noexcept -> std::optional<std::string_view> {
    line = utils::trim(line.substr(0, line.find('#')));
    if (line.size() <= 2 || !line.starts_with('[') || !line.ends_with(']')) {
        return std::nullopt;
    }
    return line.substr(1, line.size() - 2);
}

enum class KeyStyle : std::uint8_t {
    /// `key = value`
    Assign,
    /// `key value`
    Word,
};

/// Empty when @p body carries no key in @p style.
[[nodiscard]] constexpr auto key_of(std::string_view body, KeyStyle style) noexcept -> std::string_view {
    if (style == KeyStyle::Word) {
        return utils::nth_field(body, 0, utils::kBlankChars);
    }
    return utils::split_once(body, '=').transform([](auto kv) { return utils::trim(kv.first); }).value_or(std::string_view{});
}

/// Active or commented directive for @p key.
[[nodiscard]] constexpr auto is_directive(std::string_view line, std::string_view key, KeyStyle style, std::string_view markers = "#") noexcept -> bool {
    const auto parsed = classify(line, markers);
    return parsed && key_of(utils::ltrim(parsed->body), style) == key;
}

/// Replaces every active or commented @p key directive with @p directive.
[[nodiscard]] auto set_directive(std::string_view content, std::string_view key, std::string_view directive, KeyStyle style) noexcept -> std::string;

/// Sets `key=value` in ini @p section.
[[nodiscard]] auto set_value(std::string_view content, std::string_view section, std::string_view key, std::string_view value) noexcept -> std::string;

/// Drops the comment marker of every commented line matching @p pred.
template <std::predicate<const Line&> Pred>
[[nodiscard]] auto uncomment_where(std::string_view content, Pred pred) -> std::string {
    return utils::map_lines(content, [&pred](std::string_view line) {
        const auto parsed = classify(line);
        if (!parsed || !parsed->commented || !pred(*parsed)) {
            return std::string{line};
        }
        // classify only strips indentation before the marker
        const auto marker = line.size() - utils::ltrim(line).size();
        return fmt::format(FMT_COMPILE("{}{}"), line.substr(0, marker), line.substr(marker + 1));
    });
}

/// Prefixes every active line matching @p pred.
template <std::predicate<const Line&> Pred>
[[nodiscard]] auto comment_out_where(std::string_view content, Pred pred) -> std::string {
    return utils::map_lines(content, [&pred](std::string_view line) {
        const auto parsed = classify(line);
        return parsed && !parsed->commented && pred(*parsed) ? fmt::format(FMT_COMPILE("#{}"), line) : std::string{line};
    });
}

/// Lines before the first `[group]` and every repeat of a group are dropped. Keys and values are trimmed.
[[nodiscard]] auto parse_groups(std::string_view text, const Dialect& dialect = {}) -> std::vector<Group>;

[[nodiscard]] auto find_group(std::span<const Group> groups, std::string_view name) noexcept -> const Group*;

}  // namespace pi::conf

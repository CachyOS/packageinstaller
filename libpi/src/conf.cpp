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

#include "pi/conf.hpp"
#include "pi/ranges_utils.hpp"
#include "pi/string_utils.hpp"

#include <algorithm>  // for any_of
#include <ranges>     // for ranges::*
#include <utility>    // for move

#include <fmt/compile.h>
#include <fmt/format.h>

using namespace std::string_view_literals;

namespace pi::conf {

auto set_directive(std::string_view content, std::string_view key, std::string_view directive, KeyStyle style) noexcept -> std::string {
    const auto matches = [key, style](std::string_view line) { return is_directive(line, key, style); };
    if (!std::ranges::any_of(utils::split_lines(content), matches)) {
        return fmt::format(FMT_COMPILE("{}{}{}\n"), content, (content.empty() || content.ends_with('\n')) ? ""sv : "\n"sv, directive);
    }
    return utils::map_lines(content, [&](std::string_view line) {
        return matches(line) ? std::string{directive} : std::string{line};
    });
}

auto set_value(std::string_view content, std::string_view section, std::string_view key, std::string_view value) noexcept -> std::string {
    auto lines            = utils::split_lines(content) | std::ranges::to<std::vector<std::string_view>>();
    const auto assignment = fmt::format(FMT_COMPILE("{}={}"), key, value);

    // a trailing newline shows as empty last line
    const bool had_trailing_newline = !lines.empty() && lines.back().empty();
    if (had_trailing_newline) {
        lines.pop_back();
    }

    bool in_section{false};
    std::optional<std::size_t> section_end{};
    for (auto&& [index, line] : std::ranges::views::enumerate(lines)) {
        const auto position = static_cast<std::size_t>(index);
        if (const auto name = section_name(line)) {
            in_section = *name == section;
            if (in_section) {
                section_end = position;
            }
            continue;
        }
        if (!in_section) {
            continue;
        }

        if (is_directive(line, key, KeyStyle::Assign, "#;"sv)) {
            line = assignment;
            if (had_trailing_newline) {
                lines.emplace_back();
            }
            return utils::join(lines);
        }
        if (!utils::trim(line).empty()) {
            section_end = position;
        }
    }

    const auto header = fmt::format(FMT_COMPILE("[{}]"), section);
    if (section_end) {
        lines.insert(utils::index_viewable_range(lines, static_cast<std::ptrdiff_t>(*section_end) + 1), assignment);
    } else {
        if (!lines.empty()) {
            lines.emplace_back();
        }
        lines.emplace_back(header);
        lines.emplace_back(assignment);
    }
    lines.emplace_back();
    return utils::join(lines);
}

auto Group::value(std::string_view key) const noexcept -> std::optional<std::string_view> {
    const auto* entry = utils::find_ptr(entries, key, &std::pair<std::string, std::string>::first);
    return entry == nullptr ? std::nullopt : std::optional<std::string_view>{entry->second};
}

auto parse_groups(std::string_view text, const Dialect& dialect) -> std::vector<Group> {
    std::vector<Group> groups;
    // until the first header, and inside a repeated group
    Group* current = nullptr;
    for (const auto raw : utils::split_lines(text)) {
        // also drops the \r of DOS line ends
        const auto line = utils::trim(raw);
        if (line.empty() || dialect.comment_markers.contains(line.front())
            || (dialect.skip_indented && utils::kBlankChars.contains(raw.front()))) {
            continue;
        }
        if (const auto name = utils::strip_enclosing(line, "[", "]")) {
            current = find_group(groups, *name) ? nullptr : &groups.emplace_back(std::string{*name});
            continue;
        }
        if (!current) {
            continue;
        }
        const auto separator = line.find_first_of(dialect.separators);
        if (separator == 0 || separator == std::string_view::npos) {
            continue;
        }
        const auto raw_key = utils::rtrim(line.substr(0, separator));
        auto key           = dialect.lowercase_keys ? utils::to_lower(raw_key) : std::string{raw_key};
        if (!current->value(key)) {
            current->entries.emplace_back(std::move(key), utils::ltrim(line.substr(separator + 1)));
        }
    }
    return groups;
}

auto find_group(std::span<const Group> groups, std::string_view name) noexcept -> const Group* {
    return utils::find_ptr(groups, name, &Group::name);
}

}  // namespace pi::conf

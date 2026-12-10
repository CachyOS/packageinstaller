// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>     // for optional
#include <span>         // for span
#include <string>       // for string
#include <string_view>  // for string_view

namespace pi::update_notice {

/// Both empty when there is no notice.
struct Message {
    std::string id;
    std::string body;

    auto operator==(const Message&) const -> bool = default;
};

/// Reads the answer of the notice server.
[[nodiscard]] auto parse(std::string_view answer) noexcept -> std::optional<Message>;

/// What a whole answer says.
[[nodiscard]] auto read(bool not_found, std::string_view answer) noexcept -> std::optional<Message>;

/// Whether message still has to be shown.
[[nodiscard]] auto pending(const Message& message, std::string_view seen_id) noexcept -> bool;

/// pacman only asks on systems with a repository that has "cachyos" in its name.
[[nodiscard]] auto applies(std::span<const std::string> repos) noexcept -> bool;

}  // namespace pi::update_notice

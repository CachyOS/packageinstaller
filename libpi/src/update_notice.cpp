// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/update_notice.hpp"
#include "pi/json.hpp"
#include "pi/string_utils.hpp"

#include <algorithm>  // for any_of

using namespace std::string_view_literals;

namespace {

constexpr auto kNoNotice = "No notice found"sv;

/// Like QJsonObject, a repeated key keeps its last value; anything but a string reads as empty.
auto last_string(const rapidjson::Value& object, std::string_view key) noexcept -> std::string_view {
    for (auto it = object.MemberEnd(); it != object.MemberBegin();) {
        const auto& [name, value] = *--it;
        if (std::string_view{name.GetString(), name.GetStringLength()} == key) {
            return value.IsString() ? std::string_view{value.GetString(), value.GetStringLength()} : std::string_view{};
        }
    }
    return {};
}

}  // namespace

namespace pi::update_notice {

auto parse(std::string_view answer) noexcept -> std::optional<Message> {
    if (answer == kNoNotice) {
        return Message{};
    }
    const auto document = json::parse(answer);
    if (!document || !document->IsObject()) {
        return std::nullopt;
    }
    const auto id = last_string(*document, "id"sv);
    if (id.empty()) {
        return Message{};
    }
    const auto body = last_string(*document, "body"sv);
    if (body.empty()) {
        return Message{};
    }
    // line breaks that reach us still escaped
    return Message{.id = std::string{id}, .body = utils::replace_all(body, "\\n"sv, "\n"sv)};
}

auto read(bool not_found, std::string_view answer) noexcept -> std::optional<Message> {
    if (!not_found) {
        return parse(answer);
    }
    // anything else under that status is a page that is missing, not an answer
    return answer == kNoNotice ? std::optional{Message{}} : std::nullopt;
}

auto pending(const Message& message, std::string_view seen_id) noexcept -> bool {
    // pacman compares the whole file with the id
    return !message.id.empty() && message.id != seen_id;
}

auto applies(std::span<const std::string> repos) noexcept -> bool {
    return std::ranges::any_of(repos, [](std::string_view repo) { return repo.contains("cachyos"sv); });
}

}  // namespace pi::update_notice

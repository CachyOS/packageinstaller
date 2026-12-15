// Copyright (C) 2026 Vladislav Nepogodin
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

#include <cstddef>  // for size_t
#include <cstdint>  // for int64_t

#include <optional>     // for optional
#include <string>       // for string
#include <string_view>  // for string_view

#include <rapidjson/document.h>

namespace pi::json {

/// Deeper than any answer we read.
inline constexpr std::size_t kMaxDepth = 64;

/// Parses a single UTF-8 JSON value with at most kMaxDepth nested containers.
[[nodiscard]] auto parse(std::string_view text) noexcept -> std::optional<rapidjson::Document>;

[[nodiscard]] inline auto member_name(const rapidjson::Value::Member& member) noexcept -> std::string_view {
    return {member.name.GetString(), member.name.GetStringLength()};
}

[[nodiscard]] inline auto member(const rapidjson::Value& obj, std::string_view key) noexcept -> const rapidjson::Value* {
    if (!obj.IsObject()) {
        return nullptr;
    }
    const auto it = obj.FindMember(rapidjson::Value{rapidjson::StringRef(key.data(), key.size())});
    return it == obj.MemberEnd() ? nullptr : &it->value;
}

[[nodiscard]] inline auto string(const rapidjson::Value& value) noexcept -> std::optional<std::string_view> {
    if (!value.IsString()) {
        return std::nullopt;
    }
    return std::string_view{value.GetString(), value.GetStringLength()};
}

[[nodiscard]] inline auto string(const rapidjson::Value& obj, std::string_view key) noexcept -> std::optional<std::string_view> {
    const auto* value = member(obj, key);
    return value ? string(*value) : std::nullopt;
}

[[nodiscard]] inline auto int64(const rapidjson::Value& obj, std::string_view key) noexcept -> std::optional<std::int64_t> {
    const auto* value = member(obj, key);
    if (value == nullptr || !value->IsInt64()) {
        return std::nullopt;
    }
    return value->GetInt64();
}

[[nodiscard]] inline auto owned_string(const rapidjson::Value& obj, std::string_view key) -> std::optional<std::string> {
    return string(obj, key).transform([](std::string_view value) { return std::string{value}; });
}

/// Serializes our doc.
[[nodiscard]] auto to_string(const rapidjson::Value& value) -> std::string;

}  // namespace pi::json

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

#include <algorithm>    // for find_if
#include <functional>   // for identity, ref
#include <memory>       // for addressof
#include <ranges>       // for ranges::*
#include <string>       // for string
#include <string_view>  // for string_view
#include <type_traits>  // for is_lvalue_reference_v, remove_reference_t
#include <utility>      // for move

namespace pi::utils {

template <std::ranges::forward_range R, class Pred, class Proj = std::identity>
    requires std::is_lvalue_reference_v<std::ranges::range_reference_t<R>>
constexpr auto find_if_ptr(R& range, Pred pred, Proj proj = {}) -> std::remove_reference_t<std::ranges::range_reference_t<R>>* {
    const auto it = std::ranges::find_if(range, std::ref(pred), std::ref(proj));
    return it == std::ranges::end(range) ? nullptr : std::addressof(*it);
}

template <std::ranges::forward_range R, class T, class Proj = std::identity>
    requires std::is_lvalue_reference_v<std::ranges::range_reference_t<R>>
constexpr auto find_ptr(R& range, const T& value, Proj proj = {}) -> std::remove_reference_t<std::ranges::range_reference_t<R>>* {
    return find_if_ptr(range, [&value](const auto& elem) { return elem == value; }, std::move(proj));
}

// smth smth Rust inspired overload for owned view
inline constexpr auto to_owned = std::ranges::views::transform([](std::string_view str) { return std::string{str}; });

}  // namespace pi::utils

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/error.hpp"
#include "pi/theme_roles.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace pi::theme {

// Colours are stored as 0xAARRGGBB.
using Palette = PaletteColors<std::uint32_t>;

struct Hero : HeroColors<std::uint32_t> {
    static constexpr std::size_t kStopCount    = 3;
    static constexpr std::string_view kNoImage = "none";
    std::array<std::uint32_t, kStopCount> stops{};
    std::string image;
    /// Resolve inherited filenames relative to the vendor that declared them.
    std::string imageVendor;

    [[nodiscard]] auto builtin_icon() const noexcept -> std::string_view;
    bool operator==(const Hero&) const = default;
};

struct Theme {
    std::string name;
    std::string hint;
    std::string author;
    Palette dark;
    Palette light;
    std::uint32_t scrim{};
    Hero hero;
};

struct Vendor {
    std::string id;
    Theme theme;
};

/// A theme must be complete unless it extends one of the supplied vendor themes.
/// Only appearance fields are inherited.
[[nodiscard]] auto parse(std::string_view json, std::span<const Vendor> vendors = {}) -> Result<Theme>;

}  // namespace pi::theme

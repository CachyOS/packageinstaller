// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace pi::theme {

// PFR uses these member names as JSON keys. The UI uses the same fields with QColor.
template <typename Color>
struct PaletteColors {
    Color window{};
    Color sidebar{};
    Color surface{};
    Color surfaceHover{};
    Color surfaceAlt{};
    Color border{};
    Color text{};
    Color textMuted{};
    Color accent{};
    Color accentHover{};
    Color accentSoft{};
    Color onAccent{};
    Color danger{};
    Color dangerSoft{};
    Color warning{};
    Color warningSoft{};
    Color arch{};
    Color archSoft{};

    bool operator==(const PaletteColors&) const = default;
};

template <typename Color>
struct HeroColors {
    Color text{};
    Color sub{};
    Color button{};
    Color buttonHover{};
    Color ink{};

    bool operator==(const HeroColors&) const = default;
};

}  // namespace pi::theme

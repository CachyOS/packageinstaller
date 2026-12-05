// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/string_utils.hpp"

#include <string_view>

#include <alpm.h>

namespace pi::alpm::detail {

[[nodiscard]] inline auto installed_repo([[maybe_unused]] alpm_pkg_t* installed) noexcept -> std::string_view {
#if defined(PI_HAVE_ALPM_INSTALLED_DB) && PI_HAVE_ALPM_INSTALLED_DB
    if (installed) {
        return utils::view_or_empty(alpm_pkg_get_installed_db(installed));
    }
#endif
    return {};
}

}  // namespace pi::alpm::detail

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include <alpm.h>

namespace pi::alpm::detail {

using AlpmRawDep = std::unique_ptr<alpm_depend_t, decltype(&alpm_dep_free)>;

[[nodiscard]] inline auto parse_dependency(const std::string& spec) noexcept -> AlpmRawDep {
    return {alpm_dep_from_string(spec.c_str()), &alpm_dep_free};
}

/// AssumeInstalled entries follow pacman's rules for virtual provisions.
[[nodiscard]] inline auto assumed_installed(alpm_handle_t* handle, const alpm_depend_t& dep) -> bool {
    for (auto* node = alpm_option_get_assumeinstalled(handle); node; node = node->next) {
        const auto* provision = static_cast<const alpm_depend_t*>(node->data);
        if (std::string_view{provision->name} != dep.name) {
            continue;
        }
        if (dep.mod == ALPM_DEP_MOD_ANY) {
            return true;
        }
        if (provision->mod != ALPM_DEP_MOD_EQ) {
            continue;
        }
        const int cmp = alpm_pkg_vercmp(provision->version, dep.version);
        if ((dep.mod == ALPM_DEP_MOD_EQ && cmp == 0) || (dep.mod == ALPM_DEP_MOD_GE && cmp >= 0)
            || (dep.mod == ALPM_DEP_MOD_LE && cmp <= 0) || (dep.mod == ALPM_DEP_MOD_GT && cmp > 0)
            || (dep.mod == ALPM_DEP_MOD_LT && cmp < 0)) {
            return true;
        }
    }
    return false;
}

}  // namespace pi::alpm::detail

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/error.hpp"

#include <cstdint>  // int32_t

#include <map>          // for map
#include <string>       // for string
#include <string_view>  // for string_view
#include <vector>       // for vector

namespace pi::pacman_conf {

struct Config {
    std::string root_dir{"/"};
    std::string db_path{"/var/lib/pacman/"};
    std::string gpg_dir{};
    std::vector<std::string> repos;
    std::vector<std::string> ignore_pkg;
    std::vector<std::string> ignore_group;
    std::vector<std::string> hold_pkg{};
    std::vector<std::string> architectures{};
    std::vector<std::string> cache_dirs{};
    std::vector<std::string> assume_installed{};
    std::vector<std::string> siglevel{};
    /// Only explicit Usage directives. Omitted repositories allow all operations.
    std::map<std::string, std::vector<std::string>> repo_usage{};
    std::map<std::string, std::vector<std::string>> repo_siglevel{};

    /// The libalpm usage mask for configured repository.
    [[nodiscard]] auto usage_for(const std::string& repo) const noexcept -> Result<std::int32_t>;
    /// Without a global directive, retain default policy.
    [[nodiscard]] auto default_siglevel() const noexcept -> Result<std::int32_t>;
    /// Resolve explicit overrides, or return ALPM_SIG_USE_DEFAULT.
    [[nodiscard]] auto siglevel_for(const std::string& repo) const noexcept -> Result<std::int32_t>;
};

/// Reads the output of pacman-conf.
[[nodiscard]] auto parse(std::string_view output) noexcept -> Config;

/// Reads the resolved configuration, using default system path if omitted.
[[nodiscard]] auto read_checked(std::string_view config_file = {}) noexcept -> Result<Config>;

/// Runs pacman-conf. Defaults when it fails.
[[nodiscard]] auto read() noexcept -> Config;

}  // namespace pi::pacman_conf

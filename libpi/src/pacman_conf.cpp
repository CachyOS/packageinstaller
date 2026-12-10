// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/pacman_conf.hpp"
#include "pi/conf.hpp"
#include "pi/process.hpp"
#include "pi/ranges_utils.hpp"
#include "pi/string_utils.hpp"

#include <cstdint>  // for int32_t

#include <algorithm>  // for copy
#include <chrono>     // for seconds
#include <iterator>   // for back_inserter
#include <ranges>     // for ranges::*

#include <alpm.h>

using namespace std::chrono_literals;
using namespace std::string_view_literals;

namespace {

using pi::ErrorCode;
using pi::make_error;
using pi::Result;
namespace utils = pi::utils;

struct SigRule {
    std::string_view name;
    std::int32_t enable;
    std::int32_t disable;
};

struct UsageFlag {
    std::string_view name;
    alpm_db_usage_t flag;
};

constexpr auto kChecks        = ALPM_SIG_PACKAGE | ALPM_SIG_DATABASE;
constexpr auto kOptional      = ALPM_SIG_PACKAGE_OPTIONAL | ALPM_SIG_DATABASE_OPTIONAL;
constexpr auto kPackageTrust  = ALPM_SIG_PACKAGE_MARGINAL_OK | ALPM_SIG_PACKAGE_UNKNOWN_OK;
constexpr auto kDatabaseTrust = ALPM_SIG_DATABASE_MARGINAL_OK | ALPM_SIG_DATABASE_UNKNOWN_OK;
constexpr auto kTrust         = kPackageTrust | kDatabaseTrust;

constexpr UsageFlag kAlpmFlags[]{
    {"All", ALPM_DB_USAGE_ALL},
    {"Search", ALPM_DB_USAGE_SEARCH},
    {"Sync", ALPM_DB_USAGE_SYNC},
    {"Install", ALPM_DB_USAGE_INSTALL},
    {"Upgrade", ALPM_DB_USAGE_UPGRADE},
};

constexpr SigRule kSigRules[]{
    {"Required", kChecks, kOptional},
    {"Optional", kChecks | kOptional, 0},
    {"Never", 0, kChecks},
    {"TrustedOnly", 0, kTrust},
    {"TrustAll", kTrust, 0},
};

auto apply_siglevel(std::int32_t level, const std::vector<std::string>& directives, std::string_view section) noexcept -> Result<std::int32_t> {
    for (const auto& directive : directives) {
        auto words = utils::words(directive);
        if (words.empty()) {
            return make_error(ErrorCode::InvalidArgument, FMT_COMPILE("[{}] has an empty SigLevel directive"), section);
        }
        for (const auto word : words) {
            auto action        = word;
            std::int32_t scope = kChecks | kOptional | kTrust;
            if (const auto package = utils::strip_prefix(word, "Package"sv)) {
                action = *package;
                scope  = ALPM_SIG_PACKAGE | ALPM_SIG_PACKAGE_OPTIONAL | kPackageTrust;
            } else if (const auto database = utils::strip_prefix(word, "Database"sv)) {
                action = *database;
                scope  = ALPM_SIG_DATABASE | ALPM_SIG_DATABASE_OPTIONAL | kDatabaseTrust;
            }
            const auto* rule = utils::find_ptr(kSigRules, action, &SigRule::name);
            if (!rule) {
                return make_error(ErrorCode::InvalidArgument, FMT_COMPILE("[{}] has unknown SigLevel '{}'"), section, word);
            }
            level &= ~(scope & rule->disable);
            level |= scope & rule->enable;
        }
    }
    return level;
}

}  // namespace

namespace pi::pacman_conf {

auto Config::default_siglevel() const noexcept -> Result<std::int32_t> {
    if (siglevel.empty()) {
        return 0;
    }
    return apply_siglevel(kChecks, siglevel, "options"sv);
}

auto Config::siglevel_for(const std::string& repo) const noexcept -> Result<std::int32_t> {
    const auto it = repo_siglevel.find(repo);
    if (it == repo_siglevel.end() || it->second.empty()) {
        return ALPM_SIG_USE_DEFAULT;
    }
    return default_siglevel().and_then([&](auto level) { return apply_siglevel(level, it->second, repo); });
}

auto Config::usage_for(const std::string& repo) const noexcept -> Result<std::int32_t> {
    const auto it = repo_usage.find(repo);
    if (it == repo_usage.end()) {
        return ALPM_DB_USAGE_ALL;
    }
    if (it->second.empty()) {
        return make_error(ErrorCode::InvalidArgument, FMT_COMPILE("[{}] has an empty Usage directive"), repo);
    }
    std::int32_t mask = 0;
    for (const auto& usage : it->second) {
        const auto* flag = utils::find_ptr(kAlpmFlags, usage, &UsageFlag::name);
        if (!flag) {
            return make_error(ErrorCode::InvalidArgument, FMT_COMPILE("[{}] has unknown Usage '{}'"), repo, usage);
        }
        mask |= flag->flag;
    }
    return mask;
}

auto parse(std::string_view output) noexcept -> Config {
    const auto append_words = [](std::vector<std::string>& dest, std::string_view value) {
        std::ranges::copy(utils::words(value) | utils::to_owned, std::back_inserter(dest));
    };
    Config config;
    bool options = false;
    for (const auto line : utils::make_split_view(output)) {
        if (const auto section = conf::section_name(line)) {
            options = *section == "options"sv;
            if (!options) {
                config.repos.emplace_back(*section);
            }
            continue;
        }
        const auto pair = utils::split_once(line, '=');
        if (!pair) {
            continue;
        }
        const auto key   = utils::trim(pair->first);
        const auto value = utils::trim(pair->second);
        if (!options) {
            if (config.repos.empty()) {
                continue;
            }
            const auto& repo = config.repos.back();
            if (key == "Usage"sv) {
                append_words(config.repo_usage[repo], value);
            } else if (key == "SigLevel"sv) {
                config.repo_siglevel[repo].emplace_back(value);
            }
            continue;
        }
        if (key == "DBPath"sv) {
            config.db_path = value;
        } else if (key == "RootDir"sv) {
            config.root_dir = value;
        } else if (key == "GPGDir"sv) {
            config.gpg_dir = value;
        } else if (key == "SigLevel"sv) {
            config.siglevel.emplace_back(value);
        } else if (key == "IgnorePkg"sv) {
            append_words(config.ignore_pkg, value);
        } else if (key == "IgnoreGroup"sv) {
            append_words(config.ignore_group, value);
        } else if (key == "HoldPkg"sv) {
            append_words(config.hold_pkg, value);
        } else if (key == "Architecture"sv) {
            append_words(config.architectures, value);
        } else if (key == "CacheDir"sv) {
            config.cache_dirs.emplace_back(value);
        } else if (key == "AssumeInstalled"sv) {
            append_words(config.assume_installed, value);
        }
    }
    return config;
}

auto read_checked(std::string_view config_file) noexcept -> Result<Config> {
    std::vector<std::string> args{"pacman-conf"};
    if (!config_file.empty()) {
        args.emplace_back("--config");
        args.emplace_back(config_file);
    }

    const auto result = utils::run(args, {.timeout = 10s});
    if (result.timed_out) {
        return make_error(ErrorCode::SubprocessFailed, "pacman-conf timed out");
    }
    if (!result.ok()) {
        return make_error(ErrorCode::SubprocessFailed, FMT_COMPILE("pacman-conf failed (exit {})"), result.exit_code);
    }
    if (utils::trim(result.output).empty()) {
        return make_error(ErrorCode::ParseError, "pacman-conf returned an empty configuration");
    }
    return parse(result.output);
}

auto read() noexcept -> Config {
    return read_checked().value_or(Config{});
}

}  // namespace pi::pacman_conf

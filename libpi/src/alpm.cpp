// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "alpm_compat.hpp"
#include "alpm_depends.hpp"
#include "pi/string_utils.hpp"

#include <cstddef>  // for size_t

#if defined(PI_HAVE_ALPM_PHYSICAL_ARCHS) && PI_HAVE_ALPM_PHYSICAL_ARCHS
#include <cstdlib>  // for free
#else
#include <cerrno>   // for errno
#include <cstring>  // for strerror
#include <sys/utsname.h>
#endif

#include <algorithm>   // for lower_bound, sort, stable_sort, unique
#include <functional>  // for function_ref
#include <iterator>    // for back_inserter
#include <ranges>      // for ranges::*
#include <vector>      // for vector

namespace {

using pi::pacman_conf::Config;

struct StringOption final {
    std::string_view name;
    std::vector<std::string> Config::* values;
    std::int32_t (*add)(alpm_handle_t*, const char*);
};

struct Candidate final {
    std::string_view name;
    std::size_t order{};
    alpm_pkg_t* pkg{};
    alpm_pkg_t* installed{};
};

constexpr StringOption kStringOptions[]{
    {"IgnorePkg", &Config::ignore_pkg, alpm_option_add_ignorepkg},
    {"IgnoreGroup", &Config::ignore_group, alpm_option_add_ignoregroup},
    {"CacheDir", &Config::cache_dirs, alpm_option_add_cachedir},
};

auto option_error(alpm_handle_t* handle, std::string_view option, std::string_view value) -> std::unexpected<pi::Error> {
    return pi::make_error(pi::ErrorCode::InvalidArgument, FMT_COMPILE("{} '{}': {}"), option, value, alpm_strerror(alpm_errno(handle)));
}

auto add_architecture(alpm_handle_t* handle, const char* arch) -> pi::Result<void> {
    if (alpm_option_add_architecture(handle, arch) != 0) {
        return option_error(handle, "Architecture", arch);
    }
    return {};
}

auto add_physical_architectures(alpm_handle_t* handle) -> pi::Result<void> {
#if defined(PI_HAVE_ALPM_PHYSICAL_ARCHS) && PI_HAVE_ALPM_PHYSICAL_ARCHS
    const auto release = [](alpm_list_t* list) {
        alpm_list_free_inner(list, std::free);
        alpm_list_free(list);
    };

    const std::unique_ptr<alpm_list_t, decltype(release)> arches{alpm_option_get_physical_architectures(handle), release};
    if (!arches) {
        return pi::make_error(pi::ErrorCode::Unknown, "libalpm returned no physical architectures");
    }

    for (auto* node = arches.get(); node; node = node->next) {
        const auto* arch = static_cast<const char*>(node->data);
        if (!arch || !*arch) {
            return pi::make_error(pi::ErrorCode::Unknown, "libalpm returned an empty physical architecture");
        }
        if (auto added = add_architecture(handle, arch); !added) {
            return added;
        }
    }

    return {};
#else
    struct utsname host{};
    if (uname(&host) != 0) {
        return pi::make_error(pi::ErrorCode::Unknown, FMT_COMPILE("uname: {}"), std::strerror(errno));
    }
    return add_architecture(handle, host.machine);
#endif
}

auto configure_architectures(alpm_handle_t* handle, const std::vector<std::string>& arches) -> pi::Result<void> {
    if (arches.empty()) {
        return add_physical_architectures(handle);
    }

    for (const auto& arch : arches) {
        auto added = arch == "auto" ? add_physical_architectures(handle)
                                    : add_architecture(handle, arch.c_str());
        if (!added) {
            return added;
        }
    }

    return {};
}

auto configure_repositories(alpm_handle_t* handle, const Config& config) -> pi::Result<void> {
    if (!config.gpg_dir.empty() && alpm_option_set_gpgdir(handle, config.gpg_dir.c_str()) != 0) {
        return option_error(handle, "GPGDir", config.gpg_dir);
    }

    const auto default_siglevel = config.default_siglevel();
    if (!default_siglevel) {
        return std::unexpected(default_siglevel.error());
    }
    if (alpm_option_set_default_siglevel(handle, *default_siglevel) != 0) {
        return pi::make_error(pi::ErrorCode::InvalidArgument, FMT_COMPILE("default SigLevel: {}"), alpm_strerror(alpm_errno(handle)));
    }

    for (const auto& repo : config.repos) {
        const auto usage = config.usage_for(repo);
        if (!usage) {
            return std::unexpected(usage.error());
        }

        const auto siglevel = config.siglevel_for(repo);
        if (!siglevel) {
            return std::unexpected(siglevel.error());
        }

        auto* db = alpm_register_syncdb(handle, repo.c_str(), *siglevel);
        if (!db) {
            return option_error(handle, "repository", repo);
        }
        if (alpm_db_get_valid(db) != 0) {
            return pi::make_error(pi::ErrorCode::FileIo, FMT_COMPILE("validate repository '{}': {}"), repo, alpm_strerror(alpm_errno(handle)));
        }
        if (alpm_db_set_usage(db, *usage) != 0) {
            return option_error(handle, "Usage for repository", repo);
        }
    }

    return {};
}

bool valid_assumption(const alpm_depend_t* dep) noexcept {
    if (!dep || pi::alpm::detail::text_of(dep).empty()) {
        return false;
    }

    return dep->mod == ALPM_DEP_MOD_ANY
        || (dep->mod == ALPM_DEP_MOD_EQ && !pi::utils::view_or_empty(dep->version).empty());
}

auto view_of(alpm_pkg_t* pkg, std::string_view repo) noexcept -> pi::alpm::PackageView {
    return {
        .name              = pi::utils::view_or_empty(alpm_pkg_get_name(pkg)),
        .version           = pi::utils::view_or_empty(alpm_pkg_get_version(pkg)),
        .installed_version = {},
        .description       = pi::utils::view_or_empty(alpm_pkg_get_desc(pkg)),
        .url               = pi::utils::view_or_empty(alpm_pkg_get_url(pkg)),
        .repo              = repo,
        .licenses          = pi::alpm::TextList<const char>{alpm_pkg_get_licenses(pkg)},
        .depends           = pi::alpm::TextList<alpm_depend_t>{alpm_pkg_get_depends(pkg)},
        .install_size      = alpm_pkg_get_isize(pkg),
        .download_size     = alpm_pkg_get_size(pkg),
        .build_date        = alpm_pkg_get_builddate(pkg),
    };
}

/// Sorted by name, the first of each name kept.
auto winners(const alpm_list_t* syncs) -> std::vector<Candidate> {
    std::vector<Candidate> all;
    using pi::alpm::detail::for_each_item;
    for_each_item<alpm_db_t>(syncs, [&](alpm_db_t* db) {
        for_each_item<alpm_pkg_t>(alpm_db_get_pkgcache(db), [&](alpm_pkg_t* pkg) {
            all.push_back({.name = alpm_pkg_get_name(pkg), .order = all.size(), .pkg = pkg});
        });
    });

    std::ranges::stable_sort(all, {}, &Candidate::name);
    const auto [first, last] = std::ranges::unique(all, {}, &Candidate::name);
    all.erase(first, last);
    return all;
}

}  // namespace

namespace pi::alpm {

auto Handle::open() noexcept -> Result<Handle> {
    return pacman_conf::read_checked().and_then([](const auto& config) { return open(config); });
}

auto Handle::open(const pacman_conf::Config& config) noexcept -> Result<Handle> {
    alpm_errno_t err{};
    Raw raw(alpm_initialize(config.root_dir.c_str(), config.db_path.c_str(), &err), &alpm_release);
    if (!raw) {
        return make_error(ErrorCode::FileIo, FMT_COMPILE("open {} (root {}): {}"),
            config.db_path, config.root_dir, alpm_strerror(err));
    }

    if (auto result = configure_repositories(raw.get(), config); !result) {
        return std::unexpected(result.error());
    }

    if (auto result = configure_architectures(raw.get(), config.architectures); !result) {
        return std::unexpected(result.error());
    }

    for (const auto& [name, values, add] : kStringOptions) {
        for (const auto& value : config.*values) {
            if (add(raw.get(), value.c_str()) != 0) {
                return option_error(raw.get(), name, value);
            }
        }
    }

    for (const auto& spec : config.assume_installed) {
        const auto dep = detail::parse_dependency(spec);
        if (!valid_assumption(dep.get())) {
            return make_error(ErrorCode::InvalidArgument, FMT_COMPILE("invalid AssumeInstalled '{}'"), spec);
        }

        if (alpm_option_add_assumeinstalled(raw.get(), dep.get()) != 0) {
            return option_error(raw.get(), "AssumeInstalled", spec);
        }
    }

    return Handle{std::move(raw), config.hold_pkg};
}

void Handle::for_each_package(std::function_ref<void(const PackageView&)> visit) const {
    auto* handle = m_raw.get();
    auto listed  = winners(alpm_get_syncdbs(handle));

    std::vector<alpm_pkg_t*> foreign;
    detail::for_each_item<alpm_pkg_t>(alpm_db_get_pkgcache(alpm_get_localdb(handle)), [&](alpm_pkg_t* installed) {
        const std::string_view name = alpm_pkg_get_name(installed);
        const auto repo             = std::ranges::lower_bound(listed, name, {}, &Candidate::name);
        if (repo != listed.end() && repo->name == name) {
            repo->installed = installed;
        } else {
            foreign.push_back(installed);
        }
    });

    std::ranges::sort(listed, {}, &Candidate::order);
    for (const auto& entry : listed) {
        auto view = view_of(entry.pkg, alpm_db_get_name(alpm_pkg_get_db(entry.pkg)));
        if (entry.installed != nullptr) {
            view.installed_version = alpm_pkg_get_version(entry.installed);
            view.installed_repo    = detail::installed_repo(entry.installed);
            view.install_date      = alpm_pkg_get_installdate(entry.installed);
            // held back when the installed package or its update is ignored, which
            // matters when a new version joins an ignored group
            view.ignored    = alpm_pkg_should_ignore(handle, entry.installed) != 0 || alpm_pkg_should_ignore(handle, entry.pkg) != 0;
            view.upgradable = !view.ignored && vercmp(alpm_pkg_get_version(entry.installed), alpm_pkg_get_version(entry.pkg)) < 0;
        }
        visit(view);
    }

    for (auto* pkg : foreign) {
        auto view              = view_of(pkg, kLocal);
        view.installed_version = view.version;
        view.installed_repo    = detail::installed_repo(pkg);
        view.install_date      = alpm_pkg_get_installdate(pkg);
        view.ignored           = alpm_pkg_should_ignore(handle, pkg) != 0;
        visit(view);
    }
}

auto Handle::sources(std::string_view name) const -> std::vector<SourceVersion> {
    const std::string key{name};
    std::vector<SourceVersion> found;
    detail::for_each_item<alpm_db_t>(alpm_get_syncdbs(m_raw.get()), [&](alpm_db_t* db) {
        if (auto* pkg = alpm_db_get_pkg(db, key.c_str())) {
            found.push_back({.repo = detail::text_of(alpm_db_get_name(db)), .version = detail::text_of(alpm_pkg_get_version(pkg))});
        }
    });
    if (found.size() > 1) {
        // the views point at libalpm's strings, so they end in '\0' as vercmp expects
        auto* newest = &found.front();
        for (auto& entry : found | std::views::drop(1)) {
            if (vercmp(entry.version.data(), newest->version.data()) > 0) {
                newest = &entry;
            }
        }
        newest->newest = true;
    }
    return found;
}

auto Handle::unsatisfied(std::span<const std::string> depends) const -> std::vector<std::string> {
    auto* handle    = m_raw.get();
    auto* local     = alpm_get_localdb(handle);
    auto* installed = alpm_db_get_pkgcache(local);
    auto* sync      = alpm_get_syncdbs(handle);

    const auto satisfied = [&](const std::string& depend) {
        if (depend.find_first_of("<>=") == std::string::npos && alpm_db_get_pkg(local, depend.c_str())) {
            return true;
        }

        if (alpm_find_satisfier(installed, depend.c_str()) || alpm_find_dbs_satisfier(handle, sync, depend.c_str())) {
            return true;
        }

        if (!alpm_option_get_assumeinstalled(handle)) {
            return false;
        }

        const auto dep = detail::parse_dependency(depend);
        return dep && detail::assumed_installed(handle, *dep);
    };

    std::vector<std::string> missing;
    std::ranges::remove_copy_if(depends, std::back_inserter(missing), satisfied);
    return missing;
}

auto vercmp(const char* lhs, const char* rhs) noexcept -> std::int32_t {
    return alpm_pkg_vercmp(lhs, rhs);
}

}  // namespace pi::alpm

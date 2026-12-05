// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "alpm_compat.hpp"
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
#include <ranges>      // for ranges::*
#include <vector>      // for vector

namespace {

auto add_architecture(alpm_handle_t* handle, const char* arch) -> pi::Result<void> {
    if (alpm_option_add_architecture(handle, arch) != 0) {
        return pi::make_error(pi::ErrorCode::InvalidArgument, FMT_COMPILE("Architecture '{}': {}"), arch, alpm_strerror(alpm_errno(handle)));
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

struct Candidate final {
    std::string_view name;
    std::size_t order{};
    alpm_pkg_t* pkg{};
    alpm_pkg_t* installed{};
};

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

auto Handle::open(const pacman_conf::Config& config) noexcept -> Result<Handle> {
    alpm_errno_t err{};
    Raw raw(alpm_initialize("/", config.db_path.c_str(), &err), &alpm_release);
    if (!raw) {
        return std::unexpected(Error{.code = ErrorCode::FileIo, .context = alpm_strerror(err)});
    }
    for (const auto& repo : config.repos) {
        alpm_register_syncdb(raw.get(), repo.c_str(), ALPM_SIG_USE_DEFAULT);
    }

    if (auto result = configure_architectures(raw.get(), config.architectures); !result) {
        return std::unexpected(result.error());
    }
    // let libalpm match the names, patterns and groups the way pacman does
    for (const auto& pattern : config.ignore_pkg) {
        alpm_option_add_ignorepkg(raw.get(), pattern.c_str());
    }
    for (const auto& group : config.ignore_group) {
        alpm_option_add_ignoregroup(raw.get(), group.c_str());
    }
    return Handle{std::move(raw)};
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
        view.ignored           = alpm_pkg_should_ignore(handle, pkg) != 0;
        visit(view);
    }
}

auto Handle::unsatisfied(std::span<const std::string> depends) const -> std::vector<std::string> {
    auto* handle    = m_raw.get();
    auto* installed = alpm_db_get_pkgcache(alpm_get_localdb(handle));
    auto* sync      = alpm_get_syncdbs(handle);

    return depends | std::ranges::views::filter([&](const std::string& depend) {
        return alpm_find_satisfier(installed, depend.c_str()) == nullptr
            && alpm_find_dbs_satisfier(handle, sync, depend.c_str()) == nullptr;
    }) | std::ranges::to<std::vector<std::string>>();
}

auto vercmp(const char* lhs, const char* rhs) noexcept -> std::int32_t {
    return alpm_pkg_vercmp(lhs, rhs);
}

}  // namespace pi::alpm

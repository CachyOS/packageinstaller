// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpm_depends.hpp"
#include "pi/alpm.hpp"
#include "pi/names.hpp"

#include <fnmatch.h>

#include <cstdlib>

#include <algorithm>      // for none_of
#include <memory>         // for unique_ptr
#include <ranges>         // for ranges::*
#include <unordered_set>  // for unordered_set

#include <fmt/compile.h>
#include <fmt/format.h>

namespace {

using pi::alpm::detail::for_each_item;
using Packages = std::unique_ptr<alpm_list_t, decltype(&alpm_list_free)>;

struct Preview {
    alpm_handle_t* handle{nullptr};
    bool started{};

    ~Preview() {
        alpm_option_set_questioncb(handle, nullptr, nullptr);
        if (started && handle) {
            alpm_trans_release(handle);
        }
    }
};

void answer(/* data */ void*, alpm_question_t* question) noexcept {
    // NOTE: that is cb from alpm
    question->any.answer = question->type == ALPM_QUESTION_INSTALL_IGNOREPKG
        || question->type == ALPM_QUESTION_CONFLICT_PKG || question->type == ALPM_QUESTION_REPLACE_PKG;
}

auto expression(alpm_depend_t dep) noexcept {
    dep.desc = nullptr;
    return std::unique_ptr<char, decltype(&std::free)>{alpm_dep_compute_string(&dep), std::free};
}

auto prepare_error(alpm_errno_t code, alpm_list_t* data) noexcept {
    pi::alpm::PlanError failure{{pi::ErrorCode::InvalidArgument, alpm_strerror(code)}};

    auto& message = failure.error.context;
    if (code == ALPM_ERR_UNSATISFIED_DEPS) {
        for_each_item<alpm_depmissing_t>(data, [&](auto* missing) {
            const auto spec = expression(*missing->depend);
            message += fmt::format(FMT_COMPILE("\n{} requires {}"), missing->target, spec ? spec.get() : missing->depend->name);

            if (missing->causingpkg) {
                message += fmt::format(FMT_COMPILE(" ({})"), missing->causingpkg);
                if (!std::ranges::contains(failure.blocked, missing->causingpkg)) {
                    failure.blocked.emplace_back(missing->causingpkg);
                }
                if (!std::ranges::contains(failure.dependents, missing->target)) {
                    failure.dependents.emplace_back(missing->target);
                }
            }
            alpm_depmissing_free(missing);
        });
    } else if (code == ALPM_ERR_CONFLICTING_DEPS) {
        for_each_item<alpm_conflict_t>(data, [&](auto* conflict) {
            message += fmt::format(FMT_COMPILE("\n{} conflicts with {}"), alpm_pkg_get_name(conflict->package1), alpm_pkg_get_name(conflict->package2));
            alpm_conflict_free(conflict);
        });
    } else if (code == ALPM_ERR_PKG_INVALID_ARCH) {
        alpm_list_free_inner(data, std::free);
    }
    alpm_list_free(data);
    return std::unexpected{std::move(failure)};
}

auto optionals(alpm_handle_t* handle, std::span<alpm_pkg_t* const> roots, std::span<const std::string> addons) noexcept {
    using Optional = pi::alpm::Plan::Optional;

    std::vector<Optional> result;
    if (std::ranges::none_of(roots, alpm_pkg_get_optdepends)) {
        return result;
    }

    auto* add    = alpm_trans_get_add(handle);
    auto* remove = alpm_trans_get_remove(handle);
    auto* sync   = alpm_get_syncdbs(handle);
    auto* kept   = alpm_list_copy(add);
    for_each_item<alpm_pkg_t>(alpm_db_get_pkgcache(alpm_get_localdb(handle)), [&](auto* pkg) {
        const auto* name = alpm_pkg_get_name(pkg);
        if (!alpm_pkg_find(add, name) && !alpm_pkg_find(remove, name)) {
            kept = alpm_list_add(kept, pkg);
        }
    });

    const Packages packages{kept, alpm_list_free};

    for (auto* pkg : roots) {
        for_each_item<alpm_depend_t>(alpm_pkg_get_optdepends(pkg), [&](auto* dep) {
            const auto spec = expression(*dep);
            if (!spec || pi::alpm::detail::assumed_installed(handle, *dep)) {
                return;
            }

            auto* provider = alpm_find_satisfier(kept, spec.get());
            if (provider && (std::ranges::contains(roots, provider) || !std::ranges::contains(addons, alpm_pkg_get_name(provider)))) {
                return;
            }
            if (!provider) {
                provider = alpm_find_dbs_satisfier(handle, sync, spec.get());
            }
            // just make sure the order is same as pacman expects
            if (provider) {
                const auto* name = alpm_pkg_get_name(provider);
                if (pi::utils::is_package_name(name) && !alpm_pkg_find(remove, name) && !std::ranges::contains(result, name, &Optional::name)
                    && alpm_find_dbs_satisfier(handle, sync, name) == provider) {
                    const auto* description = dep->desc && *dep->desc ? dep->desc : alpm_pkg_get_desc(provider);
                    result.emplace_back(name, description ? description : "");
                }
            }
        });
    }
    return result;
}

/// The package `name` of the sync repository `repo`, or nullptr when either is missing.
auto repo_package(alpm_list_t* syncs, std::string_view repo, const char* name) noexcept -> alpm_pkg_t* {
    alpm_pkg_t* found = nullptr;
    for_each_item<alpm_db_t>(syncs, [&](alpm_db_t* db) {
        if (found == nullptr && repo == alpm_db_get_name(db)) {
            found = alpm_db_get_pkg(db, name);
        }
    });
    return found;
}

}  // namespace

namespace pi::alpm {

auto Handle::plan(Operation op, std::span<const std::string> targets, std::span<const std::string> addons) noexcept -> PlanResult {
    // an install may name its repository as "repo/name", everything else is a plain name
    const auto valid_target = op == Operation::Install ? utils::is_repo_target : utils::is_package_name;
    if ((op == Operation::Upgrade) != targets.empty() || (op != Operation::Install && !addons.empty())
        || !std::ranges::all_of(targets, valid_target) || !std::ranges::all_of(addons, utils::is_package_name)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid transaction targets");
    }

    auto* handle     = m_raw.get();
    const auto error = [&] { return make_error(ErrorCode::Unknown, alpm_strerror(alpm_errno(handle))); };
    // noconfirm accepts ignored targets during both group and individual lookup.
    if (alpm_option_set_questioncb(handle, answer, nullptr) != 0) {
        return error();
    }

    Preview preview{handle};
    auto* local = alpm_get_localdb(handle);
    auto* sync  = alpm_get_syncdbs(handle);
    std::unordered_set<std::string_view> requested;
    std::vector<alpm_pkg_t*> packages;
    const auto include = [&](alpm_pkg_t* pkg) {
        if (requested.insert(alpm_pkg_get_name(pkg)).second) {
            packages.push_back(pkg);
        }
    };

    // resolve groups before filters out current targets
    for (const auto& name : targets) {
        const auto* key = name.c_str();
        // "repo/name" installs the version of that repository, like pacman -S repo/name
        if (const auto slash = name.find('/'); op == Operation::Install && slash != std::string::npos) {
            if (auto* pkg = repo_package(sync, std::string_view{name}.substr(0, slash), key + slash + 1)) {
                include(pkg);
            } else {
                return make_error(ErrorCode::NotFound, fmt::format(FMT_COMPILE("{}: {}"), name, alpm_strerror(ALPM_ERR_PKG_NOT_FOUND)));
            }
            continue;
        }
        auto* pkg = op == Operation::Remove ? alpm_db_get_pkg(local, key)
                                            : alpm_find_dbs_satisfier(handle, sync, key);
        if (pkg) {
            include(pkg);
        } else if (op == Operation::Remove && alpm_db_get_group(local, key)) {
            detail::for_each_item<alpm_pkg_t>(alpm_db_get_group(local, key)->packages, include);
        } else if (const Packages group{op == Operation::Install ? alpm_find_group_pkgs(sync, key) : nullptr, alpm_list_free}; group) {
            detail::for_each_item<alpm_pkg_t>(group.get(), include);
        } else {
            return make_error(ErrorCode::NotFound, fmt::format(FMT_COMPILE("{}: {}"), name, alpm_strerror(ALPM_ERR_PKG_NOT_FOUND)));
        }
    }
    const auto roots = packages.size();
    for (const auto& name : addons) {
        auto* pkg = alpm_find_dbs_satisfier(handle, sync, name.c_str());
        if (!pkg) {
            return make_error(ErrorCode::NotFound, fmt::format(FMT_COMPILE("{}: {}"), name, alpm_strerror(ALPM_ERR_PKG_NOT_FOUND)));
        }
        include(pkg);
    }

    std::int32_t flags = ALPM_TRANS_FLAG_NOLOCK;
    if (op == Operation::Remove) {
        flags |= ALPM_TRANS_FLAG_RECURSE;
    } else if (op == Operation::Install) {
        flags |= ALPM_TRANS_FLAG_NEEDED;
    }
    if (alpm_trans_init(handle, flags) != 0) {
        return error();
    }

    preview.started = true;
    if (op == Operation::Upgrade && alpm_sync_sysupgrade(handle, 0) != 0) {
        return error();
    }
    for (auto* pkg : packages) {
        if ((op == Operation::Remove ? alpm_remove_pkg(handle, pkg) : alpm_add_pkg(handle, pkg)) != 0) {
            return error();
        }
    }

    alpm_list_t* data{};
    if (alpm_trans_prepare(handle, &data) != 0) {
        return prepare_error(alpm_errno(handle), data);
    }

    Plan plan;
    for (auto* node = alpm_trans_get_remove(handle); node; node = node->next) {
        auto* pkg        = static_cast<alpm_pkg_t*>(node->data);
        const auto* name = alpm_pkg_get_name(pkg);
        if (op == Operation::Install && requested.contains(name)) {
            return make_error(ErrorCode::InvalidArgument, fmt::format(FMT_COMPILE("Conflicting target: {}"), name));
        }
        if (std::ranges::any_of(m_held, [name](const auto& pattern) { return fnmatch(pattern.c_str(), name, 0) == 0; })) {
            return make_error(ErrorCode::PermissionDenied, fmt::format(FMT_COMPILE("HoldPkg: {}"), name));
        }
        // removals
        plan.remove.emplace_back(name, alpm_pkg_get_version(pkg), requested.contains(name), true);
    }

    // installations
    auto* add = alpm_trans_get_add(handle);
    detail::for_each_item<alpm_pkg_t>(add, [&](auto* pkg) {
        const auto* name = alpm_pkg_get_name(pkg);
        plan.add.emplace_back(name, alpm_pkg_get_version(pkg), requested.contains(name), alpm_db_get_pkg(local, name) != nullptr);
        plan.download_size += alpm_pkg_download_size(pkg);
    });

    // optionals
    if (op == Operation::Install) {
        for (const auto name : requested) {
            if (!alpm_pkg_find(add, name.data()) && !alpm_db_get_pkg(local, name.data())) {
                return make_error(ErrorCode::InvalidArgument, fmt::format(FMT_COMPILE("Conflicting target: {}"), name));
            }
        }
        plan.optionals = optionals(handle, std::span{packages}.first(roots), addons);
    }
    return plan;
}

}  // namespace pi::alpm

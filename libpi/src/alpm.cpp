// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/alpm.hpp"
#include "alpm_compat.hpp"
#include "alpm_depends.hpp"
#include "pi/ranges_utils.hpp"
#include "pi/string_utils.hpp"

#include <cstddef>  // for size_t
#include <cstdlib>  // for free
#include <cstring>  // for strcmp, strerror

#if !defined(PI_HAVE_ALPM_PHYSICAL_ARCHS) || !PI_HAVE_ALPM_PHYSICAL_ARCHS
#include <cerrno>  // for errno
#include <sys/utsname.h>
#endif

#include <algorithm>      // for all_of, any_of, contains, find_if, lower_bound, sort, stable_sort, unique
#include <flat_set>       // for flat_set
#include <functional>     // for function_ref, greater, less
#include <iterator>       // for back_inserter
#include <ranges>         // for ranges::*
#include <unordered_map>  // for unordered_map
#include <vector>         // for vector

namespace {

using pi::alpm::detail::for_each_item;
using pi::pacman_conf::Config;
using pi::utils::view_or_empty;

using TransGuard    = std::unique_ptr<alpm_handle_t, decltype(&alpm_trans_release)>;
using AlpmList      = std::unique_ptr<alpm_list_t, decltype(&alpm_list_free)>;
using UniqueCString = std::unique_ptr<char, decltype(&std::free)>;
using CapMap        = std::unordered_map<std::string_view, std::vector<alpm_pkg_t*>>;
using ConflictMap   = std::unordered_map<std::string_view, std::vector<std::pair<alpm_pkg_t*, const alpm_depend_t*>>>;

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

auto pkg_satisfies(alpm_pkg_t* pkg, const alpm_depend_t* dep) noexcept -> bool {
    if (pkg == nullptr || dep == nullptr || dep->name == nullptr) {
        return false;
    }
    alpm_list_t single{.data = pkg, .prev = &single, .next = nullptr};
    if (dep->mod == ALPM_DEP_MOD_ANY) {
        return alpm_find_satisfier(&single, dep->name) != nullptr;
    }
    const UniqueCString dep_str(alpm_dep_compute_string(dep), &std::free);
    return dep_str && alpm_find_satisfier(&single, dep_str.get()) != nullptr;
}

auto find_exact_sync_pkg(alpm_list_t* sync, const char* name) noexcept -> alpm_pkg_t* {
    alpm_pkg_t* found = nullptr;
    if (name != nullptr) {
        for_each_item<alpm_db_t>(sync, [&](alpm_db_t* db) {
            if (found == nullptr) {
                found = alpm_db_get_pkg(db, name);
            }
        });
    }
    return found;
}

auto find_matching_pkg(std::span<alpm_pkg_t* const> candidates, const alpm_depend_t* dep) noexcept -> alpm_pkg_t* {
    const auto name = view_or_empty(dep->name);
    if (const auto it = std::ranges::find_if(candidates, [&](alpm_pkg_t* pkg) {
            return view_or_empty(alpm_pkg_get_name(pkg)) == name && pkg_satisfies(pkg, dep);
        });
        it != candidates.end()) {
        return *it;
    }
    const auto it = std::ranges::find_if(candidates, [&](alpm_pkg_t* pkg) { return pkg_satisfies(pkg, dep); });
    return it != candidates.end() ? *it : nullptr;
}

auto dep_list_contains(alpm_list_t* deps, std::string_view name) noexcept -> bool {
    bool found = false;
    for_each_item<const alpm_depend_t>(deps, [&](const alpm_depend_t* dep) {
        if (!found && dep != nullptr && view_or_empty(dep->name) == name) {
            found = true;
        }
    });
    return found;
}

auto are_variants(alpm_pkg_t* a, alpm_pkg_t* b) noexcept -> bool {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    const auto name_a = view_or_empty(alpm_pkg_get_name(a));
    const auto name_b = view_or_empty(alpm_pkg_get_name(b));
    auto* prov_a      = alpm_pkg_get_provides(a);
    auto* prov_b      = alpm_pkg_get_provides(b);
    if (dep_list_contains(prov_a, name_b) || dep_list_contains(alpm_pkg_get_replaces(a), name_b)
        || dep_list_contains(prov_b, name_a) || dep_list_contains(alpm_pkg_get_replaces(b), name_a)) {
        return true;
    }
    bool shared = false;
    for_each_item<const alpm_depend_t>(prov_a, [&](const alpm_depend_t* dep) {
        if (!shared && dep != nullptr && dep->name != nullptr && dep_list_contains(prov_b, dep->name)) {
            shared = true;
        }
    });
    return shared;
}

void index_capabilities(CapMap& by_cap, alpm_pkg_t* pkg) {
    by_cap[view_or_empty(alpm_pkg_get_name(pkg))].push_back(pkg);
    for_each_item<const alpm_depend_t>(alpm_pkg_get_provides(pkg), [&](const alpm_depend_t* prov) {
        if (prov != nullptr && prov->name != nullptr) {
            by_cap[prov->name].push_back(pkg);
        }
    });
}

auto lookup_caps(const CapMap& map, std::string_view key) noexcept -> std::span<alpm_pkg_t* const> {
    const auto it = map.find(key);
    return it == map.end() ? std::span<alpm_pkg_t* const>{} : std::span<alpm_pkg_t* const>{it->second};
}

void populate_conflicts(pi::alpm::PackageView& view, alpm_pkg_t* sync_pkg, const CapMap& installed_by_cap,
    const ConflictMap& installed_conflicts) {
    const auto sync_name = view_or_empty(alpm_pkg_get_name(sync_pkg));
    std::vector<alpm_pkg_t*> matches;
    const auto add_match = [&](alpm_pkg_t* local_pkg) {
        if (view_or_empty(alpm_pkg_get_name(local_pkg)) != sync_name && !std::ranges::contains(matches, local_pkg)) {
            matches.push_back(local_pkg);
        }
    };

    for_each_item<const alpm_depend_t>(alpm_pkg_get_conflicts(sync_pkg), [&](const alpm_depend_t* conf) {
        if (conf == nullptr || conf->name == nullptr) {
            return;
        }
        for (auto* local_pkg : lookup_caps(installed_by_cap, conf->name)) {
            if (pkg_satisfies(local_pkg, conf)) {
                add_match(local_pkg);
            }
        }
    });

    const auto check_cap = [&](std::string_view cap) {
        const auto it = installed_conflicts.find(cap);
        if (it == installed_conflicts.end()) {
            return;
        }
        for (const auto& [local_pkg, conf] : it->second) {
            if (pkg_satisfies(sync_pkg, conf)) {
                add_match(local_pkg);
            }
        }
    };
    check_cap(sync_name);
    for_each_item<const alpm_depend_t>(alpm_pkg_get_provides(sync_pkg), [&](const alpm_depend_t* prov) {
        if (prov != nullptr && prov->name != nullptr) {
            check_cap(prov->name);
        }
    });

    if (!matches.empty()) {
        view.conflicts_installed.reserve(matches.size());
        for (auto* local_pkg : matches) {
            view.conflicts_installed.push_back(view_or_empty(alpm_pkg_get_name(local_pkg)));
        }
        view.replaces_installed = std::ranges::all_of(matches, [&](alpm_pkg_t* local_pkg) {
            return are_variants(sync_pkg, local_pkg);
        });
    }
}

void populate_optdepends(pi::alpm::PackageView& view, alpm_pkg_t* raw_pkg, const CapMap& installed_by_cap,
    const CapMap& sync_by_cap) {
    auto* opts = alpm_pkg_get_optdepends(raw_pkg);
    if (opts == nullptr) {
        return;
    }
    view.opt_depends.reserve(alpm_list_count(opts));
    for_each_item<const alpm_depend_t>(opts, [&](const alpm_depend_t* opt) {
        if (opt == nullptr || opt->name == nullptr) {
            return;
        }
        auto* local_match = find_matching_pkg(lookup_caps(installed_by_cap, opt->name), opt);
        auto* sync_match  = find_matching_pkg(lookup_caps(sync_by_cap, opt->name), opt);
        auto* best_match  = local_match != nullptr ? local_match : sync_match;

        const auto opt_desc = view_or_empty(opt->desc);
        view.opt_depends.push_back({
            .name         = opt->name,
            .package_name = best_match != nullptr ? view_or_empty(alpm_pkg_get_name(best_match)) : std::string_view{},
            .description  = !opt_desc.empty() ? opt_desc : (best_match != nullptr ? view_or_empty(alpm_pkg_get_desc(best_match)) : std::string_view{}),
            .installed    = local_match != nullptr,
            .available    = sync_match != nullptr,
        });
    });
}

struct QuestionContext final {
    std::vector<pi::alpm::ConflictPair> conflicts{};
    std::vector<std::string> replaced{};
};

void on_question(void* raw_ctx, alpm_question_t* question) {
    auto* ctx = static_cast<QuestionContext*>(raw_ctx);
    switch (question->type) {
    case ALPM_QUESTION_CONFLICT_PKG: {
        const auto* c = question->conflict.conflict;
        if (c != nullptr && c->package1 != nullptr && c->package2 != nullptr
            && alpm_pkg_get_origin(c->package2) == ALPM_PKG_FROM_LOCALDB) {
            question->conflict.remove = 1;
            ctx->conflicts.push_back({
                .incoming         = std::string{view_or_empty(alpm_pkg_get_name(c->package1))},
                .removing         = std::string{view_or_empty(alpm_pkg_get_name(c->package2))},
                .removing_version = std::string{view_or_empty(alpm_pkg_get_version(c->package2))},
                .drop_in          = are_variants(c->package1, c->package2),
            });
        }
        break;
    }
    case ALPM_QUESTION_REPLACE_PKG:
        question->replace.replace = 1;
        if (question->replace.oldpkg != nullptr) {
            ctx->replaced.emplace_back(view_or_empty(alpm_pkg_get_name(question->replace.oldpkg)));
        }
        break;
    case ALPM_QUESTION_INSTALL_IGNOREPKG:
        question->install_ignorepkg.install = 1;
        break;
    case ALPM_QUESTION_SELECT_PROVIDER:
        question->select_provider.use_index = 0;
        break;
    case ALPM_QUESTION_REMOVE_PKGS:
        question->remove_pkgs.skip = 0;
        break;
    default:
        break;
    }
}

void free_prepare_data(alpm_errno_t err, alpm_list_t* data) noexcept {
    if (data == nullptr) {
        return;
    }
    if (err == ALPM_ERR_UNSATISFIED_DEPS) {
        alpm_list_free_inner(data, [](void* p) { alpm_depmissing_free(static_cast<alpm_depmissing_t*>(p)); });
    } else if (err == ALPM_ERR_CONFLICTING_DEPS) {
        alpm_list_free_inner(data, [](void* p) { alpm_conflict_free(static_cast<alpm_conflict_t*>(p)); });
    } else if (err == ALPM_ERR_PKG_INVALID_ARCH) {
        alpm_list_free_inner(data, &std::free);
    }
    alpm_list_free(data);
}

auto add_install_target(alpm_handle_t* handle, alpm_list_t* sync, const std::string& target,
    std::vector<alpm_pkg_t*>* resolved, pi::alpm::PlanError* error) -> bool {
    const auto add_pkg = [&](alpm_pkg_t* pkg) {
        if (alpm_add_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
            if (error != nullptr) {
                *error = {.kind = pi::alpm::PlanErrorKind::AlpmError, .detail = alpm_strerror(alpm_errno(handle))};
            }
            return false;
        }
        if (resolved != nullptr && !std::ranges::contains(*resolved, pkg)) {
            resolved->push_back(pkg);
        }
        return true;
    };

    if (auto* pkg = find_exact_sync_pkg(sync, target.c_str()); pkg != nullptr) {
        return add_pkg(pkg);
    }
    if (const AlpmList group_pkgs(alpm_find_group_pkgs(sync, target.c_str()), &alpm_list_free); group_pkgs) {
        bool ok = true;
        for_each_item<alpm_pkg_t>(group_pkgs.get(), [&](alpm_pkg_t* pkg) { ok = ok && add_pkg(pkg); });
        return ok;
    }
    if (auto* pkg = alpm_find_dbs_satisfier(handle, sync, target.c_str()); pkg != nullptr) {
        return add_pkg(pkg);
    }
    if (error != nullptr) {
        *error = {.kind = pi::alpm::PlanErrorKind::NotFound, .target = target};
    }
    return false;
}

auto resolve_sync_optdep(alpm_handle_t* handle, alpm_list_t* sync, const alpm_depend_t* opt) -> alpm_pkg_t* {
    if (opt == nullptr || opt->name == nullptr) {
        return nullptr;
    }
    if (auto* exact = find_exact_sync_pkg(sync, opt->name); exact != nullptr && pkg_satisfies(exact, opt)) {
        return exact;
    }
    const UniqueCString dep_str(alpm_dep_compute_string(opt), &std::free);
    return dep_str ? alpm_find_dbs_satisfier(handle, sync, dep_str.get()) : nullptr;
}

auto build_prepare_error(alpm_handle_t* handle, pi::alpm::PlanOp op, std::span<const std::string> targets,
    const QuestionContext& ctx, alpm_list_t* data) -> pi::alpm::PlanError {
    const alpm_errno_t err = alpm_errno(handle);
    const auto release     = [err](alpm_list_t* list) { free_prepare_data(err, list); };
    const std::unique_ptr<alpm_list_t, decltype(release)> guard(data, release);

    pi::alpm::PlanError out;
    if (err == ALPM_ERR_UNSATISFIED_DEPS && data != nullptr) {
        for_each_item<const alpm_depmissing_t>(data, [&](const alpm_depmissing_t* miss) {
            if (miss == nullptr) {
                return;
            }
            const std::string target_name{view_or_empty(miss->target)};
            if (miss->causingpkg != nullptr || op == pi::alpm::PlanOp::Remove) {
                if (op == pi::alpm::PlanOp::Remove) {
                    if (miss->causingpkg != nullptr && !std::ranges::contains(out.blocked_removals, miss->causingpkg)) {
                        out.blocked_removals.emplace_back(miss->causingpkg);
                    }
                } else if (out.causing_removing.empty()) {
                    const auto causing = view_or_empty(miss->causingpkg);
                    if (const auto* match = pi::utils::find_if_ptr(ctx.conflicts, [&](const auto& c) {
                            return c.removing == causing || c.incoming == causing;
                        })) {
                        out.causing_removing = match->removing;
                        out.causing_incoming = match->incoming;
                    } else {
                        out.causing_removing = std::string{causing};
                        if (op == pi::alpm::PlanOp::Install && !targets.empty()) {
                            out.causing_incoming = targets.front();
                        }
                    }
                }
                if (!std::ranges::contains(out.dependents, target_name)) {
                    out.dependents.push_back(target_name);
                }
            } else {
                const UniqueCString dep_str(miss->depend != nullptr ? alpm_dep_compute_string(miss->depend) : nullptr, &std::free);
                auto pair = std::pair{target_name, std::string{view_or_empty(dep_str.get())}};
                if (!std::ranges::contains(out.pairs, pair)) {
                    out.pairs.push_back(std::move(pair));
                }
            }
        });

        if (op == pi::alpm::PlanOp::Remove && !out.dependents.empty()) {
            out.kind = pi::alpm::PlanErrorKind::RemoveBlocked;
            return out;
        }
        if (!out.causing_removing.empty() && !out.dependents.empty()) {
            out.kind = pi::alpm::PlanErrorKind::ConflictBlocked;
            return out;
        }
        if (!out.pairs.empty()) {
            out.kind = pi::alpm::PlanErrorKind::MissingDeps;
            return out;
        }
    } else if (err == ALPM_ERR_CONFLICTING_DEPS && data != nullptr) {
        for_each_item<const alpm_conflict_t>(data, [&](const alpm_conflict_t* conflict) {
            if (conflict == nullptr || conflict->package1 == nullptr || conflict->package2 == nullptr) {
                return;
            }
            auto pair = std::pair{std::string{view_or_empty(alpm_pkg_get_name(conflict->package1))},
                std::string{view_or_empty(alpm_pkg_get_name(conflict->package2))}};
            if (!std::ranges::contains(out.pairs, pair)) {
                out.pairs.push_back(std::move(pair));
            }
        });
        if (!out.pairs.empty()) {
            out.kind = pi::alpm::PlanErrorKind::ConflictingTargets;
            return out;
        }
    }

    return {.kind = pi::alpm::PlanErrorKind::AlpmError, .detail = alpm_strerror(err)};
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

    return Handle{std::move(raw)};
}

void Handle::for_each_package(std::function_ref<void(const PackageView&)> visit) const {
    auto* handle = m_raw.get();
    auto listed  = winners(alpm_get_syncdbs(handle));

    CapMap sync_by_cap;
    CapMap installed_by_cap;
    ConflictMap installed_conflicts;

    std::vector<alpm_pkg_t*> foreign;
    detail::for_each_item<alpm_pkg_t>(alpm_db_get_pkgcache(alpm_get_localdb(handle)), [&](alpm_pkg_t* installed) {
        const std::string_view name = alpm_pkg_get_name(installed);
        const auto repo             = std::ranges::lower_bound(listed, name, {}, &Candidate::name);
        if (repo != listed.end() && repo->name == name) {
            repo->installed = installed;
        } else {
            foreign.push_back(installed);
        }
        index_capabilities(installed_by_cap, installed);
        detail::for_each_item<const alpm_depend_t>(alpm_pkg_get_conflicts(installed), [&](const alpm_depend_t* conf) {
            if (conf != nullptr && conf->name != nullptr) {
                installed_conflicts[conf->name].emplace_back(installed, conf);
            }
        });
    });

    std::ranges::sort(listed, {}, &Candidate::order);
    for (const auto& entry : listed) {
        index_capabilities(sync_by_cap, entry.pkg);
    }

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
        } else {
            populate_conflicts(view, entry.pkg, installed_by_cap, installed_conflicts);
        }
        populate_optdepends(view, entry.pkg, installed_by_cap, sync_by_cap);
        visit(view);
    }

    for (auto* pkg : foreign) {
        auto view              = view_of(pkg, kLocal);
        view.installed_version = view.version;
        view.installed_repo    = detail::installed_repo(pkg);
        view.install_date      = alpm_pkg_get_installdate(pkg);
        view.ignored           = alpm_pkg_should_ignore(handle, pkg) != 0;
        populate_optdepends(view, pkg, installed_by_cap, sync_by_cap);
        visit(view);
    }
}

auto Handle::discover_optionals(std::span<const std::string> targets,
    std::span<const std::string> companions) const -> std::vector<OptionalCandidate> {
    std::vector<OptionalCandidate> out;
    auto* handle = m_raw.get();

    QuestionContext ctx;
    alpm_option_set_questioncb(handle, &on_question, &ctx);
    const auto reset_cb = [](alpm_handle_t* h) { alpm_option_set_questioncb(h, nullptr, nullptr); };
    const std::unique_ptr<alpm_handle_t, decltype(reset_cb)> cb_guard(handle, reset_cb);

    if (alpm_trans_init(handle, ALPM_TRANS_FLAG_NOLOCK | ALPM_TRANS_FLAG_NEEDED) != 0) {
        return out;
    }
    const TransGuard guard(handle, &alpm_trans_release);

    auto* localdb = alpm_get_localdb(handle);
    auto* sync    = alpm_get_syncdbs(handle);

    std::vector<alpm_pkg_t*> target_pkgs;
    for (const auto& target : targets) {
        if (!add_install_target(handle, sync, target, &target_pkgs, nullptr)) {
            return out;
        }
    }

    alpm_list_t* data = nullptr;
    if (alpm_trans_prepare(handle, &data) != 0) {
        free_prepare_data(alpm_errno(handle), data);
        return out;
    }

    auto* add_list = alpm_trans_get_add(handle);
    if (add_list == nullptr) {
        return out;
    }

    const auto pkg_name_cmp = [](const void* a, const void* b) {
        return std::strcmp(alpm_pkg_get_name(static_cast<alpm_pkg_t*>(const_cast<void*>(a))),
            alpm_pkg_get_name(static_cast<alpm_pkg_t*>(const_cast<void*>(b))));
    };
    const AlpmList satisfied(
        alpm_list_join(
            alpm_list_diff(alpm_db_get_pkgcache(localdb), alpm_trans_get_remove(handle), pkg_name_cmp),
            alpm_list_copy(add_list)),
        &alpm_list_free);

    std::unordered_map<std::string, std::size_t> by_name;
    for (const auto& comp : companions) {
        if (std::ranges::contains(targets, comp) || by_name.contains(comp)
            || alpm_find_satisfier(satisfied.get(), comp.c_str()) != nullptr) {
            continue;
        }
        if (auto* sync_pkg = find_exact_sync_pkg(sync, comp.c_str()); sync_pkg != nullptr) {
            by_name.emplace(comp, out.size());
            out.push_back({.name = comp, .description = std::string{view_or_empty(alpm_pkg_get_desc(sync_pkg))}, .companion = true});
        }
    }

    for (auto* target_pkg : target_pkgs) {
        for_each_item<const alpm_depend_t>(alpm_pkg_get_optdepends(target_pkg), [&](const alpm_depend_t* opt) {
            if (opt == nullptr || opt->name == nullptr) {
                return;
            }
            const UniqueCString dep_str(alpm_dep_compute_string(opt), &std::free);
            if (!dep_str || alpm_find_satisfier(satisfied.get(), dep_str.get()) != nullptr) {
                return;
            }
            auto* sync_pkg = resolve_sync_optdep(handle, sync, opt);
            if (sync_pkg == nullptr) {
                return;
            }
            std::string pkg_name{view_or_empty(alpm_pkg_get_name(sync_pkg))};
            const auto opt_desc = view_or_empty(opt->desc);
            if (const auto it = by_name.find(pkg_name); it != by_name.end()) {
                if (!opt_desc.empty() && out[it->second].companion) {
                    out[it->second].description = std::string{opt_desc};
                }
                return;
            }
            if (std::ranges::contains(targets, pkg_name)) {
                return;
            }
            by_name.emplace(pkg_name, out.size());
            out.push_back({
                .name        = std::move(pkg_name),
                .description = std::string{!opt_desc.empty() ? opt_desc : view_or_empty(alpm_pkg_get_desc(sync_pkg))},
                .companion   = false,
            });
        });
    }

    return out;
}

auto Handle::plan(PlanOp op, std::span<const std::string> targets,
    std::span<const std::string> optional_targets) const -> PlanResult {
    PlanResult result;
    auto* handle = m_raw.get();

    QuestionContext ctx;
    alpm_option_set_questioncb(handle, &on_question, &ctx);
    const auto reset_cb = [](alpm_handle_t* h) { alpm_option_set_questioncb(h, nullptr, nullptr); };
    const std::unique_ptr<alpm_handle_t, decltype(reset_cb)> cb_guard(handle, reset_cb);

    int flags = ALPM_TRANS_FLAG_NOLOCK;
    if (op == PlanOp::Install) {
        flags |= ALPM_TRANS_FLAG_NEEDED;
    } else if (op == PlanOp::Remove) {
        flags |= ALPM_TRANS_FLAG_RECURSE;
    }
    if (alpm_trans_init(handle, flags) != 0) {
        result.error = {.kind = PlanErrorKind::AlpmError, .detail = alpm_strerror(alpm_errno(handle))};
        return result;
    }
    const TransGuard guard(handle, &alpm_trans_release);

    auto* localdb = alpm_get_localdb(handle);
    auto* sync    = alpm_get_syncdbs(handle);

    if (op == PlanOp::Install) {
        for (const auto& target : targets) {
            if (!add_install_target(handle, sync, target, nullptr, &result.error)) {
                return result;
            }
        }
        for (const auto& opt : optional_targets) {
            if (!std::ranges::contains(targets, opt) && !add_install_target(handle, sync, opt, nullptr, &result.error)) {
                return result;
            }
        }
    } else if (op == PlanOp::Remove) {
        for (const auto& target : targets) {
            auto* pkg = alpm_db_get_pkg(localdb, target.c_str());
            if (pkg == nullptr) {
                result.error = {.kind = PlanErrorKind::NotInstalled, .target = target};
                return result;
            }
            if (alpm_remove_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
                result.error = {.kind = PlanErrorKind::AlpmError, .detail = alpm_strerror(alpm_errno(handle))};
                return result;
            }
        }
    } else if (alpm_sync_sysupgrade(handle, 0) != 0) {
        result.error = {.kind = PlanErrorKind::AlpmError, .detail = alpm_strerror(alpm_errno(handle))};
        return result;
    }

    alpm_list_t* data = nullptr;
    if (alpm_trans_prepare(handle, &data) != 0) {
        result.error = build_prepare_error(handle, op, targets, ctx, data);
        return result;
    }

    auto* removed_list = alpm_trans_get_remove(handle);
    if (op == PlanOp::Remove) {
        for_each_item<alpm_pkg_t>(removed_list, [&](alpm_pkg_t* pkg) {
            std::string name{view_or_empty(alpm_pkg_get_name(pkg))};
            const bool requested = std::ranges::contains(targets, name);
            result.items.push_back({
                .name      = std::move(name),
                .version   = std::string{view_or_empty(alpm_pkg_get_version(pkg))},
                .requested = requested,
                .removing  = true,
            });
        });
        std::ranges::stable_sort(result.items, std::greater{}, &PlanItem::requested);
        return result;
    }

    std::flat_set<std::string_view> removed_names;
    for_each_item<alpm_pkg_t>(removed_list, [&](alpm_pkg_t* pkg) {
        removed_names.emplace(view_or_empty(alpm_pkg_get_name(pkg)));
    });

    std::flat_set<std::string, std::less<>> conflict_removing;
    std::flat_set<std::string, std::less<>> conflict_incoming;
    for (const auto& c : ctx.conflicts) {
        if (removed_names.contains(c.removing) && conflict_removing.insert(c.removing).second) {
            conflict_incoming.insert(c.incoming);
            result.conflicts.push_back(c);
            result.items.push_back({.name = c.removing, .version = c.removing_version, .requested = true, .removing = true, .conflict = true});
        }
    }

    for_each_item<alpm_pkg_t>(removed_list, [&](alpm_pkg_t* pkg) {
        const auto name = view_or_empty(alpm_pkg_get_name(pkg));
        if (!conflict_removing.contains(name)) {
            result.replaced.emplace_back(name);
            result.items.push_back({.name = std::string{name}, .version = std::string{view_or_empty(alpm_pkg_get_version(pkg))}, .removing = true});
        }
    });

    const std::flat_set<std::string_view> optional_set(optional_targets.begin(), optional_targets.end());
    const auto priority_of = [&](std::string_view name) {
        return (std::ranges::contains(targets, name) || conflict_incoming.contains(name)) ? 2
            : optional_set.contains(name)                                                 ? 1
                                                                                          : 0;
    };

    const auto added_start = result.items.size();
    std::flat_set<std::string, std::less<>> added_names;
    for_each_item<alpm_pkg_t>(alpm_trans_get_add(handle), [&](alpm_pkg_t* pkg) {
        const char* raw     = alpm_pkg_get_name(pkg);
        const auto name     = view_or_empty(raw);
        const auto sync_ver = view_or_empty(alpm_pkg_get_version(pkg));
        result.download_size += alpm_pkg_download_size(pkg);
        added_names.emplace(name);

        std::string installed_ver;
        if (auto* local_pkg = alpm_db_get_pkg(localdb, raw); local_pkg != nullptr) {
            const auto local_ver = view_or_empty(alpm_pkg_get_version(local_pkg));
            if (vercmp(local_ver.data(), sync_ver.data()) != 0) {
                installed_ver = std::string{local_ver};
            }
        }
        result.items.push_back({
            .name              = std::string{name},
            .version           = std::string{sync_ver},
            .installed_version = std::move(installed_ver),
            .requested         = priority_of(name) > 0,
        });
    });

    if (op == PlanOp::Install) {
        for (const auto& opt : optional_targets) {
            if (!std::ranges::contains(targets, opt) && added_names.contains(opt)
                && !std::ranges::contains(result.added_optionals, opt)) {
                result.added_optionals.push_back(opt);
            }
        }
    }
    std::ranges::stable_sort(result.items.begin() + static_cast<std::ptrdiff_t>(added_start), result.items.end(),
        std::greater{}, [&](const PlanItem& item) { return priority_of(item.name); });

    return result;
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

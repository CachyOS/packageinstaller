// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpmdb.hpp"
#include "qt_utils.hpp"

#include "pi/alpm.hpp"
#include "pi/pacman_conf.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <alpm.h>
#ifndef PI_HAVE_ALPM_PHYSICAL_ARCHS
#include <sys/utsname.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>

using namespace Qt::StringLiterals;

auto Package::source() const -> QString {
    if (foreign()) {
        return u"local"_s;
    }
    return repo.startsWith("cachyos"_L1) ? u"cachyos"_s : u"arch"_s;
}

namespace {

using Handle = std::unique_ptr<alpm_handle_t, decltype(&alpm_release)>;

struct TransGuard {
    alpm_handle_t* handle = nullptr;
    ~TransGuard() {
        if (handle != nullptr) {
            alpm_trans_release(handle);
        }
    }
    TransGuard(const TransGuard&)            = delete;
    TransGuard& operator=(const TransGuard&) = delete;
    explicit TransGuard(alpm_handle_t* h) : handle(h) { }
};

struct ListGuard {
    alpm_list_t* list = nullptr;
    ~ListGuard() { alpm_list_free(list); }
    ListGuard()                            = default;
    ListGuard(const ListGuard&)            = delete;
    ListGuard& operator=(const ListGuard&) = delete;
};

struct CStringDeleter {
    void operator()(char* ptr) const noexcept { std::free(ptr); }
};
using UniqueCString = std::unique_ptr<char, CStringDeleter>;

auto openError(const pi::Error& error) -> QString {
    return QCoreApplication::translate("alpmdb", "Failed to open the pacman database: %1").arg(qt_utils::to_qstring(error.context));
}

pi::pacman_conf::Config configWithOverride(const QString& dbPathOverride) {
    auto config = pi::pacman_conf::read();
    if (!dbPathOverride.isEmpty() && QFileInfo::exists(dbPathOverride + u"/local"_s)
        && QFileInfo::exists(dbPathOverride + u"/sync"_s)) {
        config.db_path = dbPathOverride.toStdString();
    }
    return config;
}

/// A handle with every sync repository registered, in pacman.conf order.
std::expected<Handle, QString> open(const pi::pacman_conf::Config& config) {
    alpm_errno_t err{};
    const char* rootDir = config.root_dir.empty() ? "/" : config.root_dir.c_str();
    Handle handle(alpm_initialize(rootDir, config.db_path.c_str(), &err), &alpm_release);
    if (!handle) {
        return std::unexpected(QCoreApplication::translate("alpmdb", "Failed to open the pacman database: %1")
                .arg(QString::fromUtf8(alpm_strerror(err))));
    }
    const auto addPhysicalArchs = [&] {
#ifdef PI_HAVE_ALPM_PHYSICAL_ARCHS
        alpm_list_t* phys = alpm_option_get_physical_architectures(handle.get());
        for (auto* it = phys; it != nullptr; it = alpm_list_next(it)) {
            alpm_option_add_architecture(handle.get(), static_cast<const char*>(it->data));
        }
        alpm_list_free_inner(phys, std::free);
        alpm_list_free(phys);
#else
        struct utsname un{};
        if (uname(&un) == 0 && un.machine[0] != '\0') {
            alpm_option_add_architecture(handle.get(), un.machine);
        }
#endif
    };
    if (config.architectures.empty()) {
        addPhysicalArchs();
    } else {
        for (const auto& arch : config.architectures) {
            if (arch == "auto") {
                addPhysicalArchs();
            } else {
                alpm_option_add_architecture(handle.get(), arch.c_str());
            }
        }
    }
    for (const auto& dir : config.cache_dirs) {
        alpm_option_add_cachedir(handle.get(), dir.c_str());
    }
    for (const auto& depStr : config.assume_installed) {
        if (auto* dep = alpm_dep_from_string(depStr.c_str()); dep != nullptr) {
            alpm_option_add_assumeinstalled(handle.get(), dep);
            alpm_dep_free(dep);
        }
    }
    for (const auto& repo : config.repos) {
        if (auto* db = alpm_register_syncdb(handle.get(), repo.c_str(), ALPM_SIG_USE_DEFAULT); db != nullptr) {
            if (const auto usage = config.usage_for(repo); usage) {
                alpm_db_set_usage(db, *usage);
            }
        }
    }
    // let libalpm match the names, patterns and groups the way pacman does
    for (const auto& pattern : config.ignore_pkg) {
        alpm_option_add_ignorepkg(handle.get(), pattern.c_str());
    }
    for (const auto& group : config.ignore_group) {
        alpm_option_add_ignoregroup(handle.get(), group.c_str());
    }
    return handle;
}

/// Dependency and licence names repeat across thousands of packages; one copy of each is kept.
using Interned = QSet<QString>;

template <typename T, typename Proj = std::identity>
QStringList toStringList(alpm_list_t* list, Interned& interned, Proj proj = {}) {
    QStringList out;
    out.reserve(static_cast<qsizetype>(alpm_list_count(list)));
    for (auto* it = list; it != nullptr; it = alpm_list_next(it)) {
        out << *interned.insert(QString::fromUtf8(std::invoke(proj, static_cast<T*>(it->data))));
    }
    return out;
}

Package fromAlpm(alpm_pkg_t* pkg, const QString& repo, Interned& interned) {
    Package p;
    p.name         = QString::fromUtf8(alpm_pkg_get_name(pkg));
    p.version      = QString::fromUtf8(alpm_pkg_get_version(pkg));
    p.description  = QString::fromUtf8(alpm_pkg_get_desc(pkg));
    p.url          = QString::fromUtf8(alpm_pkg_get_url(pkg));
    p.repo         = repo;
    p.licenses     = toStringList<const char>(alpm_pkg_get_licenses(pkg), interned);
    p.depends      = toStringList<alpm_depend_t>(alpm_pkg_get_depends(pkg), interned, &alpm_depend_t::name);
    p.installSize  = static_cast<qint64>(alpm_pkg_get_isize(pkg));
    p.downloadSize = static_cast<qint64>(alpm_pkg_get_size(pkg));
    p.title        = p.name;
    p.summary      = p.description;
    return p;
}

bool pkgSatisfies(alpm_pkg_t* pkg, const alpm_depend_t* dep) {
    if (pkg == nullptr || dep == nullptr) {
        return false;
    }
    if (dep->mod == ALPM_DEP_MOD_ANY) {
        if (dep->name == nullptr) {
            return false;
        }
        if (std::strcmp(alpm_pkg_get_name(pkg), dep->name) == 0) {
            return true;
        }
        for (auto* it = alpm_pkg_get_provides(pkg); it != nullptr; it = alpm_list_next(it)) {
            const auto* prov = static_cast<const alpm_depend_t*>(it->data);
            if (prov != nullptr && prov->name != nullptr && std::strcmp(prov->name, dep->name) == 0) {
                return true;
            }
        }
        return false;
    }
    const UniqueCString depStr(alpm_dep_compute_string(dep));
    if (!depStr) {
        return false;
    }
    alpm_list_t* single = alpm_list_add(nullptr, pkg);
    const bool matched  = alpm_find_satisfier(single, depStr.get()) != nullptr;
    alpm_list_free(single);
    return matched;
}

alpm_pkg_t* findExactSyncPkg(alpm_list_t* sync, const char* name) {
    if (name == nullptr) {
        return nullptr;
    }
    for (auto* db = sync; db != nullptr; db = alpm_list_next(db)) {
        if (auto* pkg = alpm_db_get_pkg(static_cast<alpm_db_t*>(db->data), name); pkg != nullptr) {
            return pkg;
        }
    }
    return nullptr;
}

alpm_pkg_t* findMatchingPkg(const QList<alpm_pkg_t*>& candidates, const alpm_depend_t* dep) {
    for (auto* pkg : candidates) {
        if (std::strcmp(alpm_pkg_get_name(pkg), dep->name) == 0 && pkgSatisfies(pkg, dep)) {
            return pkg;
        }
    }
    for (auto* pkg : candidates) {
        if (pkgSatisfies(pkg, dep)) {
            return pkg;
        }
    }
    return nullptr;
}

bool depListContainsName(alpm_list_t* deps, const char* name) {
    for (auto* it = deps; it != nullptr; it = alpm_list_next(it)) {
        const auto* dep = static_cast<const alpm_depend_t*>(it->data);
        if (dep != nullptr && dep->name != nullptr && std::strcmp(dep->name, name) == 0) {
            return true;
        }
    }
    return false;
}

bool areVariants(alpm_pkg_t* a, alpm_pkg_t* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    const char* nameA = alpm_pkg_get_name(a);
    const char* nameB = alpm_pkg_get_name(b);
    if (depListContainsName(alpm_pkg_get_provides(a), nameB)
        || depListContainsName(alpm_pkg_get_replaces(a), nameB)
        || depListContainsName(alpm_pkg_get_provides(b), nameA)
        || depListContainsName(alpm_pkg_get_replaces(b), nameA)) {
        return true;
    }
    alpm_list_t* provA = alpm_pkg_get_provides(a);
    alpm_list_t* provB = alpm_pkg_get_provides(b);
    for (auto* it = provA; it != nullptr; it = alpm_list_next(it)) {
        const auto* dep = static_cast<const alpm_depend_t*>(it->data);
        if (dep != nullptr && dep->name != nullptr && depListContainsName(provB, dep->name)) {
            return true;
        }
    }
    return false;
}

struct QuestionContext {
    QList<alpmdb::ConflictPair> conflicts;
    QStringList replaced;
};

void onQuestion(void* rawCtx, alpm_question_t* question) {
    auto* ctx = static_cast<QuestionContext*>(rawCtx);
    switch (question->type) {
    case ALPM_QUESTION_CONFLICT_PKG: {
        const auto* c = question->conflict.conflict;
        if (c != nullptr && c->package1 != nullptr && c->package2 != nullptr
            && alpm_pkg_get_origin(c->package2) == ALPM_PKG_FROM_LOCALDB) {
            question->conflict.remove = 1;
            ctx->conflicts.push_back({
                .incoming        = QString::fromUtf8(alpm_pkg_get_name(c->package1)),
                .removing        = QString::fromUtf8(alpm_pkg_get_name(c->package2)),
                .removingVersion = QString::fromUtf8(alpm_pkg_get_version(c->package2)),
                .dropIn          = areVariants(c->package1, c->package2),
            });
        }
        break;
    }
    case ALPM_QUESTION_REPLACE_PKG:
        question->replace.replace = 1;
        if (question->replace.oldpkg != nullptr) {
            ctx->replaced << QString::fromUtf8(alpm_pkg_get_name(question->replace.oldpkg));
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

void freePrepareData(alpm_errno_t err, alpm_list_t* data) {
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

bool addInstallTarget(alpm_handle_t* handle, alpm_list_t* sync, const QString& target,
    QList<alpm_pkg_t*>* resolvedSyncPkgs, QString* error) {
    const auto utf8 = target.toUtf8();
    if (auto* pkg = findExactSyncPkg(sync, utf8.constData()); pkg != nullptr) {
        if (alpm_add_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
            if (error != nullptr) {
                *error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
            }
            return false;
        }
        if (resolvedSyncPkgs != nullptr && !resolvedSyncPkgs->contains(pkg)) {
            resolvedSyncPkgs->append(pkg);
        }
        return true;
    }
    if (alpm_list_t* groupPkgs = alpm_find_group_pkgs(sync, utf8.constData()); groupPkgs != nullptr) {
        for (auto* it = groupPkgs; it != nullptr; it = alpm_list_next(it)) {
            auto* pkg = static_cast<alpm_pkg_t*>(it->data);
            if (alpm_add_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
                alpm_list_free(groupPkgs);
                if (error != nullptr) {
                    *error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
                }
                return false;
            }
            if (resolvedSyncPkgs != nullptr && !resolvedSyncPkgs->contains(pkg)) {
                resolvedSyncPkgs->append(pkg);
            }
        }
        alpm_list_free(groupPkgs);
        return true;
    }
    if (auto* pkg = alpm_find_dbs_satisfier(handle, sync, utf8.constData()); pkg != nullptr) {
        if (alpm_add_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
            if (error != nullptr) {
                *error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
            }
            return false;
        }
        if (resolvedSyncPkgs != nullptr && !resolvedSyncPkgs->contains(pkg)) {
            resolvedSyncPkgs->append(pkg);
        }
        return true;
    }
    if (error != nullptr) {
        *error = QCoreApplication::translate("Transaction", "Package “%1” was not found in the repositories.").arg(target);
    }
    return false;
}

QString formatDependentsList(const QStringList& dependents) {
    const auto shown = dependents.mid(0, 8).join(u", "_s);
    return dependents.size() > 8 ? QCoreApplication::translate("Transaction", "%1, …").arg(shown) : shown;
}

QString formatPrepareError(alpm_handle_t* handle, alpmdb::PlanOp op, const QStringList& targets,
    const QuestionContext& ctx, alpm_list_t* data) {
    const alpm_errno_t err = alpm_errno(handle);
    if (err == ALPM_ERR_UNSATISFIED_DEPS && data != nullptr) {
        QStringList dependents;
        QStringList missingLines;
        QString causingIncoming;
        QString causingRemoving;

        for (auto* it = data; it != nullptr; it = alpm_list_next(it)) {
            const auto* miss = static_cast<const alpm_depmissing_t*>(it->data);
            if (miss == nullptr) {
                continue;
            }
            const auto targetName = QString::fromUtf8(miss->target);
            if (miss->causingpkg != nullptr) {
                if (causingRemoving.isEmpty()) {
                    const auto causing = QString::fromUtf8(miss->causingpkg);
                    for (const auto& c : ctx.conflicts) {
                        if (c.removing == causing) {
                            causingRemoving = c.removing;
                            causingIncoming = c.incoming;
                            break;
                        }
                        if (c.incoming == causing) {
                            causingIncoming = c.incoming;
                            causingRemoving = c.removing;
                            break;
                        }
                    }
                    if (causingRemoving.isEmpty()) {
                        causingRemoving = causing;
                        if (op == alpmdb::PlanOp::Install && !targets.isEmpty()) {
                            causingIncoming = targets.front();
                        }
                    }
                }
                if (!dependents.contains(targetName)) {
                    dependents << targetName;
                }
            } else if (op == alpmdb::PlanOp::Remove) {
                if (!dependents.contains(targetName)) {
                    dependents << targetName;
                }
            } else {
                const UniqueCString depStr(miss->depend != nullptr ? alpm_dep_compute_string(miss->depend) : nullptr);
                const auto depText = depStr ? QString::fromUtf8(depStr.get()) : QString();
                if (op == alpmdb::PlanOp::Upgrade) {
                    missingLines << QCoreApplication::translate("Transaction",
                        "The system cannot be updated yet: “%1” requires %2.")
                                        .arg(targetName, depText);
                } else {
                    missingLines << QCoreApplication::translate("Transaction",
                        "“%1” requires %2, which is not available in the repositories.")
                                        .arg(targetName, depText);
                }
            }
        }
        freePrepareData(err, data);

        if (op == alpmdb::PlanOp::Remove && !dependents.isEmpty()) {
            const auto total = static_cast<int>(dependents.size());
            const auto shown = dependents.mid(0, 8).join(u", "_s);
            return QCoreApplication::translate("Transaction", "%1 cannot be removed: %n installed package(s) depend on it.", nullptr, total)
                       .arg(targets.join(u", "_s))
                + u'\n'
                + (total > 8 ? QCoreApplication::translate("Transaction", "Among them: %1, …").arg(shown)
                             : QCoreApplication::translate("Transaction", "Needed by: %1").arg(shown));
        }
        if (!causingRemoving.isEmpty() && !dependents.isEmpty()) {
            const auto shown = formatDependentsList(dependents);
            if (causingIncoming.isEmpty()) {
                return QCoreApplication::translate("Transaction",
                    "The operation cannot continue because removing “%1” would break a dependency needed by: %2.")
                    .arg(causingRemoving, shown);
            }
            if (op == alpmdb::PlanOp::Upgrade) {
                return QCoreApplication::translate("Transaction",
                    "The system cannot be updated yet because “%1” conflicts with “%2”, which is needed by: %3.")
                    .arg(causingIncoming, causingRemoving, shown);
            }
            return QCoreApplication::translate("Transaction",
                "“%1” cannot be installed because it conflicts with “%2”, which is needed by: %3.")
                .arg(causingIncoming, causingRemoving, shown);
        }
        if (!missingLines.isEmpty()) {
            missingLines.removeDuplicates();
            return missingLines.join(u'\n');
        }
    } else if (err == ALPM_ERR_CONFLICTING_DEPS && data != nullptr) {
        QStringList lines;
        for (auto* it = data; it != nullptr; it = alpm_list_next(it)) {
            const auto* conflict = static_cast<const alpm_conflict_t*>(it->data);
            if (conflict == nullptr || conflict->package1 == nullptr || conflict->package2 == nullptr) {
                continue;
            }
            lines << QCoreApplication::translate("Transaction",
                "“%1” and “%2” conflict with each other and cannot be installed together.")
                         .arg(QString::fromUtf8(alpm_pkg_get_name(conflict->package1)),
                             QString::fromUtf8(alpm_pkg_get_name(conflict->package2)));
        }
        freePrepareData(err, data);
        if (!lines.isEmpty()) {
            lines.removeDuplicates();
            return lines.join(u'\n');
        }
    } else if (data != nullptr) {
        freePrepareData(err, data);
    }

    return QString::fromUtf8(alpm_strerror(err));
}

alpm_pkg_t* resolveSyncOptDep(alpm_handle_t* handle, alpm_list_t* sync, const alpm_depend_t* opt) {
    if (opt == nullptr || opt->name == nullptr) {
        return nullptr;
    }
    for (auto* db = sync; db != nullptr; db = alpm_list_next(db)) {
        if (auto* exact = alpm_db_get_pkg(static_cast<alpm_db_t*>(db->data), opt->name);
            exact != nullptr && pkgSatisfies(exact, opt)) {
            return exact;
        }
    }
    const UniqueCString depStr(alpm_dep_compute_string(opt));
    return depStr ? alpm_find_dbs_satisfier(handle, sync, depStr.get()) : nullptr;
}

}  // namespace

namespace alpmdb {

std::int32_t vercmp(const QString& a, const QString& b) {
    return pi::alpm::vercmp(a.toUtf8().constData(), b.toUtf8().constData());
}

auto unsatisfied(const QStringList& depends) -> QStringList {
    const auto handle = pi::alpm::Handle::open();
    return handle ? qt_utils::to_qstring_list(handle->unsatisfied(qt_utils::to_std_strings(depends))) : depends;
}

std::expected<Databases, QString> load() {
    const auto config = pi::pacman_conf::read_checked();
    if (!config) {
        return std::unexpected(openError(config.error()));
    }
    return load(*config);
}

std::expected<Databases, QString> load(const pi::pacman_conf::Config& config) {
    const auto opened = open(config);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    auto* handle = opened->get();

    Databases result{.packages = {},
        .dbPath                = qt_utils::to_qstring(config.db_path),
        .repos                 = qt_utils::to_qstring_list(config.repos)};
    auto& packages = result.packages;
    QHash<QString, qsizetype> index;
    QList<alpm_pkg_t*> candidates;  // the repository package behind each entry
    QList<alpm_pkg_t*> allPkgPtrs;  // parallel to `packages` (sync or foreign local)
    QHash<QByteArray, QList<alpm_pkg_t*>> syncByCap;
    Interned interned;

    for (auto* db = alpm_get_syncdbs(handle); db != nullptr; db = alpm_list_next(db)) {
        auto* sync      = static_cast<alpm_db_t*>(db->data);
        const auto repo = QString::fromUtf8(alpm_db_get_name(sync));
        for (auto* it = alpm_db_get_pkgcache(sync); it != nullptr; it = alpm_list_next(it)) {
            auto* pkg       = static_cast<alpm_pkg_t*>(it->data);
            const auto name = QString::fromUtf8(alpm_pkg_get_name(pkg));
            if (index.contains(name)) {
                continue;  // an earlier repository wins
            }
            index.insert(name, packages.size());
            packages << fromAlpm(pkg, repo, interned);
            candidates << pkg;
            allPkgPtrs << pkg;

            syncByCap[QByteArray(alpm_pkg_get_name(pkg))].append(pkg);
            for (auto* pit = alpm_pkg_get_provides(pkg); pit != nullptr; pit = alpm_list_next(pit)) {
                if (const auto* prov = static_cast<const alpm_depend_t*>(pit->data);
                    prov != nullptr && prov->name != nullptr) {
                    syncByCap[QByteArray(prov->name)].append(pkg);
                }
            }
        }
    }

    QHash<QByteArray, QList<alpm_pkg_t*>> installedByCap;
    QHash<QByteArray, QList<std::pair<alpm_pkg_t*, const alpm_depend_t*>>> installedConflicts;
    for (auto* it = alpm_db_get_pkgcache(alpm_get_localdb(handle)); it != nullptr; it = alpm_list_next(it)) {
        auto* pkg          = static_cast<alpm_pkg_t*>(it->data);
        const auto name    = QString::fromUtf8(alpm_pkg_get_name(pkg));
        const auto version = QString::fromUtf8(alpm_pkg_get_version(pkg));
        if (const auto found = index.constFind(name); found != index.cend()) {
            auto& p            = packages[*found];
            p.installedVersion = version;
            // like pacman: held back when the installed package or its update is ignored,
            // which matters when a new version joins an ignored group
            p.ignored    = alpm_pkg_should_ignore(handle, pkg) != 0 || alpm_pkg_should_ignore(handle, candidates.at(*found)) != 0;
            p.upgradable = !p.ignored && vercmp(version, p.version) < 0;
        } else {
            auto p             = fromAlpm(pkg, u"local"_s, interned);
            p.installedVersion = version;
            p.ignored          = alpm_pkg_should_ignore(handle, pkg) != 0;
            packages << p;
            allPkgPtrs << pkg;
        }

        installedByCap[QByteArray(alpm_pkg_get_name(pkg))].append(pkg);
        for (auto* pit = alpm_pkg_get_provides(pkg); pit != nullptr; pit = alpm_list_next(pit)) {
            if (const auto* prov = static_cast<const alpm_depend_t*>(pit->data); prov != nullptr && prov->name != nullptr) {
                installedByCap[QByteArray(prov->name)].append(pkg);
            }
        }
        for (auto* cit = alpm_pkg_get_conflicts(pkg); cit != nullptr; cit = alpm_list_next(cit)) {
            if (const auto* conf = static_cast<const alpm_depend_t*>(cit->data); conf != nullptr && conf->name != nullptr) {
                installedConflicts[QByteArray(conf->name)].append({pkg, conf});
            }
        }
    }

    for (qsizetype i = 0; i < candidates.size(); ++i) {
        if (!packages.at(i).installedVersion.isEmpty()) {
            continue;
        }
        auto* syncPkg        = candidates.at(i);
        const char* syncName = alpm_pkg_get_name(syncPkg);
        QList<alpm_pkg_t*> matches;
        const auto addMatch = [&](alpm_pkg_t* localPkg) {
            if (std::strcmp(alpm_pkg_get_name(localPkg), syncName) != 0 && !matches.contains(localPkg)) {
                matches.append(localPkg);
            }
        };

        for (auto* cit = alpm_pkg_get_conflicts(syncPkg); cit != nullptr; cit = alpm_list_next(cit)) {
            const auto* conf = static_cast<const alpm_depend_t*>(cit->data);
            if (conf == nullptr || conf->name == nullptr) {
                continue;
            }
            for (auto* localPkg : installedByCap.value(QByteArray(conf->name))) {
                if (pkgSatisfies(localPkg, conf)) {
                    addMatch(localPkg);
                }
            }
        }

        const auto checkTargetCap = [&](const char* capName) {
            for (const auto& [localPkg, conf] : installedConflicts.value(QByteArray(capName))) {
                if (pkgSatisfies(syncPkg, conf)) {
                    addMatch(localPkg);
                }
            }
        };
        checkTargetCap(syncName);
        for (auto* pit = alpm_pkg_get_provides(syncPkg); pit != nullptr; pit = alpm_list_next(pit)) {
            if (const auto* prov = static_cast<const alpm_depend_t*>(pit->data); prov != nullptr && prov->name != nullptr) {
                checkTargetCap(prov->name);
            }
        }

        if (!matches.isEmpty()) {
            auto& p = packages[i];
            p.conflictsInstalled.reserve(matches.size());
            bool allVariants = true;
            for (auto* localPkg : matches) {
                p.conflictsInstalled << *interned.insert(QString::fromUtf8(alpm_pkg_get_name(localPkg)));
                allVariants = allVariants && areVariants(syncPkg, localPkg);
            }
            p.replacesInstalled = allVariants;
        }
    }

    for (qsizetype i = 0; i < packages.size(); ++i) {
        auto* rawPkg = allPkgPtrs.at(i);
        auto* opts   = alpm_pkg_get_optdepends(rawPkg);
        if (opts == nullptr) {
            continue;
        }
        auto& out = packages[i].optDepends;
        out.reserve(static_cast<qsizetype>(alpm_list_count(opts)));
        for (auto* it = opts; it != nullptr; it = alpm_list_next(it)) {
            const auto* opt = static_cast<const alpm_depend_t*>(it->data);
            if (opt == nullptr || opt->name == nullptr) {
                continue;
            }
            const QByteArray optKey(opt->name);
            auto* localMatch = findMatchingPkg(installedByCap.value(optKey), opt);
            auto* syncMatch  = findMatchingPkg(syncByCap.value(optKey), opt);

            QString pkgName;
            if (localMatch != nullptr) {
                pkgName = *interned.insert(QString::fromUtf8(alpm_pkg_get_name(localMatch)));
            } else if (syncMatch != nullptr) {
                pkgName = *interned.insert(QString::fromUtf8(alpm_pkg_get_name(syncMatch)));
            }

            QString desc;
            if (opt->desc != nullptr && opt->desc[0] != '\0') {
                desc = QString::fromUtf8(opt->desc);
            } else if (localMatch != nullptr && alpm_pkg_get_desc(localMatch) != nullptr) {
                desc = QString::fromUtf8(alpm_pkg_get_desc(localMatch));
            } else if (syncMatch != nullptr && alpm_pkg_get_desc(syncMatch) != nullptr) {
                desc = QString::fromUtf8(alpm_pkg_get_desc(syncMatch));
            }

            out.push_back({
                .name        = *interned.insert(QString::fromUtf8(opt->name)),
                .packageName = std::move(pkgName),
                .description = std::move(desc),
                .installed   = localMatch != nullptr,
                .available   = syncMatch != nullptr,
            });
        }
    }

    packages.squeeze();
    return result;
}

QList<OptionalCandidate> discoverOptionals(const QStringList& targets, const QStringList& companions,
    const QString& dbPathOverride) {
    return discoverOptionals(targets, companions, configWithOverride(dbPathOverride));
}

QList<OptionalCandidate> discoverOptionals(const QStringList& targets, const QStringList& companions,
    const pi::pacman_conf::Config& config) {
    QList<OptionalCandidate> out;
    const auto opened = open(config);
    if (!opened) {
        return out;
    }
    auto* handle = opened->get();

    QuestionContext ctx;
    alpm_option_set_questioncb(handle, &onQuestion, &ctx);

    if (alpm_trans_init(handle, ALPM_TRANS_FLAG_NOLOCK | ALPM_TRANS_FLAG_NEEDED) != 0) {
        return out;
    }
    const TransGuard guard(handle);

    alpm_db_t* localdb = alpm_get_localdb(handle);
    alpm_list_t* sync  = alpm_get_syncdbs(handle);

    QList<alpm_pkg_t*> targetSyncPkgs;
    for (const auto& target : targets) {
        if (!addInstallTarget(handle, sync, target, &targetSyncPkgs, nullptr)) {
            return out;
        }
    }

    alpm_list_t* data = nullptr;
    if (alpm_trans_prepare(handle, &data) != 0) {
        freePrepareData(alpm_errno(handle), data);
        return out;
    }

    alpm_list_t* addList = alpm_trans_get_add(handle);
    if (addList == nullptr) {
        return out;
    }

    QSet<QByteArray> removedNames;
    for (auto* it = alpm_trans_get_remove(handle); it != nullptr; it = alpm_list_next(it)) {
        removedNames.insert(QByteArray(alpm_pkg_get_name(static_cast<alpm_pkg_t*>(it->data))));
    }

    ListGuard satisfiedGuard;
    for (auto* it = alpm_db_get_pkgcache(localdb); it != nullptr; it = alpm_list_next(it)) {
        auto* pkg = static_cast<alpm_pkg_t*>(it->data);
        if (!removedNames.contains(QByteArray(alpm_pkg_get_name(pkg)))) {
            satisfiedGuard.list = alpm_list_add(satisfiedGuard.list, pkg);
        }
    }
    for (auto* it = addList; it != nullptr; it = alpm_list_next(it)) {
        satisfiedGuard.list = alpm_list_add(satisfiedGuard.list, it->data);
    }

    QHash<QString, QString> optReasons;
    for (auto* targetPkg : targetSyncPkgs) {
        for (auto* it = alpm_pkg_get_optdepends(targetPkg); it != nullptr; it = alpm_list_next(it)) {
            const auto* opt = static_cast<const alpm_depend_t*>(it->data);
            if (opt == nullptr || opt->desc == nullptr || opt->desc[0] == '\0') {
                continue;
            }
            if (auto* syncPkg = resolveSyncOptDep(handle, sync, opt); syncPkg != nullptr) {
                const auto pkgName = QString::fromUtf8(alpm_pkg_get_name(syncPkg));
                if (!optReasons.contains(pkgName)) {
                    optReasons.insert(pkgName, QString::fromUtf8(opt->desc));
                }
            }
        }
    }

    QSet<QString> seen;
    for (const auto& comp : companions) {
        if (targets.contains(comp) || seen.contains(comp)) {
            continue;
        }
        const auto utf8 = comp.toUtf8();
        if (alpm_find_satisfier(satisfiedGuard.list, utf8.constData()) != nullptr) {
            continue;
        }
        if (auto* syncPkg = findExactSyncPkg(sync, utf8.constData()); syncPkg != nullptr) {
            seen.insert(comp);
            const auto fallback = alpm_pkg_get_desc(syncPkg) != nullptr ? QString::fromUtf8(alpm_pkg_get_desc(syncPkg)) : QString();
            out.push_back({
                .name        = comp,
                .description = optReasons.value(comp, fallback),
                .companion   = true,
            });
        }
    }

    for (auto* targetPkg : targetSyncPkgs) {
        for (auto* it = alpm_pkg_get_optdepends(targetPkg); it != nullptr; it = alpm_list_next(it)) {
            const auto* opt = static_cast<const alpm_depend_t*>(it->data);
            if (opt == nullptr || opt->name == nullptr) {
                continue;
            }
            const UniqueCString depStr(alpm_dep_compute_string(opt));
            if (!depStr || alpm_find_satisfier(satisfiedGuard.list, depStr.get()) != nullptr) {
                continue;
            }
            auto* syncPkg = resolveSyncOptDep(handle, sync, opt);
            if (syncPkg == nullptr) {
                continue;
            }
            const char* rawName = alpm_pkg_get_name(syncPkg);
            const auto pkgName  = QString::fromUtf8(rawName);
            if (targets.contains(pkgName) || seen.contains(pkgName)) {
                continue;
            }
            seen.insert(pkgName);
            QString desc;
            if (opt->desc != nullptr && opt->desc[0] != '\0') {
                desc = QString::fromUtf8(opt->desc);
            } else if (alpm_pkg_get_desc(syncPkg) != nullptr) {
                desc = QString::fromUtf8(alpm_pkg_get_desc(syncPkg));
            }
            out.push_back({
                .name        = pkgName,
                .description = std::move(desc),
                .companion   = false,
            });
        }
    }

    return out;
}

PlanResult plan(PlanOp op, const QStringList& targets, const QString& dbPathOverride, const QStringList& optionalTargets) {
    return plan(op, targets, configWithOverride(dbPathOverride), optionalTargets);
}

PlanResult plan(PlanOp op, const QStringList& targets, const pi::pacman_conf::Config& config, const QStringList& optionalTargets) {
    PlanResult result;
    const auto opened = open(config);
    if (!opened) {
        result.error = opened.error();
        return result;
    }
    auto* handle = opened->get();

    QuestionContext ctx;
    alpm_option_set_questioncb(handle, &onQuestion, &ctx);

    int flags = ALPM_TRANS_FLAG_NOLOCK;
    if (op == PlanOp::Install) {
        flags |= ALPM_TRANS_FLAG_NEEDED;
    } else if (op == PlanOp::Remove) {
        flags |= ALPM_TRANS_FLAG_RECURSE;
    }
    if (alpm_trans_init(handle, flags) != 0) {
        result.error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
        return result;
    }
    const TransGuard guard(handle);

    alpm_db_t* localdb = alpm_get_localdb(handle);
    alpm_list_t* sync  = alpm_get_syncdbs(handle);

    if (op == PlanOp::Install) {
        for (const auto& target : targets) {
            if (!addInstallTarget(handle, sync, target, nullptr, &result.error)) {
                return result;
            }
        }
        for (const auto& optTarget : optionalTargets) {
            if (targets.contains(optTarget)) {
                continue;
            }
            if (!addInstallTarget(handle, sync, optTarget, nullptr, &result.error)) {
                return result;
            }
        }
    } else if (op == PlanOp::Remove) {
        for (const auto& target : targets) {
            const auto utf8 = target.toUtf8();
            alpm_pkg_t* pkg = alpm_db_get_pkg(localdb, utf8.constData());
            if (pkg == nullptr) {
                result.error = QCoreApplication::translate("Transaction", "Package “%1” is not installed.").arg(target);
                return result;
            }
            if (alpm_remove_pkg(handle, pkg) != 0 && alpm_errno(handle) != ALPM_ERR_TRANS_DUP_TARGET) {
                result.error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
                return result;
            }
        }
    } else {
        if (alpm_sync_sysupgrade(handle, 0) != 0) {
            result.error = QString::fromUtf8(alpm_strerror(alpm_errno(handle)));
            return result;
        }
    }

    alpm_list_t* data = nullptr;
    if (alpm_trans_prepare(handle, &data) != 0) {
        result.error = formatPrepareError(handle, op, targets, ctx, data);
        return result;
    }

    if (op == PlanOp::Remove) {
        for (auto* it = alpm_trans_get_remove(handle); it != nullptr; it = alpm_list_next(it)) {
            auto* pkg       = static_cast<alpm_pkg_t*>(it->data);
            const auto name = QString::fromUtf8(alpm_pkg_get_name(pkg));
            result.items.push_back({
                .name      = name,
                .version   = QString::fromUtf8(alpm_pkg_get_version(pkg)),
                .requested = targets.contains(name),
                .removing  = true,
                .conflict  = false,
            });
        }
        std::ranges::stable_sort(result.items, std::greater{}, &PlanItem::requested);
        return result;
    }

    QHash<QString, QString> removedVersions;
    QStringList removedOrder;
    for (auto* it = alpm_trans_get_remove(handle); it != nullptr; it = alpm_list_next(it)) {
        auto* pkg       = static_cast<alpm_pkg_t*>(it->data);
        const auto name = QString::fromUtf8(alpm_pkg_get_name(pkg));
        removedVersions.insert(name, QString::fromUtf8(alpm_pkg_get_version(pkg)));
        removedOrder << name;
    }

    QSet<QString> conflictRemoving;
    QSet<QString> conflictIncoming;
    for (const auto& c : ctx.conflicts) {
        if (removedVersions.contains(c.removing) && !conflictRemoving.contains(c.removing)) {
            conflictRemoving.insert(c.removing);
            conflictIncoming.insert(c.incoming);
            result.conflicts.push_back(c);
            result.items.push_back({
                .name      = c.removing,
                .version   = c.removingVersion,
                .requested = true,
                .removing  = true,
                .conflict  = true,
            });
        }
    }

    for (const auto& name : removedOrder) {
        if (!conflictRemoving.contains(name)) {
            result.replaced << name;
            result.items.push_back({
                .name      = name,
                .version   = removedVersions.value(name),
                .requested = false,
                .removing  = true,
                .conflict  = false,
            });
        }
    }

    struct RankedItem {
        PlanItem item;
        int priority = 0;
    };
    QList<RankedItem> addedRanked;
    QSet<QString> addedNames;
    const QSet<QString> optionalSet(optionalTargets.begin(), optionalTargets.end());
    for (auto* it = alpm_trans_get_add(handle); it != nullptr; it = alpm_list_next(it)) {
        auto* pkg          = static_cast<alpm_pkg_t*>(it->data);
        const char* raw    = alpm_pkg_get_name(pkg);
        const auto name    = QString::fromUtf8(raw);
        const auto syncVer = QString::fromUtf8(alpm_pkg_get_version(pkg));
        result.downloadSize += static_cast<qint64>(alpm_pkg_download_size(pkg));
        addedNames.insert(name);

        QString version = syncVer;
        if (auto* localPkg = alpm_db_get_pkg(localdb, raw); localPkg != nullptr) {
            const auto localVer = QString::fromUtf8(alpm_pkg_get_version(localPkg));
            if (vercmp(localVer, syncVer) != 0) {
                version = u"%1 → %2"_s.arg(localVer, syncVer);
            }
        }
        const int priority = (targets.contains(name) || conflictIncoming.contains(name)) ? 2
            : optionalSet.contains(name)                                                 ? 1
                                                                                         : 0;
        addedRanked.push_back({
            .item = {
                .name      = name,
                .version   = version,
                .requested = priority > 0,
                .removing  = false,
                .conflict  = false,
            },
            .priority = priority,
        });
    }
    if (op == PlanOp::Install) {
        for (const auto& optTarget : optionalTargets) {
            if (!targets.contains(optTarget) && addedNames.contains(optTarget)
                && !result.addedOptionals.contains(optTarget)) {
                result.addedOptionals << optTarget;
            }
        }
    }
    std::ranges::stable_sort(addedRanked, std::greater{}, &RankedItem::priority);
    for (auto& ranked : addedRanked) {
        result.items.push_back(std::move(ranked.item));
    }

    return result;
}

}  // namespace alpmdb

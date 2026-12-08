// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpmdb.hpp"
#include "qt_utils.hpp"

#include "pi/alpm.hpp"
#include "pi/pacman_conf.hpp"

#include <ranges>
#include <string_view>
#include <unordered_map>

#include <QCoreApplication>
#include <QFileInfo>

using namespace Qt::StringLiterals;

auto Package::source() const -> QString {
    if (foreign()) {
        return u"local"_s;
    }
    return repo.startsWith("cachyos"_L1) ? u"cachyos"_s : u"arch"_s;
}

namespace {

class Texts final {
 public:
    [[nodiscard]] static auto operator()(std::string_view text) -> QString { return qt_utils::to_qstring(text); }

    template <typename T>
    [[nodiscard]] auto operator()(const pi::alpm::TextList<T>& texts) -> QStringList {
        return texts.template to<QStringList>([this](std::string_view text) { return shared(text); });
    }

    // NOTE: hackish way to get around with allocations for UI
    [[nodiscard]] auto shared(std::string_view text) -> QString {
        // the views stay valid while the handle is open, which outlives this
        const auto [it, added] = m_shared.try_emplace(text);
        if (added) {
            it->second = qt_utils::to_qstring(text);
        }
        return it->second;
    }

 private:
    std::unordered_map<std::string_view, QString> m_shared;
};

auto toPackage(const pi::alpm::PackageView& pkg, Texts& texts) -> Package {
    Package p;
    p.name               = texts(pkg.name);
    p.version            = texts(pkg.version);
    p.installedVersion   = texts(pkg.installed_version);
    p.description        = texts(pkg.description);
    p.repo               = texts.shared(pkg.repo);
    p.url                = texts(pkg.url);
    p.licenses           = texts(pkg.licenses);
    p.depends            = texts(pkg.depends);
    p.installSize        = pkg.install_size;
    p.downloadSize       = pkg.download_size;
    p.installDate        = pkg.install_date;
    p.upgradable         = pkg.upgradable;
    p.ignored            = pkg.ignored;
    p.replacesInstalled  = pkg.replaces_installed;
    p.conflictsInstalled = pkg.conflicts_installed
        | std::views::transform([&](std::string_view name) { return texts.shared(name); })
        | std::ranges::to<QStringList>();
    p.optDepends = pkg.opt_depends
        | std::views::transform([&](const pi::alpm::OptionalDepView& opt) {
              return OptionalDep{
                  .name        = texts.shared(opt.name),
                  .packageName = opt.package_name.empty() ? QString() : texts.shared(opt.package_name),
                  .description = texts(opt.description),
                  .installed   = opt.installed,
                  .available   = opt.available,
              };
          })
        | std::ranges::to<QList>();
    p.title   = p.name;
    p.summary = p.description;
    return p;
}

auto openError(const pi::Error& error) -> QString {
    return QCoreApplication::translate("alpmdb", "Failed to open the pacman database: %1").arg(qt_utils::to_qstring(error.context));
}

auto openHandle(const QString& dbPathOverride) -> pi::Result<pi::alpm::Handle> {
    auto config = pi::pacman_conf::read_checked();
    if (!config) {
        return std::unexpected(config.error());
    }
    if (!dbPathOverride.isEmpty() && QFileInfo::exists(dbPathOverride + u"/local"_s)
        && QFileInfo::exists(dbPathOverride + u"/sync"_s)) {
        config->db_path = qt_utils::to_std(dbPathOverride);
    }
    return pi::alpm::Handle::open(*config);
}

auto formatPlanError(pi::alpm::PlanOp op, const QStringList& targets, const pi::alpm::PlanError& error) -> QString {
    const auto deps      = qt_utils::to_qstring_list(error.dependents);
    const auto shownList = [&] {
        const auto shown = deps.mid(0, 8).join(u", "_s);
        return deps.size() > 8 ? QCoreApplication::translate("Transaction", "%1, …").arg(shown) : shown;
    };

    switch (error.kind) {
    case pi::alpm::PlanErrorKind::None:
        return {};
    case pi::alpm::PlanErrorKind::NotFound:
        return QCoreApplication::translate("Transaction", "Package “%1” was not found in the repositories.")
            .arg(qt_utils::to_qstring(error.target));
    case pi::alpm::PlanErrorKind::NotInstalled:
        return QCoreApplication::translate("Transaction", "Package “%1” is not installed.")
            .arg(qt_utils::to_qstring(error.target));
    case pi::alpm::PlanErrorKind::RemoveBlocked: {
        const auto total   = static_cast<int>(deps.size());
        const auto shown   = deps.mid(0, 8).join(u", "_s);
        const auto blocked = error.blocked_removals.empty() ? targets : qt_utils::to_qstring_list(error.blocked_removals);
        return (blocked.size() > 1
                ? QCoreApplication::translate("Transaction", "%1 cannot be removed: %n installed package(s) depend on them.", nullptr, total)
                : QCoreApplication::translate("Transaction", "%1 cannot be removed: %n installed package(s) depend on it.", nullptr, total))
                   .arg(blocked.join(u", "_s))
            + u'\n'
            + (total > 8 ? QCoreApplication::translate("Transaction", "Among them: %1, …").arg(shown)
                         : QCoreApplication::translate("Transaction", "Needed by: %1").arg(shown));
    }
    case pi::alpm::PlanErrorKind::ConflictBlocked: {
        const auto incoming = qt_utils::to_qstring(error.causing_incoming);
        const auto removing = qt_utils::to_qstring(error.causing_removing);
        const auto shown    = shownList();
        if (incoming.isEmpty()) {
            return QCoreApplication::translate("Transaction",
                "The operation cannot continue because removing “%1” would break a dependency needed by: %2.")
                .arg(removing, shown);
        }
        return (op == pi::alpm::PlanOp::Upgrade
                ? QCoreApplication::translate("Transaction",
                      "The system cannot be updated yet because “%1” conflicts with “%2”, which is needed by: %3.")
                : QCoreApplication::translate("Transaction",
                      "“%1” cannot be installed because it conflicts with “%2”, which is needed by: %3."))
            .arg(incoming, removing, shown);
    }
    case pi::alpm::PlanErrorKind::MissingDeps:
        return (error.pairs
            | std::views::transform([op](const auto& pair) {
                  return (op == pi::alpm::PlanOp::Upgrade
                          ? QCoreApplication::translate("Transaction", "The system cannot be updated yet: “%1” requires %2.")
                          : QCoreApplication::translate("Transaction", "“%1” requires %2, which is not available in the repositories."))
                      .arg(qt_utils::to_qstring(pair.first), qt_utils::to_qstring(pair.second));
              })
            | std::ranges::to<QStringList>())
            .join(u'\n');
    case pi::alpm::PlanErrorKind::ConflictingTargets:
        return (error.pairs
            | std::views::transform([](const auto& pair) {
                  return QCoreApplication::translate("Transaction",
                      "“%1” and “%2” conflict with each other and cannot be installed together.")
                      .arg(qt_utils::to_qstring(pair.first), qt_utils::to_qstring(pair.second));
              })
            | std::ranges::to<QStringList>())
            .join(u'\n');
    case pi::alpm::PlanErrorKind::AlpmError:
        return qt_utils::to_qstring(error.detail);
    }
    return {};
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

auto load() -> std::expected<Databases, QString> {
    const auto config = pi::pacman_conf::read_checked();
    if (!config) {
        return std::unexpected(openError(config.error()));
    }
    const auto handle = pi::alpm::Handle::open(*config);
    if (!handle) {
        return std::unexpected(openError(handle.error()));
    }

    Databases result{
        .packages = {},
        .dbPath   = qt_utils::to_qstring(config->db_path),
        .repos    = qt_utils::to_qstring_list(config->repos),
    };

    Texts texts;
    handle->for_each_package([&](const pi::alpm::PackageView& pkg) {
        result.packages.append(toPackage(pkg, texts));
    });
    result.packages.squeeze();
    return result;
}

auto discoverOptionals(const QStringList& targets, const QStringList& companions,
    const QString& dbPathOverride) -> QList<OptionalCandidate> {
    const auto handle = openHandle(dbPathOverride);
    if (!handle) {
        return {};
    }
    return handle->discover_optionals(qt_utils::to_std_strings(targets), qt_utils::to_std_strings(companions))
        | std::views::transform([](const pi::alpm::OptionalCandidate& c) {
              return OptionalCandidate{
                  .name        = qt_utils::to_qstring(c.name),
                  .description = qt_utils::to_qstring(c.description),
                  .companion   = c.companion,
              };
          })
        | std::ranges::to<QList>();
}

auto plan(PlanOp op, const QStringList& targets, const QString& dbPathOverride,
    const QStringList& optionalTargets) -> PlanResult {
    const auto handle = openHandle(dbPathOverride);
    if (!handle) {
        return {.error = openError(handle.error())};
    }

    const auto raw = handle->plan(op, qt_utils::to_std_strings(targets), qt_utils::to_std_strings(optionalTargets));
    if (raw.error) {
        return {.error = formatPlanError(op, targets, raw.error)};
    }

    return {
        .items = raw.items
            | std::views::transform([](const pi::alpm::PlanItem& item) {
                  const auto ver = qt_utils::to_qstring(item.version);
                  return PlanEntry{
                      .name      = qt_utils::to_qstring(item.name),
                      .version   = item.installed_version.empty() ? ver : u"%1 → %2"_s.arg(qt_utils::to_qstring(item.installed_version), ver),
                      .requested = item.requested,
                      .removing  = item.removing,
                      .conflict  = item.conflict,
                  };
              })
            | std::ranges::to<QList>(),
        .conflicts = raw.conflicts
            | std::views::transform([](const pi::alpm::ConflictPair& c) {
                  return ConflictPair{
                      .incoming        = qt_utils::to_qstring(c.incoming),
                      .removing        = qt_utils::to_qstring(c.removing),
                      .removingVersion = qt_utils::to_qstring(c.removing_version),
                      .dropIn          = c.drop_in,
                  };
              })
            | std::ranges::to<QList>(),
        .replaced       = qt_utils::to_qstring_list(raw.replaced),
        .addedOptionals = qt_utils::to_qstring_list(raw.added_optionals),
        .downloadSize   = raw.download_size,
    };
}

}  // namespace alpmdb

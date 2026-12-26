// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpmdb.hpp"
#include "qt_utils.hpp"

#include "pi/alpm.hpp"
#include "pi/pacman_conf.hpp"

#include <algorithm>  // for ranges::any_of
#include <array>      // for array
#include <string_view>
#include <unordered_map>

#include <QCoreApplication>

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
    p.name             = texts(pkg.name);
    p.version          = texts(pkg.version);
    p.installedVersion = texts(pkg.installed_version);
    p.description      = texts(pkg.description);
    p.repo             = texts.shared(pkg.repo);
    p.url              = texts(pkg.url);
    p.licenses         = texts(pkg.licenses);
    p.depends          = texts(pkg.depends);
    p.installSize      = pkg.install_size;
    p.downloadSize     = pkg.download_size;
    p.buildDate        = pkg.build_date;
    p.installDate      = pkg.install_date;
    p.upgradable       = pkg.upgradable;
    p.ignored          = pkg.ignored;
    p.title            = p.name;
    p.summary          = p.description;
    return p;
}

auto openError(const pi::Error& error) -> QString {
    return QCoreApplication::translate("alpmdb", "Failed to open the pacman database: %1").arg(qt_utils::to_qstring(error.context));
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

auto sources(const QString& name) -> QList<PackageSource> {
    const auto handle = pi::alpm::Handle::open();
    QList<PackageSource> result;
    if (!handle) {
        return result;
    }
    const auto key = name.toUtf8();
    for (const auto& source : handle->sources(key.constData())) {
        result.append({.repo = qt_utils::to_qstring(source.repo), .version = qt_utils::to_qstring(source.version), .newest = source.newest});
    }
    return result;
}

auto baselineVersion(const Package& pkg) -> QString {
    return pkg.installed() && vercmp(pkg.installedVersion, pkg.version) > 0 ? pkg.installedVersion : pkg.version;
}

auto suggestedSource(const QList<PackageSource>& sources, const QString& name, const QString& baseline) -> int {
    // a VCS package builds the newest source code: its named version says nothing
    static const std::array vcs{"-git"_L1, "-svn"_L1, "-hg"_L1, "-bzr"_L1, "-cvs"_L1, "-darcs"_L1, "-fossil"_L1};
    if (std::ranges::any_of(vcs, [&](const auto& suffix) { return name.endsWith(suffix); })) {
        return -1;
    }
    int pick = -1;
    for (int i = 0; i < sources.size(); ++i) {
        const auto& source = sources.at(i);
        if (source.preferred || (!baseline.isEmpty() && vercmp(source.version, baseline) <= 0)) {
            continue;
        }
        // a strict comparison keeps the first of a tie: the earlier repository,
        // and any repository over the AUR row behind them
        if (pick < 0 || vercmp(source.version, sources.at(pick).version) > 0) {
            pick = i;
        }
    }
    return pick;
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

}  // namespace alpmdb

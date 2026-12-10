// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpmdb.hpp"
#include "qt_utils.hpp"

#include "pi/alpm.hpp"
#include "pi/pacman_conf.hpp"

#include <string_view>
#include <unordered_map>

#include <QCoreApplication>
#include <QDateTime>

using namespace Qt::StringLiterals;

auto Package::source() const -> QString {
    if (foreign()) {
        return u"local"_s;
    }
    return repo.startsWith("cachyos"_L1) ? u"cachyos"_s : u"arch"_s;
}

namespace {

/// pacman records an absent date as 0; QML then formats an invalid QDateTime as an empty string.
auto toDateTime(std::int64_t seconds) -> QDateTime {
    return seconds > 0 ? QDateTime::fromSecsSinceEpoch(seconds) : QDateTime{};
}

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
    p.buildDate        = toDateTime(pkg.build_date);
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

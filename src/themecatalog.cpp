// SPDX-License-Identifier: GPL-3.0-or-later
#include "themecatalog.hpp"
#include "pi/file_utils.hpp"
#include "qt_utils.hpp"

#include <algorithm>
#include <ranges>  // for ranges::*
#include <vector>  // for vector

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QResource>
#include <QStandardPaths>

#include <boost/pfr/core_name.hpp>

using namespace Qt::StringLiterals;
using pi::file_utils::Links;
using qt_utils::to_qstring;

namespace {

template <template <typename> class Colors>
QColor lookup(const Colors<std::uint32_t>& colors, const QString& role) {
    QColor result;
    boost::pfr::for_each_field_with_name(colors, [&](std::string_view key, std::uint32_t rgba) {
        if (role == QLatin1StringView(key)) {
            result = QColor::fromRgba(rgba);
        }
    });
    return result;
}

QUrl artwork(const pi::theme::Hero& hero, const QDir& dir) {
    if (hero.image == pi::theme::Hero::kNoImage) {
        return {};
    }
    if (const auto icon = hero.builtin_icon(); !icon.empty()) {
        return QUrl(u"qrc:/qt/qml/CachyOS/PackageInstaller/icons/%1.png"_s.arg(to_qstring(icon)));
    }

    return QUrl::fromLocalFile(dir.absoluteFilePath(to_qstring(hero.image)));
}

}  // namespace

QColor ThemeEntry::color(bool night, const QString& role) const { return lookup(night ? theme.dark : theme.light, role); }
QColor ThemeEntry::banner(const QString& role) const { return lookup(theme.hero, role); }

ThemeEntry ThemeCatalog::find(const QString& id) const {
    const auto it = std::ranges::find(entries, id, &ThemeEntry::themeId);
    return it == entries.cend() ? entries.value(0) : *it;
}

void ThemeCatalog::reload(const QString& selected) {
    const QDir staged(QCoreApplication::applicationDirPath() + u"/cachyos-pi-data/themes"_s);
    load(staged.exists() ? staged : QDir(QString::fromUtf8(PI_THEME_DIR)), QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)), selected);
}

void ThemeCatalog::load(const QDir& vendorRoot, const QDir& userRoot, const QString& selected) {
    constexpr auto maxBytes = 64 * 1024;
    const auto previous     = find(selected);
    entries.clear();
    QStringList errors;
    const auto add = [&](const QString& id, const QFileInfo& file, std::span<const pi::theme::Vendor> parents = {}) {
        if (!file.exists() && id != "classic"_L1) {
            return;
        }
        const auto path = file.filePath();
        auto theme      = pi::file_utils::read_whole_file(QFile::encodeName(path), maxBytes, Links::Refuse)
                              .and_then([&](std::string_view text) { return pi::theme::parse(text, parents); });
        if (!theme) {
            const auto detail = to_qstring(theme.error().context);
            errors.append(theme.error().code == pi::ErrorCode::ParseError ? u"%1: %2"_s.arg(path, detail) : detail);
            if (previous.themeId == id && file.exists()) {
                entries.append(previous);
                return;
            }
            if (id != "classic"_L1) {
                return;
            }
            theme = pi::theme::parse(QResource(u":/themes/classic.json"_s).uncompressedData());
            if (!theme) {
                qFatal("Missing or invalid embedded Classic theme");
            }
        }
        const auto& hero = theme->hero;
        const auto image = hero.imageVendor.empty() ? artwork(hero, file.dir()) : find(to_qstring(hero.imageVendor)).heroImage;
        entries.append({id, image, std::move(*theme)});
    };

    for (const auto& id : QString::fromUtf8(PI_THEME_ORDER).split(u' ')) {
        add(id, QFileInfo(vendorRoot, id + u".json"_s));
    }

    const auto vendors = entries | std::ranges::views::transform([](const ThemeEntry& entry) {
        return pi::theme::Vendor{entry.themeId.toStdString(), entry.theme};
    }) | std::ranges::to<std::vector>();

    for (const auto& folder : userRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) {
        add(u"user/"_s + folder, QFileInfo(userRoot, folder + u"/theme.json"_s), vendors);
    }
    diagnostics = errors.join(u'\n');
}

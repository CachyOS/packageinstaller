// SPDX-License-Identifier: GPL-3.0-or-later
#include "themecatalog.hpp"
#include "files.hpp"
#include "qt_utils.hpp"

#include <algorithm>
#include <ranges>  // for ranges::*
#include <vector>  // for vector

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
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

QUrl artwork(const pi::theme::Hero& hero, const QDir& dir, QStringList& errors) {
    if (hero.image == pi::theme::Hero::kNoImage) {
        return {};
    }
    if (const auto icon = hero.builtin_icon(); !icon.empty()) {
        return QUrl(u"qrc:/qt/qml/CachyOS/PackageInstaller/icons/%1.png"_s.arg(to_qstring(icon)));
    }

    // Snapshot the banner so it changes only on reload, even when the file is replaced.
    constexpr auto maxBytes  = 8 * 1024 * 1024;
    constexpr auto maxPixels = 16 * 1024 * 1024;
    constexpr int extent     = 264;
    const auto path          = dir.filePath(to_qstring(hero.image));
    auto bytes               = readCapped(path, maxBytes, Links::Refuse).value_or(QByteArray{});
    QBuffer input(&bytes);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input);
    const auto size = reader.size();
    if (!size.isEmpty() && qint64{size.width()} * size.height() <= maxPixels) {
        reader.setScaledSize(size.scaled(size.boundedTo({extent, extent}), Qt::KeepAspectRatio));
        QBuffer png;
        png.open(QIODevice::WriteOnly);
        if (reader.read().save(&png, "PNG")) {
            return QUrl::fromEncoded("data:image/png;base64,"_ba + png.data().toBase64());
        }
    }
    errors.append(QCoreApplication::translate("ThemeCatalog", "Cannot load banner image %1.").arg(path));
    return {};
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
        const auto image = hero.imageVendor.empty() ? artwork(hero, file.dir(), errors) : find(to_qstring(hero.imageVendor)).heroImage;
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

// SPDX-License-Identifier: GPL-3.0-or-later
#include "themecatalog.hpp"
#include "pi/file_utils.hpp"
#include "qt_utils.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>  // for ranges::*
#include <vector>  // for vector

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPalette>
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

QColor mix(const QColor& a, const QColor& b, float t) {
    return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), t), std::lerp(a.greenF(), b.greenF(), t),
        std::lerp(a.blueF(), b.blueF(), t), std::lerp(a.alphaF(), b.alphaF(), t));
}

ThemeEntry systemTheme(const pi::theme::Theme& classic) {
    const auto palette  = QGuiApplication::palette();
    const auto window   = palette.color(QPalette::Active, QPalette::Window);
    const auto base     = palette.color(QPalette::Active, QPalette::Base);
    const auto button   = palette.color(QPalette::Active, QPalette::Button);
    const auto text     = palette.color(QPalette::Active, QPalette::WindowText);
    const auto accent   = palette.color(QPalette::Active, QPalette::Highlight);
    const auto onAccent = palette.color(QPalette::Active, QPalette::HighlightedText);
    const bool dark     = window.lightnessF() < 0.5F;

    // cards share window text, even on desktops with contrasting button or input backgrounds
    auto surface = dark ? button : base;
    if ((surface.lightnessF() < 0.5F) != dark || (dark && surface.lightness() <= window.lightness())) {
        surface = mix(window, text, 0.06F);
    }

    // keep classic status colours for the actual desktop brightness
    auto colors         = dark ? classic.dark : classic.light;
    colors.window       = window.rgba();
    colors.sidebar      = (dark && base.lightness() < window.lightness() ? base : window.darker(dark ? 115 : 104)).rgba();
    colors.surface      = surface.rgba();
    colors.surfaceHover = mix(surface, text, 0.04F).rgba();
    colors.surfaceAlt   = mix(surface, text, 0.08F).rgba();
    colors.border       = mix(window, text, dark ? 0.16F : 0.18F).rgba();
    colors.text         = text.rgba();
    colors.textMuted    = mix(text, window, 0.38F).rgba();
    colors.accent       = accent.rgba();
    colors.accentHover  = mix(accent, onAccent, 0.1F).rgba();
    colors.accentSoft   = mix(accent, surface, dark ? 0.80F : 0.85F).rgba();
    colors.onAccent     = onAccent.rgba();
    colors.archSoft     = mix(QColor::fromRgba(colors.arch), surface, dark ? 0.82F : 0.86F).rgba();

    pi::theme::Theme theme;
    theme.name  = "System";
    theme.hint  = "Follow the desktop colours";
    theme.dark  = colors;
    theme.light = colors;
    theme.scrim = classic.scrim;

    // shade the gradient away from the banner text which can be light or dark
    const QColor shade = qGray(onAccent.rgb()) > qGray(accent.rgb()) ? Qt::black : Qt::white;
    auto& hero         = theme.hero;
    hero.stops         = {mix(accent, shade, 0.35F).rgba(), mix(accent, shade, 0.15F).rgba(), accent.rgba()};
    hero.text          = onAccent.rgba();
    hero.sub           = mix(onAccent, accent, 0.10F).rgba();
    hero.button        = onAccent.rgba();
    hero.buttonHover   = hero.sub;
    hero.ink           = hero.stops.front();
    hero.image         = "builtin:cachyos-pi";
    return {u"system"_s, artwork(hero, {}), std::move(theme)};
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

void ThemeCatalog::refreshSystem() {
    const auto it = std::ranges::find(entries, "system"_L1, &ThemeEntry::themeId);
    if (it != entries.end()) {
        *it = systemTheme(entries.constFirst().theme);
    }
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

    // Classic stays first for unknown IDs. Only file-backed vendors can be inherited.
    entries.insert(1, systemTheme(entries.constFirst().theme));

    for (const auto& folder : userRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) {
        add(u"user/"_s + folder, QFileInfo(userRoot, folder + u"/theme.json"_s), vendors);
    }
    diagnostics = errors.join(u'\n');
}

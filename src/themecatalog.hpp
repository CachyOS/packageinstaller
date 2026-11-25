// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "pi/theme.hpp"

#include <QColor>
#include <QDir>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

struct ThemeEntry {
    Q_GADGET
    QML_VALUE_TYPE(themeEntry)
    Q_PROPERTY(QString themeId MEMBER themeId FINAL)
    Q_PROPERTY(QUrl heroImage MEMBER heroImage FINAL)

 public:
    QString themeId;
    QUrl heroImage;
    pi::theme::Theme theme;

    Q_INVOKABLE QString name() const { return QString::fromStdString(theme.name); }
    Q_INVOKABLE QString hint() const { return QString::fromStdString(theme.hint); }
    Q_INVOKABLE QString author() const { return QString::fromStdString(theme.author); }
    Q_INVOKABLE bool isCustom() const { return themeId.contains(u'/'); }
    Q_INVOKABLE bool hasLocalBanner() const { return heroImage.isLocalFile(); }
    Q_INVOKABLE QColor scrim() const { return QColor::fromRgba(theme.scrim); }
    Q_INVOKABLE QColor color(bool night, const QString& role) const;
    Q_INVOKABLE QColor banner(const QString& role) const;
    Q_INVOKABLE QColor stop(uint index) const { return index < theme.hero.stops.size() ? QColor::fromRgba(theme.hero.stops[index]) : QColor{}; }
};

struct ThemeCatalog {
    Q_GADGET
    QML_VALUE_TYPE(themeCatalog)
    Q_PROPERTY(QList<ThemeEntry> entries MEMBER entries CONSTANT FINAL)
    Q_PROPERTY(QString diagnostics MEMBER diagnostics CONSTANT FINAL)

 public:
    QList<ThemeEntry> entries;
    QString diagnostics;

    Q_INVOKABLE ThemeEntry find(const QString& id) const;
    Q_INVOKABLE void reload(const QString& selected);
    Q_INVOKABLE void refreshSystem();
    void load(const QDir& vendorRoot, const QDir& userRoot, const QString& selected = {});
};

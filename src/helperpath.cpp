// SPDX-License-Identifier: GPL-3.0-or-later
#include "transaction.hpp"

#include <QCoreApplication>
#include <QFileInfo>

using Qt::StringLiterals::operator""_s;

QString Transaction::helperPath() {
    if (auto path = qEnvironmentVariable("CACHYOS_PI_HELPER"); !path.isEmpty()) {
        return path;
    }
    // an uninstalled build runs its own helper, behind polkit's generic prompt
    const auto installed = u"" PI_HELPER_PATH ""_s;
    return QFileInfo::exists(installed) ? installed : QCoreApplication::applicationDirPath() + u"/cachyos-pi-helper"_s;
}

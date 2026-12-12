// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aurclient.hpp"
#include "packagelist.hpp"

/// Pending actions survive navigation and are reconciled after a database reload.
struct PackageSelection {
    QStringList install;
    QStringList remove;
    QList<AurPackage> aur;

    [[nodiscard]] int count() const {
        return static_cast<int>(install.size() + remove.size() + aur.size());
    }

    /// An empty catalog also represents a failed load. It says nothing about what changed.
    [[nodiscard]] bool prune(const PackageList& packages) {
        if (packages.size() == 0) {
            return false;
        }
        const auto before = count();
        install.removeIf([&packages](const QString& name) {
            const auto* pkg = packages.find(name);
            return pkg == nullptr || pkg->foreign() || pkg->installed();
        });
        remove.removeIf([&packages](const QString& name) {
            const auto* pkg = packages.find(name);
            return pkg == nullptr || !pkg->installed();
        });
        // The catalog contains all repository packages and installed foreign packages.
        aur.removeIf([&packages](const AurPackage& pkg) { return packages.find(pkg.name) != nullptr; });
        return count() != before;
    }
};

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

#include <expected>

/// One package as shown in the UI: libalpm data merged with AppStream metadata.
struct Package {
    Q_GADGET
    QML_VALUE_TYPE(packageInfo)
    Q_PROPERTY(QString name MEMBER name FINAL)
    Q_PROPERTY(QString version MEMBER version FINAL)
    Q_PROPERTY(QString installedVersion MEMBER installedVersion FINAL)
    Q_PROPERTY(QString description MEMBER description FINAL)
    Q_PROPERTY(QString repo MEMBER repo FINAL)
    Q_PROPERTY(QString url MEMBER url FINAL)
    Q_PROPERTY(QStringList licenses MEMBER licenses FINAL)
    Q_PROPERTY(QStringList depends MEMBER depends FINAL)
    Q_PROPERTY(qint64 installSize MEMBER installSize FINAL)
    Q_PROPERTY(qint64 downloadSize MEMBER downloadSize FINAL)
    Q_PROPERTY(qint64 buildDate MEMBER buildDate FINAL)
    Q_PROPERTY(qint64 installDate MEMBER installDate FINAL)
    Q_PROPERTY(bool upgradable MEMBER upgradable FINAL)
    Q_PROPERTY(bool ignored MEMBER ignored FINAL)
    Q_PROPERTY(bool isApp MEMBER isApp FINAL)
    Q_PROPERTY(QString title MEMBER title FINAL)
    Q_PROPERTY(QString summary MEMBER summary FINAL)
    Q_PROPERTY(QString longDescription MEMBER longDescription FINAL)
    Q_PROPERTY(QString developer MEMBER developer FINAL)
    Q_PROPERTY(QStringList categories MEMBER categories FINAL)
    Q_PROPERTY(QStringList screenshots MEMBER screenshots FINAL)
    Q_PROPERTY(bool installed READ installed FINAL)
    Q_PROPERTY(bool foreign READ foreign FINAL)
    Q_PROPERTY(QString source READ source FINAL)

 public:
    QString name;
    QString version;           ///< version in the sync databases (or installed version for foreign packages)
    QString installedVersion;  ///< empty when not installed
    QString description;
    QString repo;              ///< sync repository, or "local" for foreign (AUR / manually installed) packages
    QString url;
    QStringList licenses;
    QStringList depends;
    qint64 installSize  = 0;
    qint64 downloadSize = 0;
    qint64 buildDate    = 0;  ///< seconds since the epoch, 0 when unknown
    qint64 installDate  = 0;  ///< seconds since the epoch, 0 when not installed
    bool upgradable     = false;
    bool ignored        = false;  ///< held back by IgnorePkg or IgnoreGroup in pacman.conf

    // AppStream
    bool isApp = false;
    QString title;  ///< human readable name, falls back to `name`
    QString summary;
    QString longDescription;
    QString developer;
    QStringList categories;
    QStringList screenshots;

    bool installed() const { return !installedVersion.isEmpty(); }
    bool foreign() const {
        using namespace Qt::StringLiterals;
        return repo == "local"_L1;
    }
    /// "local", "cachyos" or "arch".
    QString source() const;
};

/// One source that offers a package, for the sources list of a details page.
struct PackageSource {
    Q_GADGET
    QML_VALUE_TYPE(packageSource)
    Q_PROPERTY(QString repo MEMBER repo FINAL)
    Q_PROPERTY(QString version MEMBER version FINAL)
    Q_PROPERTY(bool preferred MEMBER preferred FINAL)
    Q_PROPERTY(bool newest MEMBER newest FINAL)
    Q_PROPERTY(bool newer MEMBER newer FINAL)
    Q_PROPERTY(bool aur MEMBER aur FINAL)

  public:
    QString repo;
    QString version;
    bool preferred = false;  ///< the repository the package list shows, the default for installs
    bool newest    = false;  ///< the highest version among the sources, when there is more than one
    bool newer     = false;  ///< the version is newer than the installed one
    bool aur       = false;  ///< the AUR, appended when it is enabled and has the package

    bool operator==(const PackageSource&) const = default;
};

namespace alpmdb {

struct Databases {
    QList<Package> packages;
    QString dbPath;  ///< pacman's DBPath
    QStringList repos;  ///< the sync repositories of pacman.conf, in its order
};

/// Reads the local and sync databases configured in pacman.conf (read-only, no lock).
/// Packages shadowed by a repository listed earlier are dropped, like pacman does.
std::expected<Databases, QString> load();

/// Every sync repository that offers `name`, in repository order, also the ones `load`
/// shadows. Opens its own handle, so it may run on any thread.
QList<PackageSource> sources(const QString& name);

/// The version a plain install or update would bring: the offered one, or the
/// installed one when it is ahead (a switched package).
QString baselineVersion(const Package& pkg);

/// The one source to suggest: the newest version above `baseline` (see
/// baselineVersion), ties going to the earlier repository and to any repository over
/// the AUR, which is listed last. The preferred repository is never suggested (the
/// normal buttons cover it), and VCS packages (-git, -svn, ...) never are: their
/// versions cannot be compared between sources. -1 for no suggestion.
int suggestedSource(const QList<PackageSource>& sources, const QString& name, const QString& baseline);

int vercmp(const QString& a, const QString& b);

/// The dependency strings ("foo>=1.2") that neither an installed package nor a package
/// in the repositories satisfies. Opens its own handle, so it may run on any thread.
QStringList unsatisfied(const QStringList& depends);

}  // namespace alpmdb

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "appimageclient.hpp"
#include "aurclient.hpp"
#include "catalog.hpp"
#include "flatpakclient.hpp"
#include "packagemodel.hpp"
#include "packageselection.hpp"
#include "transaction.hpp"
#include "updatenotice.hpp"

#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class IconProvider;
class QQmlEngine;
class QJSEngine;

class Backend : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(PackageModel* packages READ packages CONSTANT FINAL)
    Q_PROPERTY(AurClient* aur READ aur CONSTANT FINAL)
    Q_PROPERTY(Transaction* transaction READ transaction CONSTANT FINAL)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged FINAL)
    Q_PROPERTY(QString error READ error NOTIFY loadingChanged FINAL)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged FINAL)
    Q_PROPERTY(QList<CuratedSection> curated READ curated NOTIFY curatedChanged FINAL)
    Q_PROPERTY(int curatedCount READ curatedCount NOTIFY curatedChanged FINAL)
    Q_PROPERTY(int updateCount READ updateCount NOTIFY revisionChanged FINAL)
    Q_PROPERTY(bool checkingUpdates READ checkingUpdates NOTIFY checkingUpdatesChanged FINAL)
    Q_PROPERTY(bool aurEnabled READ aurEnabled WRITE setAurEnabled NOTIFY aurEnabledChanged FINAL)
    Q_PROPERTY(bool paruAvailable READ paruAvailable NOTIFY paruAvailableChanged FINAL)
    /// cachyos-rate-mirrors is installed; looked up again after every database load
    Q_PROPERTY(bool canRateMirrors READ canRateMirrors NOTIFY revisionChanged FINAL)
    Q_PROPERTY(FlatpakClient* flatpak READ flatpak CONSTANT FINAL)
    Q_PROPERTY(UpdateNotice* updateNotice READ updateNotice CONSTANT FINAL)
    Q_PROPERTY(bool flatpakEnabled READ flatpakEnabled WRITE setFlatpakEnabled NOTIFY flatpakEnabledChanged FINAL)
    Q_PROPERTY(AppImageClient* appImages READ appImages CONSTANT FINAL)
    Q_PROPERTY(bool appImagesEnabled READ appImagesEnabled WRITE setAppImagesEnabled NOTIFY appImagesEnabledChanged FINAL)
    /// The app was started with an AppImage file to add.
    Q_PROPERTY(bool hasStartupFile READ hasStartupFile NOTIFY startupFileChanged FINAL)
    /// The sources of the package `requestSources` was last asked for, each repository
    /// that has it with its version, plus the AUR when it is enabled and has it too.
    Q_PROPERTY(QList<PackageSource> sources READ sources NOTIFY sourcesChanged FINAL)
    /// The package `sources` belongs to.
    Q_PROPERTY(QString sourcesFor READ sourcesFor NOTIFY sourcesChanged FINAL)
    /// The AUR record behind the AUR source, to open its review page with.
    Q_PROPERTY(AurPackage sourceAur READ sourceAur NOTIFY sourcesChanged FINAL)
    /// The one source to suggest switching to (index into `sources`), or -1.
    Q_PROPERTY(int suggestedSource READ suggestedSource NOTIFY sourcesChanged FINAL)
    Q_PROPERTY(QStringList selectedInstall READ selectedInstall NOTIFY selectionChanged FINAL)
    Q_PROPERTY(QStringList selectedRemove READ selectedRemove NOTIFY selectionChanged FINAL)
    /// AUR packages selected for building; each one is reviewed before it is built.
    Q_PROPERTY(QList<AurPackage> selectedAur READ selectedAur NOTIFY selectionChanged FINAL)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)

 public:
    explicit Backend(IconProvider* icons, QObject* parent = nullptr);
    ~Backend() override;

    static Backend* create(QQmlEngine* qmlEngine, QJSEngine* jsEngine);

    PackageModel* packages() { return &m_packages; }
    AurClient* aur() { return &m_aur; }
    Transaction* transaction() { return &m_transaction; }
    bool loading() const { return m_loading; }
    QString error() const { return m_error; }
    int revision() const { return m_revision; }
    /// The curated shelves, holding only the names the repositories have.
    QList<CuratedSection> curated() const { return m_curated; }
    int curatedCount() const { return static_cast<int>(m_curated.size()); }
    int updateCount() const { return m_list.upgradableCount(); }
    bool checkingUpdates() const { return m_checkingUpdates; }
    bool aurEnabled() const { return m_aurEnabled; }
    void setAurEnabled(bool enabled);
    bool paruAvailable() const { return m_paruAvailable; }
    bool canRateMirrors() const;
    FlatpakClient* flatpak() { return &m_flatpak; }
    bool flatpakEnabled() const { return m_flatpakEnabled; }
    void setFlatpakEnabled(bool enabled);
    UpdateNotice* updateNotice() { return &m_updateNotice; }
    AppImageClient* appImages() { return &m_appImages; }
    bool appImagesEnabled() const { return m_appImagesEnabled; }
    void setAppImagesEnabled(bool enabled);
    bool hasStartupFile() const { return !m_startupFile.isEmpty(); }
    void setStartupFile(const QUrl& file) { m_startupFile = file; }
    /// The file from the command line; handed out once.
    Q_INVOKABLE QUrl takeStartupFile();

    QList<PackageSource> sources() const { return m_sources; }
    QString sourcesFor() const { return m_sourcesFor; }
    AurPackage sourceAur() const { return m_sourceAur; }
    int suggestedSource() const { return m_suggested; }
    QStringList selectedInstall() const { return m_selection.install; }
    QStringList selectedRemove() const { return m_selection.remove; }
    QList<AurPackage> selectedAur() const { return m_selection.aur; }
    int selectedCount() const { return m_selection.count(); }
    Q_INVOKABLE bool isSelected(const QString& name) const;
    Q_INVOKABLE void toggleSelected(const QString& name);
    /// Selects an AUR package for building, or an installed one for removal like any other package.
    Q_INVOKABLE bool isAurSelected(const QString& name) const;
    Q_INVOKABLE void toggleAurSelected(const AurPackage& pkg);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE void installSelected();
    Q_INVOKABLE void removeSelected();

    /// Re-reads the pacman databases and the AppStream catalog in the background.
    Q_INVOKABLE void reload();
    /// Everything known about one package. `name` is empty if it is not in the databases.
    Q_INVOKABLE Package package(const QString& name) const;

    Q_INVOKABLE void install(const QString& name);
    /// Installs or switches to the version of `name` from the repository `repo`,
    /// through the normal plan, confirm and password flow.
    Q_INVOKABLE void installFromRepo(const QString& repo, const QString& name);
    /// Fills `sources` for `name` in the background; skipped when it is current already.
    Q_INVOKABLE void requestSources(const QString& name);
    Q_INVOKABLE void remove(const QString& name);
    Q_INVOKABLE void upgradeAll();
    /// Sorts the mirror lists by speed with cachyos-rate-mirrors.
    Q_INVOKABLE void rateMirrors();
    Q_INVOKABLE void installFromAur(const QString& name);
    /// Builds several reviewed AUR packages in one paru run.
    Q_INVOKABLE void installManyFromAur(const QStringList& names);

    Q_INVOKABLE void installFlatpak(const QString& id);
    /// Removes one installed copy, named by its `key`.
    Q_INVOKABLE void removeFlatpak(const QString& key);
    /// Updates every installed Flatpak app and runtime.
    Q_INVOKABLE void updateFlatpaks();
    /// Sets up Flathub as a system-wide remote.
    Q_INVOKABLE void addFlathub();

 signals:
    void loadingChanged();
    void revisionChanged();
    void curatedChanged();
    void sourcesChanged();
    void checkingUpdatesChanged();
    void aurEnabledChanged();
    void paruAvailableChanged();
    void flatpakEnabledChanged();
    void appImagesEnabledChanged();
    void startupFileChanged();
    void selectionChanged();
    /// Something the user asked for could not be done, and `text` says why.
    void notice(const QString& text);

 private:
    void onLoaded(std::expected<catalog::LoadResult, QString> result);
    /// The network and subprocess checks that follow a database load.
    void refreshSources();
    void checkUpdates();
    void onUpdatesChecked(int exitCode, QProcess::ExitStatus status);
    /// Marks the updates checkupdates last listed again, after the package list was read anew.
    void applyKnownUpdates();
    void markUpdates(const QHash<QString, QString>& newVersions);
    void installMany(const QStringList& names);
    void removeMany(const QStringList& names);
    /// Joins the sync sources with the AUR one into `sources` and announces the change.
    void rebuildSources();
    /// Stores a setting and announces it. Returns false when nothing changed.
    bool store(bool& member, bool value, const QString& key, void (Backend::*changed)());

    PackageList m_list;  ///< the only copy of the package data
    PackageModel m_packages{m_list};
    AurClient m_aur;
    FlatpakClient m_flatpak;
    AppImageClient m_appImages;
    Transaction m_transaction;
    UpdateNotice m_updateNotice;
    IconProvider* m_icons;
    QSettings m_settings;
    QProcess m_checkUpdates;
    QFileSystemWatcher m_dbWatcher;  ///< notices pacman runs outside of this app
    QTimer m_dbChanged;
    catalog::CuratedList m_curatedList;
    QList<CuratedSection> m_curated;
    QHash<QString, QString> m_newVersions;  ///< name and new version, as checkupdates last listed them
    QList<PackageSource> m_sources;
    QList<PackageSource> m_syncSources;  ///< the repository part of `m_sources`
    AurPackage m_sourceAur;
    QString m_sourcesFor;
    int m_sourcesRevision   = 0;  ///< the package list revision the sources were requested at
    int m_sourcesGeneration = 0;  ///< answers of older requests are dropped
    int m_suggested         = -1;  ///< index into m_sources to suggest, or -1
    QString m_error;
    int m_revision         = 0;
    bool m_loading         = false;
    bool m_reloadQueued    = false;
    bool m_loadedOnce      = false;
    bool m_checkingUpdates = false;
    bool m_checkOutdated   = false;  ///< the databases were reloaded while checkupdates was running
    bool m_aurEnabled      = false;
    bool m_flatpakEnabled  = false;
    bool m_appImagesEnabled = false;
    QUrl m_startupFile;
    PackageSelection m_selection;
    bool m_paruAvailable   = false;
};

// SPDX-License-Identifier: GPL-3.0-or-later
#include "backend.hpp"
#include "helper/shared.hpp"
#include "iconprovider.hpp"
#include "icontheme.hpp"
#include "memory.hpp"
#include "process.hpp"

#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QQmlEngine>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {
Backend* s_instance = nullptr;
}  // namespace

Backend::Backend(IconProvider* icons, QObject* parent)
  : QObject(parent), m_aur(&m_list), m_icons(icons) {
    Q_ASSERT(s_instance == nullptr);
    s_instance       = this;
    m_aurEnabled     = m_settings.value(u"aur/enabled"_s, false).toBool();
    m_flatpakEnabled = m_settings.value(u"flatpak/enabled"_s, false).toBool();
    m_appImagesEnabled = m_settings.value(u"appimage/enabled"_s, false).toBool();
    m_paruAvailable  = !QStandardPaths::findExecutable(u"paru"_s).isEmpty();

    connect(&m_transaction, &Transaction::finished, this, [this](bool) {
        // a Flatpak operation leaves the pacman databases alone
        if (m_transaction.isFlatpak()) {
            m_flatpak.refresh();
        } else if (m_transaction.kind() != Transaction::RateMirrors) {
            // ranking the mirrors changes no package
            reload();
        }
    });
    connect(&m_flatpak, &FlatpakClient::iconsLoaded, this, [this](const IconIndex& index) { m_icons->setIndex(index, true); });
    connect(&m_appImages, &AppImageClient::iconsLoaded, this, [this](const IconIndex& index) { m_icons->setAppImageIndex(index); });
    m_checkUpdates.setProcessEnvironment(plainEnvironment());
    connect(&m_checkUpdates, &QProcess::finished, this, &Backend::onUpdatesChecked);

    // A transaction touches the database many times; reload once things have settled,
    // and leave it to the transaction itself while one of ours is running.
    m_dbChanged.setSingleShot(true);
    m_dbChanged.setInterval(1500);
    connect(&m_dbWatcher, &QFileSystemWatcher::directoryChanged, &m_dbChanged, qOverload<>(&QTimer::start));
    connect(&m_dbChanged, &QTimer::timeout, this, [this] {
        // a transaction of ours reloads by itself when it ends
        if (m_transaction.state() != Transaction::Running && m_transaction.state() != Transaction::Planning) {
            reload();
        }
    });

    QFile pkglist(u":/qt/qml/CachyOS/PackageInstaller/pkglist.yaml"_s);
    if (pkglist.open(QIODevice::ReadOnly)) {
        m_curatedList = catalog::loadCurated(pkglist);
    } else {
        qWarning("pkglist.yaml is missing from the resources");
    }
    reload();
}

Backend::~Backend() {
    // paru keeps building after the app is gone, so leave its checkouts in place
    if (m_transaction.state() == Transaction::Running) {
        m_aur.keepCheckouts();
    }
}

Backend* Backend::create(QQmlEngine* /*qmlEngine*/, QJSEngine* /*jsEngine*/) {
    Q_ASSERT(s_instance != nullptr);
    QQmlEngine::setObjectOwnership(s_instance, QQmlEngine::CppOwnership);
    return s_instance;
}

bool Backend::store(bool& member, bool value, const QString& key, void (Backend::*changed)()) {
    if (member == value) {
        return false;
    }
    member = value;
    m_settings.setValue(key, value);
    emit(this->*changed)();
    return true;
}

void Backend::setAurEnabled(bool enabled) {
    if (!store(m_aurEnabled, enabled, u"aur/enabled"_s, &Backend::aurEnabledChanged)) {
        return;
    }
    if (enabled) {
        m_aur.checkUpdates();
    } else {
        m_aur.clearUpdates();
        if (!m_selection.aur.isEmpty()) {
            m_selection.aur.clear();
            emit selectionChanged();
        }
        if (!m_sourceAur.name.isEmpty()) {
            m_sourceAur = {};
            rebuildSources();
        }
    }
}

void Backend::setFlatpakEnabled(bool enabled) {
    if (!store(m_flatpakEnabled, enabled, u"flatpak/enabled"_s, &Backend::flatpakEnabledChanged)) {
        return;
    }
    if (enabled) {
        m_flatpak.refresh();
    } else {
        m_flatpak.clear();
    }
}

void Backend::setAppImagesEnabled(bool enabled) {
    if (store(m_appImagesEnabled, enabled, u"appimage/enabled"_s, &Backend::appImagesEnabledChanged) && enabled) {
        m_appImages.refresh();
        m_appImages.checkUpdates(false);
    }
}

QUrl Backend::takeStartupFile() {
    const auto file = std::exchange(m_startupFile, QUrl());
    emit startupFileChanged();
    return file;
}

void Backend::installFlatpak(const QString& id) {
    if (m_flatpakEnabled) {
        m_transaction.prepareFlatpak(Transaction::FlatpakInstall, {m_flatpak.title(id)}, m_flatpak.installArguments(id));
    }
}

void Backend::removeFlatpak(const QString& key) {
    if (m_flatpakEnabled) {
        m_transaction.prepareFlatpak(Transaction::FlatpakRemove, {m_flatpak.installedTitle(key)}, m_flatpak.removeArguments(key),
            m_flatpak.cleanupArguments(key));
    }
}

void Backend::updateFlatpaks() {
    if (m_flatpakEnabled) {
        m_transaction.prepareFlatpak(Transaction::FlatpakUpdate, {}, {u"update"_s, u"--noninteractive"_s});
    }
}

void Backend::addFlathub() {
    if (m_flatpakEnabled && m_flatpak.available()) {
        m_transaction.prepareFlatpak(Transaction::FlatpakSetup, {u"Flathub"_s},
            {u"remote-add"_s, u"--system"_s, u"--if-not-exists"_s, u"flathub"_s, u"https://dl.flathub.org/repo/flathub.flatpakrepo"_s});
    }
}

void Backend::reload() {
    if (m_loading) {
        m_reloadQueued = true;
        return;
    }
    m_loading = true;
    emit loadingChanged();
    // build the theme index with the package list in the background,
    // doesn't need to know context from GUI thread
    // Plasma's platform theme gives no fallback paths, its own icon engine searches the pixmaps
    auto fallbackPaths = QIcon::fallbackSearchPaths() + QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, u"pixmaps"_s, QStandardPaths::LocateDirectory);
    fallbackPaths.removeDuplicates();
    const icontheme::Theme theme{
        .name          = QIcon::themeName(),
        .searchPaths   = QIcon::themeSearchPaths(),
        .fallbackPaths = fallbackPaths,
    };
    QtConcurrent::run([theme] { return std::pair{catalog::load(), icontheme::appIcons(theme)}; })
        .then(this, [this](std::pair<std::expected<catalog::LoadResult, QString>, QHash<QString, QString>> loaded) {
            m_icons->setThemeIndex(std::move(loaded.second));
            onLoaded(std::move(loaded.first));
        });
}

void Backend::onLoaded(std::expected<catalog::LoadResult, QString> result) {
    if (result) {
        m_error = result->packages.packages().isEmpty() ? tr("The pacman databases are empty. Refresh them with a system update.") : QString();
        if (m_dbWatcher.directories().isEmpty()) {
            m_dbWatcher.addPaths({result->dbPath + u"/local"_s, result->dbPath + u"/sync"_s});
        }
        m_updateNotice.setDatabase(result->dbPath, result->repos);
        m_icons->setIndex(std::move(result->icons));
        m_packages.replace([&] { m_list = std::move(result->packages); });
        applyKnownUpdates();
    } else {
        m_error = result.error();
        m_packages.replace([&] { m_list = {}; });
    }
    // the databases as libalpm parsed them, and the previous package list
    releaseFreedMemory();

    QList<CuratedSection> curated;
    for (const auto& section : std::as_const(m_curatedList.sections)) {
        CuratedSection shown{.title = section.title, .names = {}};
        for (const auto& name : section.names) {
            if (const auto* pkg = m_list.find(name); pkg != nullptr && !pkg->foreign()) {
                shown.names << name;
            }
        }
        if (!shown.names.isEmpty()) {
            curated << shown;
        }
    }
    if (curated != m_curated) {
        m_curated = std::move(curated);
        emit curatedChanged();
    }
    m_aur.refreshInstalled();
    if (m_selection.prune(m_list)) {
        emit selectionChanged();
    }

    m_loading = false;
    ++m_revision;
    emit loadingChanged();
    emit revisionChanged();

    if (m_reloadQueued) {
        m_reloadQueued = false;
        reload();
        return;
    }
    // let the first frame through before starting processes and network requests
    QTimer::singleShot(0, this, &Backend::refreshSources);
}

void Backend::applyKnownUpdates() {
    // The sync databases only know what the last refresh saw. Until checkupdates has
    // answered again, its previous answer still holds for all that was not updated since.
    m_newVersions.removeIf([this](const std::pair<const QString&, QString&>& update) {
        const auto* pkg = m_list.find(update.first);
        return pkg == nullptr || !pkg->installed() || alpmdb::vercmp(pkg->installedVersion, update.second) >= 0;
    });
    if (!m_newVersions.isEmpty()) {
        markUpdates(m_newVersions);
    }
}

void Backend::markUpdates(const QHash<QString, QString>& newVersions) {
    if (const auto rows = m_list.applyUpdates(newVersions)) {
        m_packages.updated(rows->first, rows->second);
    }
}

void Backend::refreshSources() {
    const bool first = !std::exchange(m_loadedOnce, true);
    // paru may have been installed or removed, by this app or outside of it
    if (const bool paru = !QStandardPaths::findExecutable(u"paru"_s).isEmpty(); paru != m_paruAvailable) {
        m_paruAvailable = paru;
        emit paruAvailableChanged();
    }
    // also when the flatpak package itself was just installed or removed
    const bool flatpakChanged = m_flatpak.available() == QStandardPaths::findExecutable(u"flatpak"_s).isEmpty();
    if (m_flatpakEnabled && !m_flatpak.loading() && (first || flatpakChanged)) {
        m_flatpak.refresh();
    }
    if (m_appImagesEnabled) {
        m_appImages.refresh();  // cheap, and notices fuse2 being installed
        m_appImages.checkUpdates(false);
    }
    // only after the opt-in: the names of the installed packages are sent to the AUR
    if (m_aurEnabled) {
        m_aur.checkUpdates();
    }
    // every package operation ends in a reload; the notices change far less often
    m_updateNotice.check(std::chrono::minutes(10));
    checkUpdates();
}

void Backend::checkUpdates() {
    if (m_checkUpdates.state() != QProcess::NotRunning) {
        m_checkOutdated = true;
        return;
    }
    const auto program = QStandardPaths::findExecutable(u"checkupdates"_s);
    if (program.isEmpty()) {
        return;  // pacman-contrib is optional; the local sync databases are used as they are
    }
    m_checkingUpdates = true;
    emit checkingUpdatesChanged();
    m_checkUpdates.start(program, {u"--nocolor"_s});
}

void Backend::onUpdatesChecked(int exitCode, QProcess::ExitStatus status) {
    m_checkingUpdates = false;
    emit checkingUpdatesChanged();
    if (std::exchange(m_checkOutdated, false)) {
        // started before the last reload: its answer may name packages that were updated since
        if (!m_loading) {
            checkUpdates();
        }
        return;
    }
    // checkupdates: 0 = updates listed, 2 = no updates, anything else = failure (keep the local view)
    if (status != QProcess::NormalExit || (exitCode != 0 && exitCode != 2) || m_loading) {
        return;
    }
    QHash<QString, QString> versions;
    for (const auto& line : QString::fromUtf8(m_checkUpdates.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts)) {
        // "name 1.0-1 -> 1.1-1"
        if (const auto fields = line.split(u' ', Qt::SkipEmptyParts); fields.size() == 4) {
            versions.insert(fields.at(0), fields.at(3));
        }
    }
    markUpdates(versions);
    m_newVersions = std::move(versions);
    ++m_revision;
    emit revisionChanged();
}

Package Backend::package(const QString& name) const {
    const auto* pkg = m_list.find(name);
    return pkg == nullptr ? Package{} : *pkg;
}

bool Backend::isSelected(const QString& name) const {
    return m_selection.install.contains(name) || m_selection.remove.contains(name);
}

void Backend::toggleSelected(const QString& name) {
    if (m_selection.install.removeOne(name) || m_selection.remove.removeOne(name)) {
        emit selectionChanged();
        return;
    }
    const auto* pkg = m_list.find(name);
    if (pkg == nullptr || (!pkg->installed() && pkg->foreign())) {
        return;
    }
    (pkg->installed() ? m_selection.remove : m_selection.install) << name;
    emit selectionChanged();
}

bool Backend::isAurSelected(const QString& name) const {
    return m_selection.remove.contains(name) || std::ranges::contains(m_selection.aur, name, &AurPackage::name);
}

void Backend::toggleAurSelected(const AurPackage& pkg) {
    if (pkg.installed) {
        toggleSelected(pkg.name);
        return;
    }
    if (m_selection.aur.removeIf([&pkg](const AurPackage& entry) { return entry.name == pkg.name; }) == 0) {
        if (pkg.inRepos || !m_aurEnabled || m_list.find(pkg.name) != nullptr || isSelected(pkg.name)) {
            return;
        }
        m_selection.aur << pkg;
    }
    emit selectionChanged();
}

void Backend::clearSelection() {
    if (selectedCount() == 0) {
        return;
    }
    m_selection = {};
    emit selectionChanged();
}

void Backend::installSelected() {
    installMany(m_selection.install);
}

void Backend::removeSelected() {
    removeMany(m_selection.remove);
}

void Backend::install(const QString& name) {
    installMany({name});
}

void Backend::installFromRepo(const QString& repo, const QString& name) {
    m_transaction.prepare(Transaction::Install, {repo + u'/' + name});
}

void Backend::requestSources(const QString& name) {
    if (name.isEmpty() || (m_sourcesFor == name && m_sourcesRevision == m_revision)) {
        return;
    }
    const bool renamed = m_sourcesFor != name;
    m_sourcesFor       = name;
    m_sourcesRevision  = m_revision;
    m_syncSources.clear();
    m_sourceAur = {};
    // hide the previous package's sources until the new ones arrive
    rebuildSources();
    const auto generation = ++m_sourcesGeneration;
    if (renamed) {
        emit sourcesChanged();
    }
    // opens its own libalpm handle, so it may run in the background
    QtConcurrent::run([name] { return alpmdb::sources(name); }).then(this, [this, name, generation](QList<PackageSource> found) {
        releaseFreedMemory();  // the databases read for the lookup
        if (generation != m_sourcesGeneration) {
            return;
        }
        if (const auto* pkg = m_list.find(name); pkg != nullptr) {
            const auto baseline = alpmdb::baselineVersion(*pkg);
            for (auto& source : found) {
                source.preferred = source.repo == pkg->repo;
                source.newer     = alpmdb::vercmp(source.version, baseline) > 0;
            }
        }
        m_syncSources = found;
        rebuildSources();
    });
    if (m_aurEnabled) {
        m_aur.lookup(name, [this, generation](const AurPackage& found) {
            if (generation != m_sourcesGeneration) {
                return;
            }
            m_sourceAur = found;
            rebuildSources();
        });
    }
}

void Backend::rebuildSources() {
    auto all = m_syncSources;
    if (!m_sourceAur.name.isEmpty()) {
        PackageSource aur{.repo = u"aur"_s, .version = m_sourceAur.version, .aur = true};
        if (!all.isEmpty() && std::ranges::all_of(all, [&](const auto& source) { return alpmdb::vercmp(aur.version, source.version) > 0; })) {
            std::ranges::for_each(all, [](auto& source) { source.newest = false; });
            aur.newest = true;
        }
        all.append(aur);
    }
    int suggested = -1;
    if (const auto* pkg = m_list.find(m_sourcesFor); pkg != nullptr) {
        // newer than both what is installed and what a plain install or update would get
        // the review page does not build what the repositories have, so then the AUR, which
        // is the last entry, is only listed
        suggested = alpmdb::suggestedSource(m_sourceAur.inRepos ? m_syncSources : all, m_sourcesFor, alpmdb::baselineVersion(*pkg));
    }
    if (all != m_sources || suggested != m_suggested) {
        m_sources   = all;
        m_suggested = suggested;
        emit sourcesChanged();
    }
}

void Backend::installMany(const QStringList& names) {
    QList<Addon> companions;
    for (const auto& name : names) {
        for (const auto& companion : m_curatedList.companions.value(name)) {
            if (const auto* pkg = m_list.find(companion); pkg && !pkg->foreign() && !pkg->installed() && !names.contains(companion)
                && !std::ranges::contains(companions, companion, &Addon::name)) {
                companions.append({companion, pkg->summary, true});
            }
        }
    }
    if (!names.isEmpty()) {
        m_transaction.prepare(Transaction::Install, names, companions);
    }
}

void Backend::remove(const QString& name) {
    removeMany({name});
}

void Backend::removeMany(const QStringList& names) {
    QStringList targets;
    for (const auto& name : names) {
        if (const auto* pkg = m_list.find(name); pkg != nullptr && pkg->installed() && !targets.contains(name)) {
            targets << name;
        }
    }
    if (!targets.isEmpty()) {
        m_transaction.prepare(Transaction::Remove, targets);
    }
}

void Backend::upgradeAll() {
    // a notice may have been published since the last look; the dialog waits for the answer
    m_updateNotice.check();
    m_transaction.prepare(Transaction::Upgrade, {});
}

bool Backend::canRateMirrors() const {
    return QFileInfo(QString::fromLatin1(helper::kRateMirrors)).isExecutable();
}

void Backend::rateMirrors() {
    if (canRateMirrors()) {
        m_transaction.prepare(Transaction::RateMirrors, {});
    }
}

void Backend::installFromAur(const QString& name) {
    installManyFromAur({name});
}

void Backend::installManyFromAur(const QStringList& names) {
    if (m_aurEnabled && m_paruAvailable && !names.isEmpty()) {
        const auto directories = m_aur.buildDirectories(names);
        if (!directories) {
            emit notice(directories.error());
            return;
        }
        m_transaction.prepareAur(names, *directories, m_aur.buildWorkingDirectory());
    }
}

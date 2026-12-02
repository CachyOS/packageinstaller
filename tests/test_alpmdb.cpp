// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpmdb.hpp"
#include "pi/pacman_conf.hpp"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

namespace {

struct PkgMeta {
    QString description{};
    QStringList depends{};
    QStringList optdepends{};
    QStringList provides{};
    QStringList conflicts{};
    QStringList replaces{};
    qint64 csize = 1024;
    qint64 isize = 4096;
};

QString formatSection(const QString& header, const QStringList& values) {
    if (values.isEmpty()) {
        return {};
    }
    return u"\n%"_s + header + u"%\n"_s + values.join(u'\n') + u'\n';
}

struct DbFixture {
    QTemporaryDir root;
    QString stageDir;
    QStringList syncEntries;

    bool init() {
        if (!root.isValid()) {
            return false;
        }
        const QDir dir(root.path());
        stageDir = root.filePath(u"stage"_s);
        if (!dir.mkpath(u"local"_s) || !dir.mkpath(u"sync"_s) || !dir.mkpath(u"cache"_s) || !dir.mkpath(u"stage"_s)) {
            return false;
        }
        QFile dbVersion(root.filePath(u"local/ALPM_DB_VERSION"_s));
        if (!dbVersion.open(QIODevice::WriteOnly)) {
            return false;
        }
        dbVersion.write("9\n");
        return true;
    }

    pi::pacman_conf::Config config() const {
        return {
            .db_path       = root.path().toStdString(),
            .repos         = {"extra"},
            .architectures = {"x86_64"},
            .cache_dirs    = {root.filePath(u"cache"_s).toStdString()},
        };
    }

    bool addLocal(const QString& name, const QString& version, const PkgMeta& meta = {}) const {
        const auto rel = u"local/%1-%2"_s.arg(name, version);
        if (!QDir(root.path()).mkpath(rel)) {
            return false;
        }
        QString desc = u"%NAME%\n%1\n\n%VERSION%\n%2\n\n%ARCH%\nx86_64\n\n%SIZE%\n%3\n"_s
                           .arg(name, version)
                           .arg(meta.isize);
        if (!meta.description.isEmpty()) {
            desc += u"\n%DESC%\n%1\n"_s.arg(meta.description);
        }
        desc += formatSection(u"DEPENDS"_s, meta.depends);
        desc += formatSection(u"OPTDEPENDS"_s, meta.optdepends);
        desc += formatSection(u"PROVIDES"_s, meta.provides);
        desc += formatSection(u"CONFLICTS"_s, meta.conflicts);
        desc += formatSection(u"REPLACES"_s, meta.replaces);
        desc += u'\n';

        QFile file(root.filePath(rel + u"/desc"_s));
        QFile files(root.filePath(rel + u"/files"_s));
        return file.open(QIODevice::WriteOnly) && file.write(desc.toUtf8()) >= 0
            && files.open(QIODevice::WriteOnly) && files.write("%FILES%\n\n") >= 0;
    }

    bool addSync(const QString& name, const QString& version, const PkgMeta& meta = {}) {
        const auto entry = u"%1-%2"_s.arg(name, version);
        if (!QDir(stageDir).mkpath(entry)) {
            return false;
        }
        QString desc = u"%FILENAME%\n%1-x86_64.pkg.tar.zst\n\n%NAME%\n%2\n\n%VERSION%\n%3\n\n"
                       "%CSIZE%\n%4\n\n%ISIZE%\n%5\n\n%ARCH%\nx86_64\n"_s
                           .arg(entry, name, version)
                           .arg(meta.csize)
                           .arg(meta.isize);
        if (!meta.description.isEmpty()) {
            desc += u"\n%DESC%\n%1\n"_s.arg(meta.description);
        }
        desc += formatSection(u"DEPENDS"_s, meta.depends);
        desc += formatSection(u"OPTDEPENDS"_s, meta.optdepends);
        desc += formatSection(u"PROVIDES"_s, meta.provides);
        desc += formatSection(u"CONFLICTS"_s, meta.conflicts);
        desc += formatSection(u"REPLACES"_s, meta.replaces);
        desc += u'\n';

        QFile file(stageDir + u'/' + entry + u"/desc"_s);
        if (!file.open(QIODevice::WriteOnly) || file.write(desc.toUtf8()) < 0) {
            return false;
        }
        syncEntries << entry;
        return true;
    }

    bool buildSyncDb() const {
        QStringList args{u"-cf"_s, root.filePath(u"sync/extra.db"_s), u"-C"_s, stageDir};
        args << syncEntries;
        QProcess tar;
        tar.start(u"bsdtar"_s, args);
        return tar.waitForFinished() && tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0;
    }
};

const Package* findPkg(const QList<Package>& packages, const QString& name) {
    for (const auto& pkg : packages) {
        if (pkg.name == name) {
            return &pkg;
        }
    }
    return nullptr;
}

}  // namespace

class TestAlpmDb : public QObject {
    Q_OBJECT

 private slots:
    void loadBidirectionalConflicts() {
        {
            DbFixture fx;
            QVERIFY(fx.init());
            QVERIFY(fx.addLocal(u"wine"_s, u"11.22-1"_s));
            QVERIFY(fx.addSync(u"wine-staging"_s, u"11.22-1"_s, {.provides = {u"wine=11.22"_s}, .conflicts = {u"wine"_s}}));
            QVERIFY(fx.addSync(u"foo"_s, u"1.0-1"_s, {.conflicts = {u"wine"_s}}));
            QVERIFY(fx.buildSyncDb());

            const auto db = alpmdb::load(fx.config());
            QVERIFY(db.has_value());
            const auto* staging = findPkg(db->packages, u"wine-staging"_s);
            const auto* foo     = findPkg(db->packages, u"foo"_s);
            QVERIFY(staging != nullptr);
            QVERIFY(foo != nullptr);
            QCOMPARE(staging->conflictsInstalled, QStringList{u"wine"_s});
            QCOMPARE(staging->replacesInstalled, true);
            QCOMPARE(foo->conflictsInstalled, QStringList{u"wine"_s});
            QCOMPARE(foo->replacesInstalled, false);
        }
        {
            DbFixture fx;
            QVERIFY(fx.init());
            QVERIFY(fx.addLocal(u"wine-staging"_s, u"11.22-1"_s, {.provides = {u"wine=11.22"_s}, .conflicts = {u"wine"_s}}));
            QVERIFY(fx.addSync(u"wine"_s, u"11.22-1"_s));
            QVERIFY(fx.buildSyncDb());

            const auto db = alpmdb::load(fx.config());
            QVERIFY(db.has_value());
            const auto* wine = findPkg(db->packages, u"wine"_s);
            QVERIFY(wine != nullptr);
            QCOMPARE(wine->conflictsInstalled, QStringList{u"wine-staging"_s});
            QCOMPARE(wine->replacesInstalled, true);
        }
    }

    void planDropInConflictWithDependents() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"wine"_s, u"11.22-1"_s));
        QVERIFY(fx.addLocal(u"winetricks"_s, u"20260101-1"_s, {.depends = {u"wine"_s}}));
        QVERIFY(fx.addSync(u"wine-staging"_s, u"11.22-1"_s,
            {.provides = {u"wine=11.22"_s}, .conflicts = {u"wine"_s}, .csize = 2048}));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Install, {u"wine-staging"_s}, fx.config());
        QVERIFY2(res.error.isEmpty(), qPrintable(res.error));
        QCOMPARE(res.downloadSize, 2048);
        QCOMPARE(res.conflicts.size(), 1);
        QCOMPARE(res.conflicts.front().incoming, u"wine-staging"_s);
        QCOMPARE(res.conflicts.front().removing, u"wine"_s);
        QCOMPARE(res.conflicts.front().removingVersion, u"11.22-1"_s);
        QCOMPARE(res.conflicts.front().dropIn, true);
        QCOMPARE(res.items.size(), 2);
        QCOMPARE(res.items.at(0).name, u"wine"_s);
        QCOMPARE(res.items.at(0).removing, true);
        QCOMPARE(res.items.at(0).conflict, true);
        QCOMPARE(res.items.at(1).name, u"wine-staging"_s);
        QCOMPARE(res.items.at(1).removing, false);
        QCOMPARE(res.items.at(1).requested, true);
    }

    void planDestructiveConflict() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"alpha"_s, u"1.0-1"_s));
        QVERIFY(fx.addSync(u"beta"_s, u"1.0-1"_s, {.conflicts = {u"alpha"_s}}));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Install, {u"beta"_s}, fx.config());
        QVERIFY2(res.error.isEmpty(), qPrintable(res.error));
        QCOMPARE(res.conflicts.size(), 1);
        QCOMPARE(res.conflicts.front().dropIn, false);
        QCOMPARE(res.conflicts.front().removing, u"alpha"_s);
    }

    void planUnresolvableConflict() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"old-lib"_s, u"1.0-1"_s));
        QVERIFY(fx.addLocal(u"app"_s, u"1.0-1"_s, {.depends = {u"old-lib"_s}}));
        QVERIFY(fx.addSync(u"new-pkg"_s, u"2.0-1"_s, {.conflicts = {u"old-lib"_s}}));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Install, {u"new-pkg"_s}, fx.config());
        QVERIFY(!res.error.isEmpty());
        QVERIFY2(res.error.contains(u"new-pkg"_s), qPrintable(res.error));
        QVERIFY2(res.error.contains(u"old-lib"_s), qPrintable(res.error));
        QVERIFY2(res.error.contains(u"app"_s), qPrintable(res.error));
    }

    void planUpgradeConflict() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"jack2"_s, u"1.9.22-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addLocal(u"app"_s, u"1.0-1"_s, {.depends = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"jack2"_s, u"1.9.22-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"app"_s, u"1.0-2"_s, {.depends = {u"pipewire-jack"_s}}));
        QVERIFY(fx.addSync(u"pipewire-jack"_s, u"1:1.2.7-1"_s,
            {.provides = {u"jack"_s}, .conflicts = {u"jack2"_s}}));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Upgrade, {}, fx.config());
        QVERIFY2(res.error.isEmpty(), qPrintable(res.error));
        QCOMPARE(res.conflicts.size(), 1);
        QCOMPARE(res.conflicts.front().incoming, u"pipewire-jack"_s);
        QCOMPARE(res.conflicts.front().removing, u"jack2"_s);
        QCOMPARE(res.conflicts.front().dropIn, true);
    }

    void planUpgradeReplaces() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"sdl2"_s, u"2.30-1"_s));
        QVERIFY(fx.addSync(u"sdl2-compat"_s, u"2.32-1"_s,
            {.provides = {u"sdl2=2.32"_s}, .conflicts = {u"sdl2"_s}, .replaces = {u"sdl2"_s}}));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Upgrade, {}, fx.config());
        QVERIFY2(res.error.isEmpty(), qPrintable(res.error));
        QVERIFY(res.conflicts.isEmpty());
        QCOMPARE(res.replaced, QStringList{u"sdl2"_s});
        QCOMPARE(res.items.size(), 2);
        QCOMPARE(res.items.at(0).name, u"sdl2"_s);
        QCOMPARE(res.items.at(0).removing, true);
        QCOMPARE(res.items.at(0).conflict, false);
        QCOMPARE(res.items.at(1).name, u"sdl2-compat"_s);
        QCOMPARE(res.items.at(1).removing, false);
    }

    void planRemoveBlockedByDependent() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"wine"_s, u"11.22-1"_s));
        QVERIFY(fx.addLocal(u"winetricks"_s, u"20260101-1"_s, {.depends = {u"wine"_s}}));
        QVERIFY(fx.addSync(u"wine"_s, u"11.22-1"_s));
        QVERIFY(fx.buildSyncDb());

        const auto res = alpmdb::plan(alpmdb::PlanOp::Remove, {u"wine"_s}, fx.config());
        QCOMPARE(res.error, u"wine cannot be removed: 1 installed package(s) depend on it.\nNeeded by: winetricks"_s);
    }

    void loadOptDependsMetadata() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"pipewire-jack"_s, u"1.0-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"jack2"_s, u"1.9.22-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"pipewire-jack"_s, u"1.0-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"app"_s, u"1.0-1"_s,
            {.optdepends = {
                 u"jack: audio routing"_s,
                 u"extra-codec"_s,
                 u"aur-only-tool: external helper"_s,
             }}));
        QVERIFY(fx.addSync(u"extra-codec"_s, u"2.0-1"_s, {.description = u"Fallback codec description"_s}));
        QVERIFY(fx.buildSyncDb());

        const auto db = alpmdb::load(fx.config());
        QVERIFY(db.has_value());
        const auto* app = findPkg(db->packages, u"app"_s);
        QVERIFY(app != nullptr);
        QCOMPARE(app->optDepends.size(), 3);

        // Even though jack2 comes first in the sync repo, the installed provider (pipewire-jack) wins.
        QCOMPARE(app->optDepends.at(0).name, u"jack"_s);
        QCOMPARE(app->optDepends.at(0).packageName, u"pipewire-jack"_s);
        QCOMPARE(app->optDepends.at(0).description, u"audio routing"_s);
        QCOMPARE(app->optDepends.at(0).installed, true);
        QCOMPARE(app->optDepends.at(0).available, true);

        QCOMPARE(app->optDepends.at(1).name, u"extra-codec"_s);
        QCOMPARE(app->optDepends.at(1).packageName, u"extra-codec"_s);
        QCOMPARE(app->optDepends.at(1).description, u"Fallback codec description"_s);
        QCOMPARE(app->optDepends.at(1).installed, false);
        QCOMPARE(app->optDepends.at(1).available, true);

        QCOMPARE(app->optDepends.at(2).name, u"aur-only-tool"_s);
        QCOMPARE(app->optDepends.at(2).packageName, QString());
        QCOMPARE(app->optDepends.at(2).description, u"external helper"_s);
        QCOMPARE(app->optDepends.at(2).installed, false);
        QCOMPARE(app->optDepends.at(2).available, false);
    }

    void discoverUnsatisfiedOptionals() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"already-installed"_s, u"1.0-1"_s));
        QVERIFY(fx.addLocal(u"pipewire-jack"_s, u"1.0-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"jack2"_s, u"1.9.22-1"_s, {.provides = {u"jack"_s}}));
        QVERIFY(fx.addSync(u"app"_s, u"1.0-1"_s,
            {.depends       = {u"pulled-dep"_s},
                .optdepends = {
                    u"already-installed: skipped local"_s,
                    u"jack: skipped because satisfied by installed provider"_s,
                    u"pulled-dep: skipped because already in add list"_s,
                    u"missing-aur: skipped because unavailable"_s,
                    u"addon-a: adds feature A"_s,
                }}));
        QVERIFY(fx.addSync(u"pulled-dep"_s, u"1.0-1"_s));
        QVERIFY(fx.addSync(u"companion-pkg"_s, u"1.0-1"_s, {.description = u"Curated companion"_s}));
        QVERIFY(fx.addSync(u"addon-a"_s, u"1.0-1"_s));
        QVERIFY(fx.buildSyncDb());

        const auto opts = alpmdb::discoverOptionals({u"app"_s}, {u"companion-pkg"_s, u"already-installed"_s}, fx.config());
        QCOMPARE(opts.size(), 2);
        QCOMPARE(opts.at(0), (alpmdb::OptionalCandidate{.name = u"companion-pkg"_s, .description = u"Curated companion"_s, .companion = true}));
        QCOMPARE(opts.at(1), (alpmdb::OptionalCandidate{.name = u"addon-a"_s, .description = u"adds feature A"_s, .companion = false}));
    }

    void planOptionalTargetsAndConflicts() {
        DbFixture fx;
        QVERIFY(fx.init());
        QVERIFY(fx.addLocal(u"legacy-addon"_s, u"1.0-1"_s));
        QVERIFY(fx.addSync(u"app"_s, u"1.0-1"_s, {.csize = 1000}));
        QVERIFY(fx.addSync(u"opt-conflict"_s, u"2.0-1"_s,
            {.provides = {u"legacy-addon"_s}, .conflicts = {u"legacy-addon"_s}, .csize = 2000}));
        QVERIFY(fx.addSync(u"opt-rival"_s, u"1.0-1"_s, {.conflicts = {u"opt-conflict"_s}, .csize = 500}));
        QVERIFY(fx.buildSyncDb());

        const auto base = alpmdb::plan(alpmdb::PlanOp::Install, {u"app"_s}, fx.config());
        QVERIFY2(base.error.isEmpty(), qPrintable(base.error));
        QCOMPARE(base.downloadSize, 1000);
        QVERIFY(base.conflicts.isEmpty());
        QVERIFY(base.addedOptionals.isEmpty());

        const auto withOpt = alpmdb::plan(alpmdb::PlanOp::Install, {u"app"_s}, fx.config(), {u"opt-conflict"_s});
        QVERIFY2(withOpt.error.isEmpty(), qPrintable(withOpt.error));
        QCOMPARE(withOpt.downloadSize, 3000);
        QCOMPARE(withOpt.conflicts.size(), 1);
        QCOMPARE(withOpt.conflicts.front().incoming, u"opt-conflict"_s);
        QCOMPARE(withOpt.conflicts.front().removing, u"legacy-addon"_s);
        QCOMPARE(withOpt.addedOptionals, QStringList{u"opt-conflict"_s});

        const auto mutual = alpmdb::plan(alpmdb::PlanOp::Install, {u"app"_s}, fx.config(), {u"opt-conflict"_s, u"opt-rival"_s});
        QVERIFY(!mutual.error.isEmpty());
        QVERIFY2(mutual.error.contains(u"opt-conflict"_s) && mutual.error.contains(u"opt-rival"_s), qPrintable(mutual.error));
    }
};

QTEST_GUILESS_MAIN(TestAlpmDb)
#include "test_alpmdb.moc"

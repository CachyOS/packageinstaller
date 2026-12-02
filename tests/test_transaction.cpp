// SPDX-License-Identifier: GPL-3.0-or-later
#include "helper/shared.hpp"
#include "transaction.hpp"

#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

namespace {

bool writeExecutable(const QString& path, const QByteArray& content) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (file.write(content) < 0) {
        return false;
    }
    return file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void touch(const QString& path) {
    QFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.close();
    }
}

}  // namespace

class TestTransaction : public QObject {
    Q_OBJECT

 private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        m_pkexec       = m_dir.filePath(u"pkexec"_s);
        m_helper       = m_dir.filePath(u"fake-helper"_s);
        m_log          = m_dir.filePath(u"helper-calls.log"_s);
        m_conflictFlag = m_dir.filePath(u"conflict-once.flag"_s);
        m_failFlag     = m_dir.filePath(u"fail-generic.flag"_s);

        QVERIFY(writeExecutable(m_pkexec, "#!/bin/sh\nexec \"$@\"\n"));
        const auto script = QStringLiteral(
            "#!/bin/sh\n"
            "echo \"%1$*\" >&2\n"
            "printf '%s\\n' \"$*\" >> '%2'\n"
            "if [ -f '%3' ]; then\n"
            "    rm -f '%3'\n"
            "    echo ':: pipewire-jack-1:1.2.7-1 and jack2-1.9.22-1 are in conflict'\n"
            "    echo 'error: failed to prepare transaction (conflicting dependencies)'\n"
            "    exit 1\n"
            "fi\n"
            "if [ -f '%4' ]; then\n"
            "    rm -f '%4'\n"
            "    echo 'error: failed retrieving file foo.pkg.tar.zst from mirror : 404'\n"
            "    exit 1\n"
            "fi\n"
            "exit 0\n")
                                .arg(QLatin1StringView(helper::kStarted), m_log, m_conflictFlag, m_failFlag);
        QVERIFY(writeExecutable(m_helper, script.toUtf8()));

        qputenv("CACHYOS_PI_PKEXEC", m_pkexec.toUtf8());
        qputenv("CACHYOS_PI_HELPER", m_helper.toUtf8());
    }

    void cleanup() {
        QFile::remove(m_log);
        QFile::remove(m_conflictFlag);
        QFile::remove(m_failFlag);
    }

    void installWithConflictPassesReplace() {
        QMutex mu;
        alpmdb::PlanOp seenOp = alpmdb::PlanOp::Remove;
        QStringList seenTargets;

        Transaction tx;
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) {
            return QList<alpmdb::OptionalCandidate>{};
        });
        tx.setPlanner([&](alpmdb::PlanOp op, const QStringList& targets, const QString&, const QStringList&) {
            {
                QMutexLocker lock(&mu);
                seenOp      = op;
                seenTargets = targets;
            }
            return alpmdb::PlanResult{
                .items = {
                    {.name = u"wine"_s, .version = u"11.22-1"_s, .requested = true, .removing = true, .conflict = true},
                    {.name = u"wine-staging"_s, .version = u"11.22-1"_s, .requested = true, .removing = false, .conflict = false},
                },
                .conflicts      = {{.incoming = u"wine-staging"_s, .removing = u"wine"_s, .removingVersion = u"11.22-1"_s, .dropIn = true}},
                .replaced       = {},
                .addedOptionals = {},
                .downloadSize   = 4096,
                .error          = {},
            };
        });

        tx.prepare(Transaction::Install, {u"wine-staging"_s});
        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        {
            QMutexLocker lock(&mu);
            QCOMPARE(seenOp, alpmdb::PlanOp::Install);
            QCOMPARE(seenTargets, QStringList{u"wine-staging"_s});
        }
        QVERIFY(tx.hasConflicts());
        QVERIFY(!tx.destructiveConflict());
        QVERIFY(tx.mixedPlan());
        QCOMPARE(tx.planCount(), 2);
        QCOMPARE(tx.confirmLabel(), u"Replace and install"_s);

        QSignalSpy done(&tx, &Transaction::finished);
        tx.confirm();
        QVERIFY(done.wait(5000));
        QCOMPARE(tx.state(), Transaction::Finished);
        QCOMPARE(tx.success(), true);
        QCOMPARE(readText(m_log).trimmed(), u"install --replace wine-staging"_s);
        tx.dismiss();
        QCOMPARE(tx.state(), Transaction::Idle);
    }

    void optionalSelectionUpdatesModelInPlaceAndPassesAsdeps() {
        QMutex mu;
        QStringList discTargets;
        QStringList discCompanions;
        alpmdb::PlanOp lastOp = alpmdb::PlanOp::Remove;
        QStringList lastTargets;

        Transaction tx;
        tx.setOptionalDiscoverer([&](const QStringList& targets, const QStringList& companions, const QString&) {
            {
                QMutexLocker lock(&mu);
                discTargets    = targets;
                discCompanions = companions;
            }
            return QList<alpmdb::OptionalCandidate>{
                {.name = u"vivaldi-ffmpeg-codecs"_s, .description = u"Proprietary media codecs"_s, .companion = true},
                {.name = u"conflict-addon"_s, .description = u"Alternative media plugin"_s, .companion = false},
            };
        });
        tx.setPlanner([&](alpmdb::PlanOp op, const QStringList& targets, const QString&, const QStringList& optionals) {
            {
                QMutexLocker lock(&mu);
                lastOp      = op;
                lastTargets = targets;
            }
            if (optionals.contains(u"conflict-addon"_s)) {
                return alpmdb::PlanResult{
                    .items = {
                        {.name = u"legacy-addon"_s, .version = u"1.0-1"_s, .requested = true, .removing = true, .conflict = true},
                        {.name = u"vivaldi"_s, .version = u"7.0-1"_s, .requested = true, .removing = false, .conflict = false},
                        {.name = u"conflict-addon"_s, .version = u"2.0-1"_s, .requested = true, .removing = false, .conflict = false},
                        {.name = u"vivaldi-ffmpeg-codecs"_s, .version = u"130-1"_s, .requested = true, .removing = false, .conflict = false},
                    },
                    .conflicts      = {{.incoming = u"conflict-addon"_s, .removing = u"legacy-addon"_s, .removingVersion = u"1.0-1"_s, .dropIn = true}},
                    .replaced       = {},
                    .addedOptionals = optionals,
                    .downloadSize   = 6144,
                    .error          = {},
                };
            }
            return alpmdb::PlanResult{
                .items = {
                    {.name = u"vivaldi"_s, .version = u"7.0-1"_s, .requested = true, .removing = false, .conflict = false},
                    {.name = u"vivaldi-ffmpeg-codecs"_s, .version = u"130-1"_s, .requested = true, .removing = false, .conflict = false},
                },
                .conflicts      = {},
                .replaced       = {},
                .addedOptionals = optionals,
                .downloadSize   = 2048,
                .error          = {},
            };
        });

        tx.prepareInstall({u"vivaldi"_s}, {u"vivaldi-ffmpeg-codecs"_s});
        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        {
            QMutexLocker lock(&mu);
            QCOMPARE(discTargets, QStringList{u"vivaldi"_s});
            QCOMPARE(discCompanions, QStringList{u"vivaldi-ffmpeg-codecs"_s});
            QCOMPARE(lastOp, alpmdb::PlanOp::Install);
            QCOMPARE(lastTargets, QStringList{u"vivaldi"_s});
        }
        QCOMPARE(tx.optionalCount(), 2);
        QCOMPARE(tx.selectedOptionalCount(), 1);
        QVERIFY(tx.hasPrecheckedOptionals());
        QVERIFY(!tx.hasConflicts());
        QCOMPARE(tx.confirmLabel(), u"Install"_s);
        QCOMPARE(tx.planCount(), 2);

        // H2: toggling an optional emits dataChanged on that row without resetting the model.
        QSignalSpy resetSpy(tx.optionals(), &QAbstractItemModel::modelReset);
        QSignalSpy dataSpy(tx.optionals(), &QAbstractItemModel::dataChanged);

        tx.toggleOptional(u"conflict-addon"_s);
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(dataSpy.count(), 1);
        QCOMPARE(dataSpy.at(0).at(0).toModelIndex().row(), 1);
        QCOMPARE(tx.state(), Transaction::Confirm);
        QTRY_VERIFY(!tx.replanning() && tx.hasConflicts());
        QCOMPARE(tx.selectedOptionalCount(), 2);
        QCOMPARE(tx.confirmLabel(), u"Replace and install"_s);
        QVERIFY(tx.conflictNotice().contains(u"conflict-addon"_s));
        QVERIFY(tx.conflictNotice().contains(u"legacy-addon"_s));
        QCOMPARE(tx.planCount(), 4);

        tx.toggleOptional(u"conflict-addon"_s);
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(dataSpy.count(), 2);
        QTRY_VERIFY(!tx.replanning() && !tx.hasConflicts());
        QCOMPARE(tx.selectedOptionalCount(), 1);
        QCOMPARE(tx.confirmLabel(), u"Install"_s);

        tx.toggleOptional(u"conflict-addon"_s);
        QTRY_VERIFY(!tx.replanning() && tx.hasConflicts());

        QSignalSpy done(&tx, &Transaction::finished);
        tx.confirm();
        QVERIFY(done.wait(5000));
        QCOMPARE(tx.state(), Transaction::Finished);
        QCOMPARE(tx.success(), true);
        QCOMPARE(readText(m_log).trimmed(),
            u"install --replace vivaldi --asdeps vivaldi-ffmpeg-codecs conflict-addon"_s);
        tx.dismiss();
    }

    void installAddonDirectlyUsesAsdeps() {
        Transaction tx;
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) {
            return QList<alpmdb::OptionalCandidate>{};
        });
        tx.setPlanner([](alpmdb::PlanOp, const QStringList& targets, const QString&, const QStringList&) {
            return alpmdb::PlanResult{
                .items          = {{.name = targets.value(0), .version = u"1.0-1"_s, .requested = true, .removing = false, .conflict = false}},
                .conflicts      = {},
                .replaced       = {},
                .addedOptionals = {},
                .downloadSize   = 512,
                .error          = {},
            };
        });

        tx.prepareInstall({u"yt-dlp"_s}, {}, true);
        QTRY_COMPARE(tx.state(), Transaction::Confirm);

        QSignalSpy done(&tx, &Transaction::finished);
        tx.confirm();
        QVERIFY(done.wait(5000));
        QCOMPARE(tx.success(), true);
        QCOMPARE(readText(m_log).trimmed(), u"install --asdeps yt-dlp"_s);
        tx.dismiss();
    }

    void confirmDuringReplanIsIgnored() {
        QSemaphore enteredReplan;
        QSemaphore releaseReplan;
        bool gateNextPlan = false;

        Transaction tx;
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) {
            return QList<alpmdb::OptionalCandidate>{
                {.name = u"addon-a"_s, .description = u"Desc"_s, .companion = false},
            };
        });
        tx.setPlanner([&](alpmdb::PlanOp, const QStringList&, const QString&, const QStringList& opts) {
            if (gateNextPlan) {
                enteredReplan.release();
                releaseReplan.acquire();
            }
            alpmdb::PlanResult res;
            res.items.push_back({.name = u"app"_s, .version = u"1.0-1"_s, .requested = true, .removing = false, .conflict = false});
            res.addedOptionals = opts;
            res.downloadSize   = 1024;
            return res;
        });

        tx.prepareInstall({u"app"_s});
        QTRY_COMPARE(tx.state(), Transaction::Confirm);

        gateNextPlan = true;
        tx.toggleOptional(u"addon-a"_s);
        QVERIFY(enteredReplan.tryAcquire(1, 5000));
        QVERIFY(tx.replanning());

        // Calling confirm() while replanning must be a no-op and never launch the helper.
        tx.confirm();
        QCOMPARE(tx.state(), Transaction::Confirm);
        QVERIFY(readText(m_log).isEmpty());

        releaseReplan.release();
        QTRY_VERIFY(!tx.replanning());

        QSignalSpy done(&tx, &Transaction::finished);
        tx.confirm();
        QVERIFY(done.wait(5000));
        QCOMPARE(readText(m_log).trimmed(), u"install app --asdeps addon-a"_s);
        tx.dismiss();
    }

    void cancelDuringInitialInstallPlanningDiscardsStalePlan() {
        QSemaphore firstStarted;
        QSemaphore releaseFirst;

        Transaction tx;
        tx.setOptionalDiscoverer([&](const QStringList& targets, const QStringList&, const QString&) {
            if (targets.contains(u"slow-pkg"_s)) {
                firstStarted.release();
                releaseFirst.acquire();
                return QList<alpmdb::OptionalCandidate>{
                    {.name = u"slow-opt"_s, .description = u"Stale"_s, .companion = true},
                };
            }
            return QList<alpmdb::OptionalCandidate>{
                {.name = u"fast-opt"_s, .description = u"Fresh"_s, .companion = false},
            };
        });
        tx.setPlanner([](alpmdb::PlanOp, const QStringList& targets, const QString&, const QStringList& opts) {
            return alpmdb::PlanResult{
                .items          = {{.name = targets.value(0), .version = u"1.0-1"_s, .requested = true, .removing = false, .conflict = false}},
                .conflicts      = {},
                .replaced       = {},
                .addedOptionals = opts,
                .downloadSize   = 100,
                .error          = {},
            };
        });

        tx.prepareInstall({u"slow-pkg"_s});
        QVERIFY(firstStarted.tryAcquire(1, 5000));
        QCOMPARE(tx.state(), Transaction::Planning);

        tx.cancel();
        QCOMPARE(tx.state(), Transaction::Idle);

        tx.prepareInstall({u"fast-pkg"_s});
        releaseFirst.release();

        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        QCOMPARE(tx.title(), u"Install fast-pkg"_s);
        QCOMPARE(tx.optionalCount(), 1);
        QCOMPARE(tx.optionals()->data(tx.optionals()->index(0, 0), OptionalModel::NameRole).toString(), u"fast-opt"_s);
        tx.cancel();
    }

    void installConflictRecoveryPreservesSelectedOptionals() {
        touch(m_conflictFlag);

        int planCalls = 0;
        Transaction tx;
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) {
            return QList<alpmdb::OptionalCandidate>{
                {.name = u"my-addon"_s, .description = u"Addon"_s, .companion = true},
            };
        });
        tx.setPlanner([&](alpmdb::PlanOp, const QStringList&, const QString&, const QStringList& opts) {
            ++planCalls;
            if (planCalls == 1) {
                return alpmdb::PlanResult{
                    .items          = {{.name = u"app"_s, .version = u"1.0-1"_s, .requested = true, .removing = false, .conflict = false}},
                    .conflicts      = {},
                    .replaced       = {},
                    .addedOptionals = opts,
                    .downloadSize   = 1024,
                    .error          = {},
                };
            }
            return alpmdb::PlanResult{
                .items = {
                    {.name = u"jack2"_s, .version = u"1.9.22-1"_s, .requested = true, .removing = true, .conflict = true},
                    {.name = u"app"_s, .version = u"1.0-1"_s, .requested = true, .removing = false, .conflict = false},
                },
                .conflicts      = {{.incoming = u"pipewire-jack"_s, .removing = u"jack2"_s, .removingVersion = u"1.9.22-1"_s, .dropIn = true}},
                .replaced       = {},
                .addedOptionals = opts,
                .downloadSize   = 2048,
                .error          = {},
            };
        });

        tx.prepareInstall({u"app"_s}, {u"my-addon"_s});
        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        QCOMPARE(tx.selectedOptionalCount(), 1);

        QSignalSpy doneSpy(&tx, &Transaction::finished);
        tx.confirm();

        QTRY_VERIFY(planCalls == 2 && tx.state() == Transaction::Confirm);
        QCOMPARE(tx.selectedOptionalCount(), 1);
        QCOMPARE(tx.confirmLabel(), u"Replace and install"_s);

        tx.confirm();
        QVERIFY(doneSpy.wait(5000));
        QCOMPARE(tx.success(), true);
        QCOMPARE(readText(m_log).trimmed(),
            u"install app --asdeps my-addon\ninstall --replace app --asdeps my-addon"_s);
        tx.dismiss();
    }

    void midRunConflictRecoveryOnUpgradeAndRetryNonConflictFailure() {
        touch(m_conflictFlag);

        QMutex mu;
        QList<alpmdb::PlanOp> seenOps;
        QStringList seenDbs;

        Transaction tx;
        tx.setPlanner([&](alpmdb::PlanOp op, const QStringList&, const QString& db, const QStringList&) {
            int callNum = 0;
            {
                QMutexLocker lock(&mu);
                seenOps.push_back(op);
                seenDbs.push_back(db);
                callNum = static_cast<int>(seenOps.size());
            }
            if (callNum == 1) {
                return alpmdb::PlanResult{
                    .items          = {{.name = u"foo"_s, .version = u"1.0 -> 1.1"_s, .requested = false, .removing = false, .conflict = false}},
                    .conflicts      = {},
                    .replaced       = {},
                    .addedOptionals = {},
                    .downloadSize   = 1024,
                    .error          = {},
                };
            }
            return alpmdb::PlanResult{
                .items = {
                    {.name = u"jack2"_s, .version = u"1.9.22-1"_s, .requested = true, .removing = true, .conflict = true},
                    {.name = u"pipewire-jack"_s, .version = u"1:1.2.7-1"_s, .requested = true, .removing = false, .conflict = false},
                },
                .conflicts      = {{.incoming = u"pipewire-jack"_s, .removing = u"jack2"_s, .removingVersion = u"1.9.22-1"_s, .dropIn = true}},
                .replaced       = {},
                .addedOptionals = {},
                .downloadSize   = 2048,
                .error          = {},
            };
        });

        tx.prepare(Transaction::Upgrade, {}, u"/tmp/cached-sync"_s);
        QTRY_COMPARE(tx.state(), Transaction::Confirm);

        QSignalSpy doneSpy(&tx, &Transaction::finished);
        tx.confirm();

        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        {
            QMutexLocker lock(&mu);
            QCOMPARE(seenOps, (QList<alpmdb::PlanOp>{alpmdb::PlanOp::Upgrade, alpmdb::PlanOp::Upgrade}));
            QCOMPARE(seenDbs, (QStringList{u"/tmp/cached-sync"_s, QString()}));
        }
        QCOMPARE(doneSpy.count(), 0);
        QVERIFY(tx.hasConflicts());
        QCOMPARE(tx.confirmLabel(), u"Replace and update"_s);

        // M3: Make the second run fail for a non-conflict reason (mirror 404). It must NOT
        // blame the failure on the first run's conflict lines still present in m_log.
        touch(m_failFlag);
        tx.confirm();
        QVERIFY(doneSpy.wait(5000));
        QCOMPARE(tx.state(), Transaction::Finished);
        QCOMPARE(tx.success(), false);
        QCOMPARE(tx.failureReason(), QString());
        QCOMPARE(readText(m_log).trimmed(), u"upgrade\nupgrade --replace"_s);
        tx.dismiss();
    }

    void upgradeNeverApprovesUnseenConflictFromStaleCache() {
        touch(m_conflictFlag);

        int calls = 0;
        Transaction tx;
        tx.setPlanner([&](alpmdb::PlanOp, const QStringList&, const QString&, const QStringList&) {
            ++calls;
            if (calls == 1) {
                // Cached checkupdates DB only knew about conflict A (jack2).
                return alpmdb::PlanResult{
                    .items = {
                        {.name = u"jack2"_s, .version = u"1.9.22-1"_s, .requested = true, .removing = true, .conflict = true},
                        {.name = u"pipewire-jack"_s, .version = u"1:1.2.7-1"_s, .requested = true, .removing = false, .conflict = false},
                    },
                    .conflicts      = {{.incoming = u"pipewire-jack"_s, .removing = u"jack2"_s, .removingVersion = u"1.9.22-1"_s, .dropIn = true}},
                    .replaced       = {},
                    .addedOptionals = {},
                    .downloadSize   = 1024,
                    .error          = {},
                };
            }
            // Refreshed /var/lib/pacman/sync ALSO has an unseen conflict B (extra-old).
            return alpmdb::PlanResult{
                .items = {
                    {.name = u"jack2"_s, .version = u"1.9.22-1"_s, .requested = true, .removing = true, .conflict = true},
                    {.name = u"extra-old"_s, .version = u"1.0-1"_s, .requested = true, .removing = true, .conflict = true},
                    {.name = u"pipewire-jack"_s, .version = u"1:1.2.7-1"_s, .requested = true, .removing = false, .conflict = false},
                    {.name = u"extra-new"_s, .version = u"2.0-1"_s, .requested = true, .removing = false, .conflict = false},
                },
                .conflicts = {
                    {.incoming = u"pipewire-jack"_s, .removing = u"jack2"_s, .removingVersion = u"1.9.22-1"_s, .dropIn = true},
                    {.incoming = u"extra-new"_s, .removing = u"extra-old"_s, .removingVersion = u"1.0-1"_s, .dropIn = false},
                },
                .replaced       = {},
                .addedOptionals = {},
                .downloadSize   = 2048,
                .error          = {},
            };
        });

        tx.prepare(Transaction::Upgrade, {}, u"/tmp/cached-sync"_s);
        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        QCOMPARE(tx.confirmLabel(), u"Replace and update"_s);

        QSignalSpy doneSpy(&tx, &Transaction::finished);
        tx.confirm();

        // First attempt ran without --replace, caught the conflict, saw 'extra-old' was NOT approved,
        // and stopped back in Confirm so the user sees both conflicts before --replace is used.
        QTRY_VERIFY(calls == 2 && tx.state() == Transaction::Confirm);
        QCOMPARE(doneSpy.count(), 0);
        QVERIFY(tx.destructiveConflict());
        QCOMPARE(tx.confirmLabel(), u"Remove and update"_s);
        QVERIFY(tx.conflictNotice().contains(u"extra-old"_s));

        tx.confirm();
        QVERIFY(doneSpy.wait(5000));
        QCOMPARE(tx.success(), true);
        QCOMPARE(readText(m_log).trimmed(), u"upgrade\nupgrade --replace"_s);
        tx.dismiss();
    }

 private:
    QTemporaryDir m_dir;
    QString m_pkexec;
    QString m_helper;
    QString m_log;
    QString m_conflictFlag;
    QString m_failFlag;
};

QTEST_MAIN(TestTransaction)
#include "test_transaction.moc"

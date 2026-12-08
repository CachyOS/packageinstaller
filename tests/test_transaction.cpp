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
    return file.open(QIODevice::WriteOnly) && file.write(content) >= 0
        && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QString readText(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void touch(const QString& path) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
}

PlanEntry addEntry(const QString& name, const QString& ver = u"1.0-1"_s, bool requested = true) {
    return {.name = name, .version = ver, .requested = requested};
}

PlanEntry conflictEntry(const QString& name, const QString& ver = u"1.0-1"_s) {
    return {.name = name, .version = ver, .requested = true, .removing = true, .conflict = true};
}

alpmdb::PlanResult makePlan(QList<PlanEntry> items, std::vector<alpmdb::ConflictPair> conflicts = {},
    QStringList addedOptionals = {}, qint64 downloadSize = 1024) {
    return {
        .items          = std::move(items),
        .conflicts      = std::move(conflicts),
        .addedOptionals = std::move(addedOptionals),
        .downloadSize   = downloadSize,
    };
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
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) { return QList<OptionalCandidate>{}; });
        tx.setPlanner([&](alpmdb::PlanOp op, const QStringList& targets, const QString&, const QStringList&) {
            {
                QMutexLocker lock(&mu);
                seenOp      = op;
                seenTargets = targets;
            }
            return makePlan(
                {conflictEntry(u"wine"_s, u"11.22-1"_s), addEntry(u"wine-staging"_s, u"11.22-1"_s)},
                {{.incoming = "wine-staging", .removing = "wine", .removing_version = "11.22-1", .drop_in = true}},
                {}, 4096);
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
            return QList<OptionalCandidate>{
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
                return makePlan(
                    {conflictEntry(u"legacy-addon"_s), addEntry(u"vivaldi"_s, u"7.0-1"_s),
                        addEntry(u"conflict-addon"_s, u"2.0-1"_s), addEntry(u"vivaldi-ffmpeg-codecs"_s, u"130-1"_s)},
                    {{.incoming = "conflict-addon", .removing = "legacy-addon", .removing_version = "1.0-1", .drop_in = true}},
                    optionals, 6144);
            }
            return makePlan(
                {addEntry(u"vivaldi"_s, u"7.0-1"_s), addEntry(u"vivaldi-ffmpeg-codecs"_s, u"130-1"_s)},
                {}, optionals, 2048);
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

        // Toggling updates selectedOptionals without changing optionals (keeps ListView scroll/focus).
        QSignalSpy optionalsSpy(&tx, &Transaction::optionalsChanged);
        QSignalSpy selectedSpy(&tx, &Transaction::selectedOptionalsChanged);

        tx.toggleOptional(u"conflict-addon"_s);
        QCOMPARE(optionalsSpy.count(), 0);
        QCOMPARE(selectedSpy.count(), 1);
        QCOMPARE(tx.state(), Transaction::Confirm);
        QTRY_VERIFY(!tx.replanning() && tx.hasConflicts());
        QCOMPARE(tx.selectedOptionalCount(), 2);
        QCOMPARE(tx.confirmLabel(), u"Replace and install"_s);
        QVERIFY(tx.conflictNotice().contains(u"conflict-addon"_s));
        QVERIFY(tx.conflictNotice().contains(u"legacy-addon"_s));
        QCOMPARE(tx.planCount(), 4);

        tx.toggleOptional(u"conflict-addon"_s);
        QCOMPARE(optionalsSpy.count(), 0);
        QCOMPARE(selectedSpy.count(), 2);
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
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) { return QList<OptionalCandidate>{}; });
        tx.setPlanner([](alpmdb::PlanOp, const QStringList& targets, const QString&, const QStringList&) {
            return makePlan({addEntry(targets.value(0))}, {}, {}, 512);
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
            return QList<OptionalCandidate>{{.name = u"addon-a"_s, .description = u"Desc"_s}};
        });
        tx.setPlanner([&](alpmdb::PlanOp, const QStringList&, const QString&, const QStringList& opts) {
            if (gateNextPlan) {
                enteredReplan.release();
                releaseReplan.acquire();
            }
            return makePlan({addEntry(u"app"_s)}, {}, opts);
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
                return QList<OptionalCandidate>{{.name = u"slow-opt"_s, .description = u"Stale"_s, .companion = true}};
            }
            return QList<OptionalCandidate>{{.name = u"fast-opt"_s, .description = u"Fresh"_s}};
        });
        tx.setPlanner([](alpmdb::PlanOp, const QStringList& targets, const QString&, const QStringList& opts) {
            return makePlan({addEntry(targets.value(0))}, {}, opts, 100);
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
        QCOMPARE(tx.optionals().at(0).name, u"fast-opt"_s);
        tx.cancel();
    }

    void installConflictRecoveryPreservesSelectedOptionals() {
        touch(m_conflictFlag);

        int planCalls = 0;
        Transaction tx;
        tx.setOptionalDiscoverer([](const QStringList&, const QStringList&, const QString&) {
            return QList<OptionalCandidate>{{.name = u"my-addon"_s, .description = u"Addon"_s, .companion = true}};
        });
        tx.setPlanner([&](alpmdb::PlanOp, const QStringList&, const QString&, const QStringList& opts) {
            if (++planCalls == 1) {
                return makePlan({addEntry(u"app"_s)}, {}, opts);
            }
            return makePlan(
                {conflictEntry(u"jack2"_s, u"1.9.22-1"_s), addEntry(u"app"_s)},
                {{.incoming = "pipewire-jack", .removing = "jack2", .removing_version = "1.9.22-1", .drop_in = true}},
                opts, 2048);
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
                return makePlan({addEntry(u"foo"_s, u"1.0 -> 1.1"_s, false)});
            }
            return makePlan(
                {conflictEntry(u"jack2"_s, u"1.9.22-1"_s), addEntry(u"pipewire-jack"_s, u"1:1.2.7-1"_s)},
                {{.incoming = "pipewire-jack", .removing = "jack2", .removing_version = "1.9.22-1", .drop_in = true}},
                {}, 2048);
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

        // Retry fails for a non-conflict reason (mirror 404); must NOT blame earlier conflict lines in m_log.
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
            if (++calls == 1) {
                return makePlan(
                    {conflictEntry(u"jack2"_s, u"1.9.22-1"_s), addEntry(u"pipewire-jack"_s, u"1:1.2.7-1"_s)},
                    {{.incoming = "pipewire-jack", .removing = "jack2", .removing_version = "1.9.22-1", .drop_in = true}});
            }
            return makePlan(
                {conflictEntry(u"jack2"_s, u"1.9.22-1"_s), conflictEntry(u"extra-old"_s),
                    addEntry(u"pipewire-jack"_s, u"1:1.2.7-1"_s), addEntry(u"extra-new"_s, u"2.0-1"_s)},
                {
                    {.incoming = "pipewire-jack", .removing = "jack2", .removing_version = "1.9.22-1", .drop_in = true},
                    {.incoming = "extra-new", .removing = "extra-old", .removing_version = "1.0-1", .drop_in = false},
                },
                {}, 2048);
        });

        tx.prepare(Transaction::Upgrade, {}, u"/tmp/cached-sync"_s);
        QTRY_COMPARE(tx.state(), Transaction::Confirm);
        QCOMPARE(tx.confirmLabel(), u"Replace and update"_s);

        QSignalSpy doneSpy(&tx, &Transaction::finished);
        tx.confirm();

        // First attempt ran without --replace, caught unseen 'extra-old', and stopped back in Confirm.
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

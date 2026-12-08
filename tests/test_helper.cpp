// SPDX-License-Identifier: GPL-3.0-or-later
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

class TestHelper : public QObject {
    Q_OBJECT

 private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(QFile::copy(u"" TEST_DATA_DIR "/fake-pacman.sh"_s, m_dir.filePath(u"pacman"_s)));
        QFile package(m_dir.filePath(u"foo-1-1-x86_64.pkg.tar.zst"_s));
        QVERIFY(package.open(QIODevice::WriteOnly));
        m_package = QFileInfo(package).canonicalFilePath();
        // the script names itself, so it stands in for both programs
        QVERIFY(QFile::copy(u"" TEST_DATA_DIR "/fake-pacman.sh"_s, m_dir.filePath(u"cachyos-rate-mirrors"_s)));
    }

    void runsPacman_data() {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("pacman");
        QTest::newRow("install") << QStringList{u"install"_s, u"foo"_s, u"bar"_s} << u"-S --noconfirm --needed -- foo bar"_s;
        QTest::newRow("install replace") << QStringList{u"install"_s, u"--replace"_s, u"foo"_s, u"bar"_s}
                                         << u"-S --noconfirm --needed --ask=4 -- foo bar"_s;
        QTest::newRow("remove") << QStringList{u"remove"_s, u"foo"_s} << u"-Rs --noconfirm -- foo"_s;
        QTest::newRow("remove many") << QStringList{u"remove"_s, u"foo"_s, u"bar"_s} << u"-Rs --noconfirm -- foo bar"_s;
        QTest::newRow("upgrade") << QStringList{u"upgrade"_s} << u"-Syu --noconfirm"_s;
        QTest::newRow("upgrade replace") << QStringList{u"upgrade"_s, u"--replace"_s} << u"-Su --noconfirm --ask=4"_s;
        QTest::newRow("paru sync") << QStringList{u"pacman"_s, u"--sync"_s, u"--needed"_s, u"--"_s, u"core/foo"_s}
                                   << u"--sync --needed -- core/foo"_s;
        QTest::newRow("paru upgrade") << QStringList{u"pacman"_s, u"--upgrade"_s, u"--noconfirm"_s, u"--"_s, m_package}
                                      << u"--upgrade --noconfirm -- "_s + m_package;
        QTest::newRow("paru database") << QStringList{u"pacman"_s, u"--database"_s, u"--asdeps"_s, u"--"_s, u"foo"_s}
                                       << u"--database --asdeps -- foo"_s;
    }

    void runsPacman() {
        QFETCH(QStringList, args);
        QFETCH(QString, pacman);
        const auto [exitCode, output] = run(args);
        QCOMPARE(exitCode, 0);
        QCOMPARE(output, u"fake pacman %1 sigpipe=ignored setsid=yes\n"_s.arg(pacman));
    }

    void installAsdeps() {
        {
            const auto [exitCode, output] = run({u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s, u"baz"_s});
            QCOMPARE(exitCode, 0);
            QCOMPARE(output,
                u"fake pacman -S --noconfirm --needed -- foo bar baz sigpipe=ignored setsid=yes\n"
                "fake pacman -D --noconfirm --asdeps -- bar baz sigpipe=ignored setsid=yes\n"_s);
        }
        {
            const auto [exitCode, output] = run({u"install"_s, u"--replace"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s});
            QCOMPARE(exitCode, 0);
            QCOMPARE(output,
                u"fake pacman -S --noconfirm --needed --ask=4 -- foo bar sigpipe=ignored setsid=yes\n"
                "fake pacman -D --noconfirm --asdeps -- bar sigpipe=ignored setsid=yes\n"_s);
        }
        {
            const auto [exitCode, output] = run({u"install"_s, u"--asdeps"_s, u"bar"_s});
            QCOMPARE(exitCode, 0);
            QCOMPARE(output,
                u"fake pacman -S --noconfirm --needed -- bar sigpipe=ignored setsid=yes\n"
                "fake pacman -D --noconfirm --asdeps -- bar sigpipe=ignored setsid=yes\n"_s);
        }
        {
            const auto [exitCode, output] = run({u"install"_s, u"--replace"_s, u"--asdeps"_s, u"bar"_s});
            QCOMPARE(exitCode, 0);
            QCOMPARE(output,
                u"fake pacman -S --noconfirm --needed --ask=4 -- bar sigpipe=ignored setsid=yes\n"
                "fake pacman -D --noconfirm --asdeps -- bar sigpipe=ignored setsid=yes\n"_s);
        }
    }

    void skipsAsdepsForAlreadyInstalled() {
        QTemporaryDir localDir;
        QVERIFY(localDir.isValid());
        QVERIFY(QDir().mkpath(localDir.filePath(u"bar-1.0-1"_s)));
        QFile desc(localDir.filePath(u"bar-1.0-1/desc"_s));
        QVERIFY(desc.open(QIODevice::WriteOnly));
        desc.write("%NAME%\nbar\n");
        desc.close();
        // A different package with a similar suffix must not mask 'baz'.
        QVERIFY(QDir().mkpath(localDir.filePath(u"other-baz-2.0-1"_s)));
        QFile otherDesc(localDir.filePath(u"other-baz-2.0-1/desc"_s));
        QVERIFY(otherDesc.open(QIODevice::WriteOnly));
        otherDesc.write("%NAME%\nother-baz\n");
        otherDesc.close();
        // Long package directory name (past std::string SSO) to catch lifetime bugs under ASan.
        QVERIFY(QDir().mkpath(localDir.filePath(u"long-installed-package-name-1.0.0-1"_s)));
        QFile longDesc(localDir.filePath(u"long-installed-package-name-1.0.0-1/desc"_s));
        QVERIFY(longDesc.open(QIODevice::WriteOnly));
        longDesc.write("%NAME%\nlong-installed-package-name\n");
        longDesc.close();

        {
            const auto [exitCode, output] = run(
                {u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s, u"long-installed-package-name"_s, u"baz"_s},
                {}, localDir.path());
            QCOMPARE(exitCode, 0);
            QCOMPARE(output,
                u"fake pacman -S --noconfirm --needed -- foo bar long-installed-package-name baz sigpipe=ignored setsid=yes\n"
                "fake pacman -D --noconfirm --asdeps -- baz sigpipe=ignored setsid=yes\n"_s);
        }
        {
            const auto [exitCode, output] = run({u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s}, {}, localDir.path());
            QCOMPARE(exitCode, 0);
            QCOMPARE(output, u"fake pacman -S --noconfirm --needed -- foo bar sigpipe=ignored setsid=yes\n"_s);
        }
    }

    void succeedsWhenAsdepsStepFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto logPath = dir.filePath(u"calls.log"_s);
        QFile fakePacman(dir.filePath(u"pacman"_s));
        QVERIFY(fakePacman.open(QIODevice::WriteOnly));
        const auto script = u"#!/bin/sh\nprintf '%s\\n' \"$*\" >> '%1'\nif [ \"$1\" = \"-D\" ]; then exit 1; fi\nexit 0\n"_s.arg(logPath);
        QVERIFY(fakePacman.write(script.toUtf8()) >= 0);
        QVERIFY(fakePacman.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        fakePacman.close();

        const auto [exitCode, output] = run({u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s}, dir.path());
        QCOMPARE(exitCode, 0);
        QVERIFY(m_errors.contains(u"warning:"_s));

        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(log.readAll()),
            u"-S --noconfirm --needed -- foo bar\n-D --noconfirm --asdeps -- bar\n"_s);
    }

    void stopsBeforeAsdepsOnFailure() {
        QTemporaryDir failDir;
        QVERIFY(failDir.isValid());
        const auto logPath = failDir.filePath(u"calls.log"_s);
        QFile fakePacman(failDir.filePath(u"pacman"_s));
        QVERIFY(fakePacman.open(QIODevice::WriteOnly));
        const auto script = u"#!/bin/sh\nprintf '%s\\n' \"$*\" >> '%1'\nexit 1\n"_s.arg(logPath);
        QVERIFY(fakePacman.write(script.toUtf8()) >= 0);
        QVERIFY(fakePacman.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        fakePacman.close();

        const auto [exitCode, output] = run({u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s}, failDir.path());
        QCOMPARE(exitCode, 1);

        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(log.readAll()), u"-S --noconfirm --needed -- foo bar\n"_s);
    }

    void ranksMirrors() {
        const auto [exitCode, output] = run({u"rate-mirrors"_s});
        QCOMPARE(exitCode, 0);
        QCOMPARE(output, u"fake cachyos-rate-mirrors  sigpipe=ignored setsid=yes\n"_s);
        // the helper says what it starts; the GUI tells a refused authentication by its absence
        QCOMPARE(m_errors, u"cachyos-pi-helper: running cachyos-rate-mirrors\n"_s);
    }

    void rejectsBadInput() {
        for (const auto& args : {QStringList{}, QStringList{u"unlock"_s}, QStringList{u"install"_s}, QStringList{u"install"_s, u"-x"_s},
                 QStringList{u"install"_s, u"--replace"_s}, QStringList{u"install"_s, u"foo"_s, u"--replace"_s},
                 QStringList{u"install"_s, u"--asdeps"_s}, QStringList{u"install"_s, u"--replace"_s, u"--asdeps"_s},
                 QStringList{u"install"_s, u"foo"_s, u"--asdeps"_s},
                 QStringList{u"install"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s, u"--asdeps"_s, u"baz"_s},
                 QStringList{u"install"_s, u"foo"_s, u"--asdeps"_s, u"foo"_s},
                 QStringList{u"install"_s, u"foo"_s, u"--asdeps"_s, u"-x"_s},
                 QStringList{u"upgrade"_s, u"foo"_s}, QStringList{u"upgrade"_s, u"--replace"_s, u"foo"_s},
                 QStringList{u"upgrade"_s, u"--asdeps"_s, u"foo"_s},
                 QStringList{u"remove"_s}, QStringList{u"remove"_s, u"--replace"_s, u"foo"_s},
                 QStringList{u"remove"_s, u"foo"_s, u"--asdeps"_s, u"bar"_s},
                 QStringList{u"rate-mirrors"_s, u"--help"_s}, QStringList{u"rate-mirrors"_s, QString()},
                 QStringList{u"pacman"_s, u"--remove"_s, u"--"_s, u"foo"_s},
                 QStringList{u"pacman"_s, u"--sync"_s, u"--overwrite"_s, u"--"_s, u"foo"_s},
                 QStringList{u"pacman"_s, u"--upgrade"_s, u"--"_s, u"/etc/passwd"_s}}) {
            const auto [exitCode, output] = run(args);
            QCOMPARE(exitCode, 2);
            QVERIFY(output.isEmpty());
        }
    }

 private:
    std::pair<int, QString> run(const QStringList& args, const QString& bindir = {}, const QString& localdb = {}) const {
        QProcess process;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(u"CACHYOS_PI_HELPER_BINDIR"_s, bindir.isEmpty() ? m_dir.path() : bindir);
        if (!localdb.isEmpty()) {
            env.insert(u"CACHYOS_PI_HELPER_LOCALDB"_s, localdb);
        } else {
            env.remove(u"CACHYOS_PI_HELPER_LOCALDB"_s);
        }
        process.setProcessEnvironment(env);
        process.start(u"" HELPER ""_s, args);
        if (!process.waitForFinished() || process.exitStatus() != QProcess::NormalExit) {
            return {-1, {}};
        }
        m_errors = QString::fromUtf8(process.readAllStandardError());
        return {process.exitCode(), QString::fromUtf8(process.readAllStandardOutput())};
    }

    QTemporaryDir m_dir;
    QString m_package;
    mutable QString m_errors;  ///< what the last run wrote to stderr
};

QTEST_GUILESS_MAIN(TestHelper)
#include "test_helper.moc"

// SPDX-License-Identifier: GPL-3.0-or-later
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <unistd.h>

using namespace Qt::StringLiterals;

class TestHelper : public QObject {
    Q_OBJECT

 private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QVERIFY(QFile::copy(u"" TEST_DATA_DIR "/fake-pacman.sh"_s, m_dir.filePath(u"pacman"_s)));
        QVERIFY(QFile::copy(u"" TEST_DATA_DIR "/fake-pacman.sh"_s, m_dir.filePath(u"pacman-conf"_s)));
        QVERIFY(QDir(m_dir.path()).mkdir(u"my hooks"_s));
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
        QTest::newRow("install from a repository")
            << QStringList{u"install"_s, u"chaotic-aur/foo"_s, u"bar"_s} << u"-S --noconfirm --needed -- chaotic-aur/foo bar"_s;
        QTest::newRow("remove") << QStringList{u"remove"_s, u"foo"_s} << u"-Rs --noconfirm -- foo"_s;
        QTest::newRow("remove many") << QStringList{u"remove"_s, u"foo"_s, u"bar"_s} << u"-Rs --noconfirm -- foo bar"_s;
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

    void markDependencies() {
        for (bool leader : {false, true}) {
            const auto [code, output] = run({u"mark-dependencies"_s, u"foo"_s, u"bar"_s}, leader);
            QCOMPARE(code, 0);
            QCOMPARE(output, u"fake pacman -D --asdeps -- foo bar sigpipe=ignored setsid=yes\n"_s);
            for (const auto& args : {QStringList{u"mark-dependencies"_s}, QStringList{u"mark-dependencies"_s, u"--asexplicit"_s},
                     QStringList{u"mark-dependencies"_s, u"foo"_s, u"/tmp/bar"_s}}) {
                const auto [status, out] = run(args, leader);
                QCOMPARE(status, 2);
                QVERIFY(out.isEmpty());
            }
        }
    }

    void ranksMirrors() {
        const auto [exitCode, output] = run({u"rate-mirrors"_s});
        QCOMPARE(exitCode, 0);
        QCOMPARE(output, u"fake cachyos-rate-mirrors  sigpipe=ignored setsid=yes\n"_s);
        // the helper says what it starts; the GUI tells a refused authentication by its absence
        QCOMPARE(m_errors, u"cachyos-pi-helper: running cachyos-rate-mirrors\n"_s);
    }

    void replacements() {
        for (bool leader : {false, true}) {
            const auto [plain, normal] = run({u"upgrade"_s}, leader);
            QCOMPARE(plain, 0);
            QVERIFY(normal.startsWith(u"fake pacman -Syu --noconfirm "_s));
            QVERIFY(normal.contains(u"--hookdir "_s + m_dir.filePath(u"my hooks"_s)));
            QVERIFY(!normal.contains(u"missing"_s));
            QVERIFY(!normal.contains(u"/etc/pacman.d/hooks"_s));
            QVERIFY(!normal.contains(u"--ask"_s));
            QVERIFY(normal.contains(u"Operation = Remove"_s));
            QVERIFY(!normal.contains(u"Operation = Install"_s));
            for (bool upgrade : {false, true}) {
                QStringList args{u"replace"_s, upgrade ? u"upgrade"_s : u"install"_s, u"old"_s, u"legacy"_s, u"--"_s, u"app"_s, u"addon"_s, u"--"_s};
                if (!upgrade) {
                    args << u"app"_s << u"addon"_s;
                }
                const auto [code, output] = run(args, leader);
                QCOMPARE(code, 0);
                QVERIFY(output.startsWith(upgrade ? u"fake pacman -Syu --noconfirm --ask=4 "_s : u"fake pacman -S --noconfirm --needed --ask=4 "_s));
                QVERIFY(output.contains(upgrade ? u" sigpipe=ignored setsid=yes"_s : u" -- app addon sigpipe=ignored setsid=yes"_s));
                QVERIFY(output.contains(u"Operation = Remove\nType = Package\nTarget = *\nTarget = !old\nTarget = !legacy"_s));
                QVERIFY(output.contains(u"Operation = Install\nOperation = Upgrade\nType = Package\nTarget = *\nTarget = !app\nTarget = !addon"_s));
                QVERIFY(output.endsWith(u"Exec = /usr/bin/false\nAbortOnFail\n"_s));
                const auto dir = output.section(u"--hookdir "_s, -1).section(u' ', 0, 0);
                QVERIFY(!QFileInfo::exists(dir));
            }
        }
    }

    void rejectsBadInput() {
        for (const auto& args : {QStringList{}, QStringList{u"unlock"_s}, QStringList{u"install"_s, u"-x"_s},
                 QStringList{u"install"_s, u"core/-x"_s}, QStringList{u"install"_s, u"aurweb/foo"_s},
                 QStringList{u"install"_s, u"core/"_s}, QStringList{u"install"_s, u"/foo"_s},
                 QStringList{u"install"_s, u"core/foo/bar"_s}, QStringList{u"install"_s, u"core/foo bar"_s},
                 QStringList{u"replace"_s, u"install"_s, u"--"_s, u"foo"_s},
                 QStringList{u"replace"_s, u"install"_s, u"old"_s, u"--"_s},
                 QStringList{u"replace"_s, u"install"_s, u"old"_s, u"--"_s, u"--ask=4"_s},
                 QStringList{u"replace"_s, u"install"_s, u"/bad"_s, u"--"_s, u"foo"_s},
                 QStringList{u"replace"_s, u"upgrade"_s, u"old"_s, u"--"_s, u"foo"_s},
                 QStringList{u"replace"_s, u"remove"_s, u"old"_s, u"--"_s, u"foo"_s},
                 QStringList{u"replace"_s, u"install"_s, u"old"_s, u"--"_s, u"app"_s, u"--"_s, u"--overwrite"_s},
                 QStringList{u"replace"_s, u"upgrade"_s, u"*"_s, u"--"_s, u"new"_s, u"--"_s},
                 QStringList{u"replace"_s, u"upgrade"_s, u"old"_s, u"--"_s, u"new\n[Action]"_s, u"--"_s},
                 QStringList{u"replace"_s, u"upgrade"_s, u"old"_s, u"--"_s, u"new"_s, u"--"_s, u"foo"_s},
                 QStringList{u"replace"_s, u"remove"_s, u"old"_s, u"--"_s, u"new"_s, u"--"_s, u"foo"_s},
                 QStringList{u"upgrade"_s, u"foo"_s}, QStringList{u"remove"_s},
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
    std::pair<int, QString> run(const QStringList& args, bool leader = false) const {
        QProcess process;
        auto env = QProcessEnvironment::systemEnvironment();
        if (leader) {
            process.setChildProcessModifier([] { ::setpgid(0, 0); });
        }
        env.insert(u"CACHYOS_PI_HELPER_BINDIR"_s, m_dir.path());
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

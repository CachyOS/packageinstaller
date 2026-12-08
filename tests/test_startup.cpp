// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup.hpp"

#include <QTemporaryFile>
#include <QTest>

using namespace Qt::StringLiterals;

class TestStartup : public QObject {
    Q_OBJECT

 private slots:
    void nothingAsked() {
        const auto request = read({u"cachyos-pi"_s});
        QVERIFY(request.file.isEmpty());
        QVERIFY(request.section.isEmpty());
    }

    void updatesPage() {
        const auto request = read({u"cachyos-pi"_s, u"--updates"_s});
        QCOMPARE(request.section, u"updates"_s);
        QVERIFY(request.file.isEmpty());
    }

    void fileToAdd() {
        QTemporaryFile file;
        QVERIFY(file.open());
        const auto request = read({u"cachyos-pi"_s, file.fileName()});
        QCOMPARE(request.file, QUrl::fromLocalFile(QFileInfo(file.fileName()).absoluteFilePath()));
        QVERIFY(request.section.isEmpty());
    }

    void notAFile() {
        const auto request = read({u"cachyos-pi"_s, u"/nonexistent/some.AppImage"_s});
        QVERIFY(request.file.isEmpty());
    }

    void unknownOption() {
        QCommandLineParser parser;
        startup::declare(parser);
        QVERIFY(!parser.parse({u"cachyos-pi"_s, u"--no-such-option"_s}));
    }

 private:
    static startup::Request read(const QStringList& arguments) {
        QCommandLineParser parser;
        startup::declare(parser);
        if (!parser.parse(arguments)) {
            qFatal("%s", qPrintable(parser.errorText()));
        }
        return startup::read(parser);
    }
};

QTEST_APPLESS_MAIN(TestStartup)
#include "test_startup.moc"

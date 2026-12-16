// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/file_utils.hpp"
#include "themecatalog.hpp"

#include <QFile>
#include <QResource>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;

class TestThemeCatalog : public QObject {
    Q_OBJECT

 private slots:
    void bannerUrls() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QDir dir(root.path());
        ThemeCatalog catalog;
        catalog.load(dir, dir);
        QCOMPARE(catalog.find(u"classic"_s).heroImage.scheme(), u"qrc"_s);
        QVERIFY(!catalog.find(u"classic"_s).hasLocalBanner());

        QVERIFY(dir.mkdir(u"mine"_s));
        const auto filename  = u"test #1?%3Fé.png"_s;
        auto classic         = QResource(u":/themes/classic.json"_s).uncompressedData();
        const auto vendor    = QFile::encodeName(dir.filePath(u"classic.json"_s));
        const auto user      = QFile::encodeName(dir.filePath(u"mine/theme.json"_s));
        const auto inherited = R"({"name":"Mine","extends":"classic"})";
        QVERIFY(pi::file_utils::write_file(vendor, classic.replace("builtin:cachyos-pi", filename.toUtf8())));
        QVERIFY(pi::file_utils::write_file(user, inherited));

        catalog.load(dir, dir);
        QVERIFY2(catalog.diagnostics.isEmpty(), qPrintable(catalog.diagnostics));
        const auto mine = catalog.find(u"user/mine"_s);
        QVERIFY(mine.isCustom());
        QVERIFY(mine.hasLocalBanner());
        QCOMPARE(mine.heroImage, catalog.find(u"classic"_s).heroImage);
        QCOMPARE(mine.heroImage, QUrl::fromLocalFile(dir.filePath(filename)));

        QVERIFY(pi::file_utils::write_file(user, "{}"));
        catalog.load(dir, dir, mine.themeId);
        QCOMPARE(catalog.find(mine.themeId).themeId, mine.themeId);
        QCOMPARE(catalog.find(mine.themeId).heroImage, mine.heroImage);
        QVERIFY(pi::file_utils::write_file(user, inherited));
        catalog.load(dir, dir, mine.themeId);
        QCOMPARE(catalog.find(mine.themeId).heroImage, mine.heroImage);

        QVERIFY(pi::file_utils::write_file(user, R"({"name":"Off","extends":"classic","hero":{"image":"none"}})"));
        catalog.load(dir, dir);
        QVERIFY(catalog.find(mine.themeId).heroImage.isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestThemeCatalog)
#include "test_themecatalog.moc"

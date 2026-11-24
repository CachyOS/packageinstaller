// SPDX-License-Identifier: GPL-3.0-or-later
#include "pi/file_utils.hpp"
#include "themecatalog.hpp"

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QResource>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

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

    void transparency() {
        QTemporaryDir config;
        QVERIFY(config.isValid());
        QCoreApplication::setOrganizationName(u"test"_s);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, config.path());
        constexpr auto uri = "CachyOS.PackageInstaller";
        qmlRegisterTypesAndRevisions<ThemeEntry, ThemeCatalog>(uri, 1);

        // A fresh engine reloads the same preferences as the next application start.
        for (const bool restart : {false, true}) {
            QQmlEngine engine;
            QQmlComponent component(&engine);
            component.setData(R"(
                import QtQuick
                import CachyOS.PackageInstaller
                Window {
                    color: Look.windowClear
                    readonly property color cardColor: card.color
                    Card { id: card }
                }
            )",
                {});
            QVERIFY2(component.isReady(), qPrintable(component.errorString()));
            const std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow*>(component.create()));
            QVERIFY(window);
            auto* look = engine.singletonInstance<QObject*>(uri, "Look");
            QVERIFY(look);
            auto* settings = look->property("settings").value<QObject*>();
            QVERIFY(settings);
            const auto cardAlpha = [&] { return window->property("cardColor").value<QColor>().alpha(); };
            QCOMPARE(window->requestedFormat().hasAlpha(), restart);
            QCOMPARE(settings->property("translucent").toBool(), restart);
            if (!restart) {
                QVERIFY(settings->setProperty("translucent", true));
                QVERIFY(settings->setProperty("backgroundOpacity", 0.7));
                QVERIFY(!window->requestedFormat().hasAlpha());
                QCOMPARE(look->property("backgroundOpacity").toReal(), 1.0);
                QCOMPARE(cardAlpha(), 255);
                continue;
            }

            QCOMPARE(look->property("backgroundOpacity").toReal(), 0.7);
            QCOMPARE(cardAlpha(), qRound(255 * 0.85));
            QCOMPARE(look->property("surface").value<QColor>().alpha(), 255);
            QVERIFY(settings->setProperty("theme", u"system"_s));
            QVERIFY(settings->setProperty("backgroundOpacity", 0.1));
            QCOMPARE(look->property("backgroundOpacity").toReal(), 0.3);
            QCOMPARE(cardAlpha(), qRound(255 * 0.65));
            QVERIFY(settings->setProperty("backgroundOpacity", 1.5));
            QCOMPARE(look->property("backgroundOpacity").toReal(), 1.0);
            QVERIFY(settings->setProperty("backgroundOpacity", 0.5));
            QVERIFY(settings->setProperty("translucent", false));
            QCOMPARE(look->property("backgroundOpacity").toReal(), 1.0);
            QCOMPARE(cardAlpha(), 255);
            QVERIFY(settings->setProperty("translucent", true));
            QCOMPARE(look->property("backgroundOpacity").toReal(), 0.5);
        }
    }
};

QTEST_MAIN(TestThemeCatalog)
#include "test_themecatalog.moc"

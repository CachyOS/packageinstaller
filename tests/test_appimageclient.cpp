// SPDX-License-Identifier: GPL-3.0-or-later
#include "appimageclient.hpp"
#include "appimagedesktop.hpp"
#include "appimagesource.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QLocale>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>

using namespace Qt::StringLiterals;

/// Checks of direct downloads against an HTTPS server on this computer. Its link leads to a
/// mirror, the way download.kde.org does it.
class TestAppImageClient : public QObject {
    Q_OBJECT

 private slots:
    void initTestCase() {
        QVERIFY(m_home.isValid());
        qputenv("HOME", m_home.path().toUtf8());
        for (const auto* variable : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"}) {
            qputenv(variable, (m_home.path() + u'/' + QLatin1StringView(variable)).toUtf8());
        }
        QCoreApplication::setOrganizationName(u"test"_s);

        QFile file(QStringLiteral(TEST_DATA_DIR "/localhost.pem"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto pem = file.readAll();
        const QSslCertificate certificate(pem);
        auto trusting = QSslConfiguration::defaultConfiguration();
        trusting.addCaCertificate(certificate);
        QSslConfiguration::setDefaultConfiguration(trusting);

        auto serving = QSslConfiguration::defaultConfiguration();
        serving.setLocalCertificate(certificate);
        serving.setPrivateKey(QSslKey(pem, QSsl::Ec));
        m_server.setSslConfiguration(serving);
        connect(&m_server, &QSslServer::pendingConnectionAvailable, this, &TestAppImageClient::serve);
        QVERIFY(m_server.listen(QHostAddress::LocalHost));

        addApp();
    }

    void mirrorIsNoUpdate() {
        AppImageClient client;
        m_mirror = u"second"_s;
        check(client);
        QCOMPARE(client.error(), QString());
        QCOMPARE(client.apps().size(), 1);
        QCOMPARE(client.apps().first().update, QString());
        QVERIFY(!client.apps().first().checkDownload);
    }

    void updateIsKnownAfterRestart() {
        m_etag     = "\"new\"";
        m_modified = m_modified.addDays(1);
        {
            AppImageClient client;
            check(client);
            QVERIFY(!client.apps().first().update.isEmpty());
        }
        const auto requests = m_requests;
        AppImageClient client;
        client.refresh();
        client.checkUpdates(false);
        QVERIFY(!client.checking());
        QCOMPARE(m_requests, requests);
        QVERIFY(!client.apps().first().update.isEmpty());
        QVERIFY(!client.apps().first().checkDownload);
    }

 private:
    QUrl url(const QString& path) const { return QUrl(u"https://127.0.0.1:%1/%2"_s.arg(m_server.serverPort()).arg(path)); }

    /// An AppImage that was downloaded from the first mirror.
    void addApp() {
        const auto path = m_home.path() + u"/Applications/Editor.AppImage"_s;
        const auto menu = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
        QVERIFY(QDir().mkpath(m_home.path() + u"/Applications"_s) && QDir().mkpath(menu));
        QFile app(path);
        QVERIFY(app.open(QIODevice::WriteOnly));
        QFile entry(menu + u"/editor.desktop"_s);
        QVERIFY(entry.open(QIODevice::WriteOnly));
        entry.write(appimage::integrate(u"[Desktop Entry]\nType=Application\nName=Editor\nExec=editor\n"_s, path, {},
            {.source        = appimage::directSourceValue(url(u"latest"_s)),
                .variant    = {},
                .release    = {},
                .sha256     = QByteArray(32, 's'),
                .validators = appimage::downloadValidators(url(u"first/Editor.AppImage"_s), m_etag, m_modified)})
                .toUtf8());
    }

    static void check(AppImageClient& client) {
        QSignalSpy spy(&client, &AppImageClient::checkingChanged);
        client.checkUpdates();
        QVERIFY(client.checking());
        QTRY_VERIFY(!client.checking());
    }

    void serve() {
        while (auto* socket = m_server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                if (!socket->peek(8192).contains("\r\n\r\n")) {
                    return;
                }
                ++m_requests;
                const auto request = socket->readAll();
                if (request.startsWith("HEAD /latest ")) {
                    socket->write("HTTP/1.1 302 Found\r\nLocation: " + url(m_mirror + u"/Editor.AppImage"_s).toEncoded());
                } else {
                    socket->write("HTTP/1.1 200 OK\r\nETag: " + m_etag + "\r\nLast-Modified: "
                        + QLocale::c().toString(m_modified, u"ddd, dd MMM yyyy hh:mm:ss"_s).toLatin1() + " GMT");
                }
                socket->write("\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
            });
        }
    }

    QTemporaryDir m_home;
    QSslServer m_server;
    QString m_mirror     = u"first"_s;
    QByteArray m_etag    = "\"old\"";
    QDateTime m_modified = QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5), QTimeZone::UTC);
    int m_requests       = 0;
};

QTEST_GUILESS_MAIN(TestAppImageClient)
#include "test_appimageclient.moc"

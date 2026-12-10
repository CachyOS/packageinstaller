// SPDX-License-Identifier: GPL-3.0-or-later
#include "updatenotice.hpp"
#include "qt_utils.hpp"

#include <QFile>
#include <QNetworkReply>

using namespace Qt::StringLiterals;

namespace {

constexpr auto NOTICE_URL = "https://iso-stats.cachyos.org/api/v2/last_update_notice"_L1;

QUrl noticeUrl() {
    // another server can be named for testing
    const auto custom = qEnvironmentVariable("CACHYOS_PI_UPDATE_NOTICE_URL");
    return QUrl(custom.isEmpty() ? QString(NOTICE_URL) : custom);
}

}  // namespace

UpdateNotice::UpdateNotice(QObject* parent) : QObject(parent) {
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(10000);
    // only runs while a request does
    connect(&m_deadline, &QTimer::timeout, this, [this] { m_reply->abort(); });
}

void UpdateNotice::setDatabase(const QString& dbPath, const QStringList& repos) {
    m_dbPath  = dbPath;
    m_applies = pi::update_notice::applies(qt_utils::to_std_strings(repos));
    if (update()) {
        emit changed();
    }
}

void UpdateNotice::check(std::chrono::seconds maxAge) {
    if (!m_applies || m_dbPath.isEmpty() || m_reply != nullptr) {
        return;
    }
    if (m_answered.isValid() && m_answered.durationElapsed() < maxAge) {
        return;
    }
    QNetworkRequest request(noticeUrl());
    request.setHeader(QNetworkRequest::UserAgentHeader, u"cachyos-pi/" PI_VERSION ""_s);
    m_reply = m_network.get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (m_reply->bytesAvailable() > MAX_ANSWER) {
            m_reply->abort();
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, &UpdateNotice::onFinished);
    m_deadline.start();
    emit changed();
}

void UpdateNotice::onFinished() {
    auto* reply = std::exchange(m_reply, nullptr);
    reply->deleteLater();
    m_deadline.stop();
    // "No notice" comes with status 404, which Qt reports as an error of its own. After any
    // other error the answer is not whole or not there, as when the request was aborted.
    const auto error    = reply->error();
    const bool notFound = error == QNetworkReply::ContentNotFoundError;
    auto message = notFound || error == QNetworkReply::NoError ? pi::update_notice::read(notFound, reply->readAll()) : std::nullopt;
    m_failed = !message.has_value();
    if (message) {
        m_message = *std::move(message);
        m_answered.start();
    }
    update();
    emit changed();
}

bool UpdateNotice::update() {
    QByteArray seen;
    // pacman writes the id of the accepted notice here
    if (QFile file(m_dbPath + u"/local/CACHY_UPDATE_NOTICE"_s); !m_dbPath.isEmpty() && file.open(QIODevice::ReadOnly)) {
        seen = file.read(4096);
    }
    const auto text = m_applies && pi::update_notice::pending(m_message, qt_utils::to_std_view(seen)) ? qt_utils::to_qstring(m_message.body) : QString();
    if (text == m_text) {
        return false;
    }
    m_text = text;
    return true;
}

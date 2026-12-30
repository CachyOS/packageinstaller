// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QCommandLineParser>
#include <QFileInfo>
#include <QString>
#include <QUrl>

/// What the command line asks the window to open on.
namespace startup {

struct Request {
    QUrl file;        ///< an AppImage file to offer to add
    QString section;  ///< a section of the main window, or empty for the start page
};

inline void declare(QCommandLineParser& parser) {
    using namespace Qt::StringLiterals;
    parser.addOption({u"updates"_s, u"Open on the updates page."_s});
    parser.addPositionalArgument(u"file"_s, u"An AppImage file to add to the menu."_s, u"[file]"_s);
}

inline auto read(const QCommandLineParser& parser) -> Request {
    using namespace Qt::StringLiterals;
    Request request;
    if (const auto files = parser.positionalArguments(); !files.isEmpty() && QFileInfo(files.first()).isFile()) {
        request.file = QUrl::fromLocalFile(QFileInfo(files.first()).absoluteFilePath());
    }
    if (parser.isSet(u"updates"_s)) {
        request.section = u"updates"_s;
    }
    return request;
}

}  // namespace startup

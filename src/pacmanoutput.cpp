// SPDX-License-Identifier: GPL-3.0-or-later
#include "pacmanoutput.hpp"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

QString PacmanOutput::feed(QStringView text) {
    // pacman ends each bar with CR. An ordinary PTY line ends with CR LF.
    const auto end = std::max(text.lastIndexOf(u'\r'), text.lastIndexOf(u'\n'));
    if (end < 0) {
        m_pending += text;
        return {};
    }
    m_pending += text.first(end);
    m_pending.replace(u'\r', u'\n');

    // Moving between parallel downloads can also start a line without a CR.
    static const QRegularExpression move(uR"(\x1b\[\d*[EF])"_s);
    static const QRegularExpression escape(uR"(\x1b\[[0-9;?]*[ -/]*[@-~])"_s);
    m_pending.replace(move, u"\n"_s).remove(escape);

    QString log;
    for (const auto line : QStringView(m_pending).tokenize(u'\n', Qt::SkipEmptyParts)) {
        parseLine(line, log);
    }
    m_pending.assign(text.sliced(end + 1));
    return log;
}

void PacmanOutput::parseLine(QStringView line, QString& log) {
    // Both the regular and ILoveCandy styles end in a bracketed bar and a percentage.
    static const QRegularExpression bar(uR"( \[[#\- cCo]+\]\s+(\d{1,3})%$)"_s);
    static const QRegularExpression counter(uR"(^\(\s*(\d+)/\s*(\d+)\) (.+)$)"_s);
    const auto match = bar.matchView(line);
    const int value  = match.hasMatch() ? match.capturedView(1).toInt() : -1;
    if (value > 100) {
        return;
    }
    QString detail;
    if (value >= 0) {
        detail = line.first(match.capturedStart()).toString().simplified();
        line   = detail;
    }

    if (line.startsWith(u":: ")) {
        using Heading = std::pair<QStringView, Phase>;
        static constexpr Heading headings[]{
            {u":: Synchronizing package databases...", Refresh},
            {u":: Starting full system upgrade...", Prepare},
            {u":: Retrieving packages...", Download},
            {u":: Running pre-transaction hooks...", PreHooks},
            {u":: Processing package changes...", Install},
            {u":: Running post-transaction hooks...", PostHooks},
        };
        const auto heading = std::ranges::find(headings, line, &Heading::first);
        phase              = heading == std::end(headings) ? Unknown : heading->second;
        percent            = -1;
        m_hasTotal         = false;
    } else if (const auto count = counter.matchView(line); count.hasMatch()) {
        updateStep(count.capturedView(3), count.capturedView(1).toInt(), count.capturedView(2).toInt(), value);
    } else if (value >= 0) {
        // With parallel transfers the byte-weighted Total appears before any file bar.
        // For a single uncached package pacman only draws the file bar.
        const bool total = line.startsWith(u"Total (");
        if (phase != Download || (m_hasTotal && !total)) {
            return;
        }
        m_hasTotal = total;
        percent    = value;
    } else if (phase == Download && line.startsWith(u"checking ")) {
        // NoProgressBar: checks are plain messages, without counters.
        phase   = Unknown;
        percent = -1;
    }
    log += line;
    log += value >= 0 && value < 100 ? u'\r' : u'\n';
}

void PacmanOutput::updateStep(QStringView action, int current, int total, int value) {
    if (total <= 0 || current > total) {
        return;
    }
    if (value < 0) {
        // Only the preceding hooks have finished when pacman announces this one.
        if (current > 0 && (phase == PreHooks || phase == PostHooks)) {
            percent = static_cast<int>(100LL * (current - 1) / total);
        }
        return;
    }
    // Checks already report overall percentages. Package operations restart at zero.
    percent = value;
    if (action == u"checking keys in keyring") {
        phase = Keyring;
    } else if (action == u"checking package integrity") {
        phase = Integrity;
    } else if (action == u"loading package files") {
        phase = Load;
    } else if (action == u"checking for file conflicts") {
        phase = Conflicts;
    } else if (action == u"checking available disk space") {
        phase = Space;
    } else if (current > 0 && (phase == Install || phase == Remove)) {
        phase   = action.startsWith(u"removing ") ? Remove : Install;
        percent = static_cast<int>((100LL * (current - 1) + value) / total);
    } else {
        phase   = Unknown;
        percent = -1;
    }
}

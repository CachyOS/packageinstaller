// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

/// Pacman's C.UTF-8 terminal output during a system upgrade. Only used for display.
class PacmanOutput {
 public:
    enum Phase { Unknown,
        Refresh,
        Prepare,
        Download,
        Keyring,
        Integrity,
        Load,
        Conflicts,
        Space,
        PreHooks,
        Remove,
        Install,
        PostHooks };
    Phase phase = Unknown;
    int percent = -1;  ///< indeterminate until pacman reports a total

    /// Keep terminal redraws out of the log, even when a read splits an escape sequence.
    QString feed(QStringView text);

 private:
    void parseLine(QStringView line, QString& log);
    void updateStep(QStringView action, int current, int total, int value);
    QString m_pending;
    bool m_hasTotal = false;
};

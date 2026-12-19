// SPDX-License-Identifier: GPL-3.0-or-later
#include "transaction.hpp"
#include "helper/shared.hpp"
#include "pi/alpm.hpp"
#include "qt_utils.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSocketNotifier>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

constexpr std::array HELPER_KINDS{Transaction::Install, Transaction::Remove, Transaction::Upgrade, Transaction::RateMirrors};
constexpr std::array FLATPAK_KINDS{Transaction::FlatpakInstall, Transaction::FlatpakRemove, Transaction::FlatpakUpdate, Transaction::FlatpakSetup};

/// What the helper is asked to do. No default: a new kind has to be named here.
QString helperVerb(Transaction::Kind kind) {
    switch (kind) {
    case Transaction::Install: return u"install"_s;
    case Transaction::Remove: return u"remove"_s;
    case Transaction::Upgrade: return u"upgrade"_s;
    case Transaction::RateMirrors: return u"rate-mirrors"_s;
    case Transaction::AurInstall:
    case Transaction::FlatpakInstall:
    case Transaction::FlatpakRemove:
    case Transaction::FlatpakUpdate:
    case Transaction::FlatpakSetup: break;
    }
    return {};
}

/// pacman redraws progress bars after '\r': only the last drawing of a line counts.
QStringView latest(QStringView line) {
    while (line.endsWith(u'\r')) {
        line.chop(1);
    }
    return line.sliced(line.lastIndexOf(u'\r') + 1);
}

}  // namespace

QString Transaction::helperPath() {
    if (auto path = qEnvironmentVariable("CACHYOS_PI_HELPER"); !path.isEmpty()) {
        return path;
    }
    // an uninstalled build runs its own helper, behind polkit's generic prompt
    const auto installed = u"" PI_HELPER_PATH ""_s;
    return QFileInfo::exists(installed) ? installed : QCoreApplication::applicationDirPath() + u"/cachyos-pi-helper"_s;
}

Transaction::Transaction(QObject* parent) : QObject(parent) {}

Transaction::~Transaction() {
    if (m_process && m_state == Running) {
        // ~QProcess would SIGKILL it and wait: let it go and finish on its own
        m_process->setParent(nullptr);
    }
}

bool Transaction::isFlatpak() const {
    return std::ranges::contains(FLATPAK_KINDS, m_kind);
}

QString Transaction::progressLabel() const {
    switch (m_pacman.phase) {
    case PacmanOutput::Refresh: return tr("Refreshing package databases");
    case PacmanOutput::Prepare: return tr("Preparing the update");
    case PacmanOutput::Download: return tr("Downloading packages");
    case PacmanOutput::Keyring: return tr("Checking keys");
    case PacmanOutput::Integrity: return tr("Checking package integrity");
    case PacmanOutput::Load: return tr("Loading package files");
    case PacmanOutput::Conflicts: return tr("Checking for file conflicts");
    case PacmanOutput::Space: return tr("Checking available disk space");
    case PacmanOutput::PreHooks: return tr("Running pre-transaction hooks");
    case PacmanOutput::Remove: return tr("Removing packages");
    case PacmanOutput::Install: return tr("Installing packages");
    case PacmanOutput::PostHooks: return tr("Running post-transaction hooks");
    case PacmanOutput::Unknown: break;
    }
    return {};
}

QString Transaction::title() const {
    const auto target = m_targets.value(0);
    const int count   = static_cast<int>(m_targets.size());
    switch (m_kind) {
    case Install:
        return count > 1 ? tr("Install %n package(s)", "", count)
                         : tr("Install %1").arg(target);
    case FlatpakInstall: return tr("Install %1").arg(target);
    case Remove:
        return count > 1 ? tr("Remove %n package(s)", "", count)
                         : tr("Remove %1").arg(target);
    case FlatpakRemove: return tr("Remove %1").arg(target);
    case Upgrade: return tr("Update the system");
    case FlatpakUpdate: return tr("Update Flatpak apps");
    case FlatpakSetup: return tr("Add Flathub");
    case RateMirrors: return tr("Rank the mirrors");
    default:
        return count > 1 ? tr("Build %n package(s) from the AUR", "", count)
                         : tr("Build %1 from the AUR").arg(target);
    }
}

QString Transaction::summary() const {
    switch (m_kind) {
    case FlatpakInstall:
        return tr("Flatpak will download the app and the runtime it needs, and install them for all users. It asks for permission itself if that is required.");
    case FlatpakRemove:
        return tr("The app will be removed, and with it the runtimes that no other app needs. Its data in your home directory is kept.");
    case FlatpakUpdate: return tr("Every installed Flatpak app and runtime will be updated.");
    case FlatpakSetup: return tr("Flathub will be added as an app source for all users.");
    case Upgrade: return tr("The package databases will be refreshed and every available update installed.");
    case RateMirrors:
        return tr("The download speed of the Arch and CachyOS mirrors will be measured and the mirror lists rewritten to prefer the fast ones. This takes a minute or two; a copy of the current lists is kept until the next ranking.");
    case AurInstall:
        return m_targets.size() > 1
            ? tr("paru will download the sources, build %1 as your user and then ask for permission to install them. This can take a while.").arg(m_targets.join(", "_L1))
            : tr("paru will download the sources, build the package as your user and then ask for permission to install it. This can take a while.");
    case Remove: return tr("%n package(s) will be removed:", "", planCount());
    default:
        return tr("%n package(s) will be installed (%1 to download):", "", planCount() - static_cast<int>(m_replacements.size()))
            .arg(qt_utils::format_size(m_downloadSize));
    }
}

QString Transaction::confirmLabel() const {
    if (!m_replacements.isEmpty()) {
        return m_kind == Upgrade ? tr("Replace and update") : tr("Replace and install");
    }
    switch (m_kind) {
    case Remove:
    case FlatpakRemove: return tr("Remove");
    case Upgrade:
    case FlatpakUpdate: return tr("Update");
    case FlatpakSetup: return tr("Add");
    case RateMirrors: return tr("Rank");
    default: return tr("Install");
    }
}

bool Transaction::usesHelper() const {
    return std::ranges::contains(HELPER_KINDS, m_kind);
}

void Transaction::setState(State state) {
    if (state == Running) {
        // a closed window must not end the process while pacman runs
        m_quitOnLastWindowClosed = QGuiApplication::quitOnLastWindowClosed();
        QGuiApplication::setQuitOnLastWindowClosed(false);
    } else if (m_state == Running) {
        QGuiApplication::setQuitOnLastWindowClosed(m_quitOnLastWindowClosed);
    }
    m_state = state;
    emit stateChanged();
}

void Transaction::appendLog(const QString& text) {
    m_partial += text;
    QStringList lines;
    qsizetype start = 0;
    for (qsizetype end = 0; (end = m_partial.indexOf(u'\n', start)) >= 0; start = end + 1) {
        const auto line = latest(QStringView(m_partial).sliced(start, end - start));
        // the helper's word that pkexec let it through, not output to show
        if (line.startsWith(QLatin1StringView(helper::kStarted))) {
            m_helperStarted = true;
            continue;
        }
        lines << line.toString();
    }
    // keep a trailing '\r': whatever comes next redraws the line
    const auto rest = QStringView(m_partial).sliced(start);
    const auto cr   = rest.size() > 1 ? rest.lastIndexOf(u'\r', rest.size() - 2) : -1;
    m_partial       = rest.sliced(cr + 1).toString();

    if (!lines.isEmpty()) {
        const auto row = m_log.rowCount();
        m_log.insertRows(row, static_cast<int>(lines.size()));
        for (qsizetype i = 0; i < lines.size(); ++i) {
            m_log.setData(m_log.index(static_cast<int>(row + i)), lines.at(i));
        }
        if (const auto excess = m_log.rowCount() - MAX_LOG_LINES; excess > 0) {
            m_log.removeRows(0, static_cast<int>(excess));
        }
    }
    auto last = latest(m_partial).trimmed();
    for (auto it = lines.crbegin(); last.isEmpty() && it != lines.crend(); ++it) {
        last = QStringView(*it).trimmed();
    }
    if (!last.isEmpty() && last != m_lastLine) {
        m_lastLine = last.toString();
        emit lastLineChanged();
    }
}

void Transaction::prepare(Kind kind, const QStringList& targets, const QList<Addon>& companions) {
    // AUR packages are only built from reviewed checkouts, see prepareAur()
    if (m_state != Idle || !std::ranges::contains(HELPER_KINDS, kind)) {
        return;
    }
    m_program = u"pkexec"_s;
    m_args    = {helperPath(), helperVerb(kind)};
    m_workingDirectory = u"/"_s;
    m_companions       = companions;
    begin(kind, targets);
}

void Transaction::prepareAur(const QStringList& names, const QStringList& directories, const QString& workingDirectory) {
    if (m_state != Idle || names.isEmpty() || directories.isEmpty()) {
        return;
    }
    // paru builds the checkouts that were reviewed in our own UI and nothing else: with
    // an AUR address that cannot be reached it stops when a dependency would have to
    // come from the AUR, instead of downloading and building a recipe nobody looked at.
    // Its install steps go through our helper, under one polkit action that remembers
    // the authentication, so the password is asked for once and not once per step.
    m_program = u"paru"_s;
    m_args    = QStringList{u"-B"_s, u"-i"_s, u"--noconfirm"_s, u"--nosudoloop"_s, u"--sudo"_s, u"pkexec"_s,
                   u"--sudoflags"_s, helperPath(), u"--mode=pkgbuilds"_s,
                   u"--aururl"_s, u"http://127.0.0.1:1"_s, u"--aurrpcurl"_s, u"http://127.0.0.1:1/rpc"_s}
        + directories;
    m_workingDirectory = workingDirectory;
    begin(AurInstall, names);
}

void Transaction::prepareFlatpak(Kind kind, const QStringList& names, const QStringList& arguments, const QStringList& cleanup) {
    if (m_state != Idle || !std::ranges::contains(FLATPAK_KINDS, kind) || arguments.isEmpty()) {
        return;
    }
    m_program          = u"flatpak"_s;
    m_args             = arguments;
    m_workingDirectory = u"/"_s;
    begin(kind, names);
    m_cleanupArgs = cleanup;
}

void Transaction::begin(Kind kind, const QStringList& targets) {
    m_kind = kind;
    m_cleanupArgs.clear();
    m_cleaning = false;
    m_targets  = targets;
    if (kind == Install) {
        m_targets.removeDuplicates();
    } else {
        m_companions.clear();
    }
    m_optionals = m_companions;
    m_selected.clear();
    for (const auto& item : m_companions) {
        m_selected << item.name;
    }
    m_plan.clear();
    m_replacements.clear();
    m_downloadSize = 0;
    m_planError.clear();
    m_log.setStringList({});
    m_decoder.resetState();
    m_pacman = {};
    m_partial.clear();
    m_lastLine.clear();
    m_helperStarted = false;
    m_success = false;
    m_failureReason.clear();
    emit progressChanged();
    emit lastLineChanged();

    if ((usesHelper() || kind == AurInstall) && !QFileInfo(helperPath()).isExecutable()) {
        m_optionals.clear();
        m_selected.clear();
        m_planError = tr("%1 is missing. Reinstall the package installer.").arg(helperPath());
    }
    emit optionalsChanged();
    if (m_planError.isEmpty() && (kind == Install || kind == Remove || kind == Upgrade)) {
        replan();
    } else {
        emit planChanged();
        setState(Confirm);
    }
}

void Transaction::toggleOptional(const QString& name) {
    if (m_state != Confirm || !std::ranges::contains(m_optionals, name, &Addon::name)) {
        return;
    }
    if (!m_selected.removeOne(name)) {
        m_selected << name;
    }
    replan();
}

void Transaction::replan() {
    using namespace pi::alpm;
    const auto op = m_kind == Install ? Operation::Install : m_kind == Remove ? Operation::Remove
                                                                              : Operation::Upgrade;
    auto targets  = m_targets;
    QStringList addons;
    for (const auto& name : m_selected) {
        (std::ranges::contains(m_companions, name, &Addon::name) ? targets : addons) << name;
    }
    const auto generation = ++m_generation;
    m_replanning          = m_state != Idle;
    setState(Planning);
    emit planChanged();
    QtConcurrent::run([op, targets, addons]() -> PlanResult {
        auto handle = Handle::open();
        if (!handle) {
            return std::unexpected(handle.error());
        }
        return handle->plan(op, qt_utils::to_std_strings(targets), qt_utils::to_std_strings(addons));
    }).then(this, [this, targets, addons, generation](PlanResult result) {
        if (generation != m_generation) {
            return;
        }
        if (result && m_kind == Install) {
            auto choices = m_companions;
            for (const auto& opt : result->optionals) {
                const auto name = qt_utils::to_qstring(opt.name);
                if (!std::ranges::contains(choices, name, &Addon::name)) {
                    choices.append({name, qt_utils::to_qstring(opt.description)});
                }
            }
            if (choices != m_optionals) {
                m_optionals = choices;
                emit optionalsChanged();
            }
            // Removing a companion can also remove the reason for a selected add-on.
            if (m_selected.removeIf([&](const auto& name) { return !std::ranges::contains(choices, name, &Addon::name); })) {
                replan();
                return;
            }
        }
        m_plan.clear();
        m_cleanupArgs.clear();
        m_replacements.clear();
        m_planError.clear();
        m_downloadSize = 0;
        if (!result) {
            const auto& failure = result.error();
            if (m_kind == Remove && !failure.dependents.empty()) {
                const auto total = static_cast<int>(failure.dependents.size());
                const auto shown = qt_utils::to_qstring_list(failure.dependents).mid(0, 8).join(u", "_s);
                const auto names = qt_utils::to_qstring_list(failure.blocked).join(u", "_s);
                const auto head  = failure.blocked.size() > 1
                    ? tr("%1 cannot be removed: %n installed package(s) depend on them.", nullptr, total).arg(names)
                    : tr("%1 cannot be removed: %n installed package(s) depend on it.", nullptr, total).arg(names);
                m_planError      = head + u'\n' + (total > 8 ? tr("Among them: %1, …").arg(shown) : tr("Needed by: %1").arg(shown));
            } else if (m_kind != Upgrade || failure.error.code == pi::ErrorCode::PermissionDenied) {
                m_planError = qt_utils::to_qstring(failure.error.context);
            }
        } else {
            for (const auto& pkg : result->remove) {
                const auto name = qt_utils::to_qstring(pkg.name);
                m_plan.append({name, qt_utils::to_qstring(pkg.version), pkg.requested, true, true});
                if (m_kind != Remove) {
                    m_replacements << name;
                }
            }
            // --asdeps on the install itself would also change the reason for the main targets.
            QStringList dependencies;
            for (const auto& pkg : result->add) {
                const auto name = qt_utils::to_qstring(pkg.name);
                m_plan.append({name, qt_utils::to_qstring(pkg.version), pkg.requested, false, pkg.installed});
                if (!pkg.installed && addons.contains(name)) {
                    dependencies << name;
                }
            }
            if (!dependencies.isEmpty()) {
                m_cleanupArgs = {m_args.front(), u"mark-dependencies"_s};
                m_cleanupArgs << dependencies;
            }
            std::ranges::stable_sort(m_plan, std::greater{}, &PlanEntry::requested);
            m_downloadSize = result->download_size;
            if (m_kind != Upgrade && m_plan.isEmpty()) {
                m_planError = m_kind == Install ? tr("Already installed and up to date.") : tr("Nothing to do.");
            }
        }
        m_args = {m_args.front(), helperVerb(m_kind)};
        if (!m_replacements.isEmpty()) {
            m_args.insert(1, u"replace"_s);
            m_args << m_replacements << u"--"_s;
            for (const auto& pkg : result->add) {
                m_args << qt_utils::to_qstring(pkg.name);
            }
            m_args << u"--"_s;
        }
        m_args << targets << addons;
        emit planChanged();
        setState(Confirm);
    });
}

// pacman suppresses its progress bars on a pipe. Give it a fixed-width terminal
// for output only. If devpts is unavailable, keep the usual QProcess pipes.
int Transaction::upgradeTerminal(QProcess* process) {
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (master < 0) {
        return -1;
    }
    const winsize size{.ws_row = 40, .ws_col = 128, .ws_xpixel = 0, .ws_ypixel = 0};
    const bool ready = ::grantpt(master) == 0 && ::unlockpt(master) == 0 && ::ioctl(master, TIOCSWINSZ, &size) == 0;
    const int slave  = ready ? ::ioctl(master, TIOCGPTPEER, O_WRONLY | O_NOCTTY | O_CLOEXEC) : -1;
    if (slave < 0) {
        ::close(master);
        return -1;
    }

    auto* notifier = new QSocketNotifier(master, QSocketNotifier::Read, this);
    connect(process, &QObject::destroyed, notifier, &QObject::deleteLater);
    connect(notifier, &QObject::destroyed, [master, slave] {
        ::close(slave);
        ::close(master);
    });
    const auto drain = [this, master](bool flush) {
        const auto phase = m_pacman.phase;
        const int before = progress();
        char buffer[8192];
        QString log;
        do {
            const auto n = ::read(master, buffer, sizeof(buffer));
            if (n > 0) {
                const QString text = m_decoder(QByteArrayView(buffer, n));
                log += m_pacman.feed(text);
            } else if (n == 0 || errno != EINTR) {
                break;
            }
        } while (flush);
        if (flush) {
            log += m_pacman.feed(u"\n");
        }
        if (phase != m_pacman.phase || before != progress()) {
            emit progressChanged();
        }
        if (!log.isEmpty()) {
            appendLog(log);
        }
    };
    connect(notifier, &QSocketNotifier::activated, this, [drain] { drain(false); });
    // The process may exit before the last read notification is delivered.
    connect(process, &QProcess::finished, this, [notifier, drain] {
        notifier->setEnabled(false);
        drain(true);
    });
    return slave;
}

void Transaction::launch(const QString& program, const QStringList& args, const QString& workingDirectory) {
    auto* process = new QProcess(this);
    m_process     = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    // script that asks reads the end of input, not a pipe that stays open
    process->setStandardInputFile(QProcess::nullDevice());
    process->setWorkingDirectory(workingDirectory);
    const int terminal = m_kind == Upgrade ? upgradeTerminal(process) : -1;
    process->setChildProcessModifier([terminal] {
        // a group of its own, so one SIGINT reaches everything it started (makepkg, ...)
        ::setpgid(0, 0);
        if (terminal >= 0) {
            ::dup2(terminal, STDOUT_FILENO);
            ::dup2(terminal, STDERR_FILENO);
        }
    });
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == m_process && m_state == Running) {
            appendLog(m_decoder(process->readAllStandardOutput()));
        }
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        m_process = nullptr;
        appendLog(m_decoder(process->readAllStandardOutput()));
        onRunFinished(exitCode, status);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && process == m_process) {
            process->deleteLater();
            m_process = nullptr;
            appendLog(tr("Could not start %1").arg(process->program()) + u'\n');
            finish(false);
        }
    });
    process->start(program, args);
}

void Transaction::interrupt() {
    if (m_process && m_process->processId() > 0) {
        ::kill(-static_cast<pid_t>(m_process->processId()), SIGINT);
    }
}

void Transaction::confirm() {
    if (m_state != Confirm || !m_planError.isEmpty()) {
        return;
    }
    setState(Running);
    appendLog(u"$ %1 %2\n"_s.arg(m_program, m_args.join(u' ')));
    launch(m_program, m_args, m_workingDirectory);
}

void Transaction::onRunFinished(int exitCode, QProcess::ExitStatus status) {
    const bool success = status == QProcess::NormalExit && exitCode == 0;
    if (m_cleaning) {
        // Removing unused Flatpak runtimes is best effort.
        if (!success && isFlatpak()) {
            appendLog(tr("\nThe unused runtimes could not be removed (exit code %1).\n").arg(exitCode));
        }
        finish(success || isFlatpak());
        return;
    }
    if (success && !m_cleanupArgs.isEmpty()) {
        m_cleaning = true;
        appendLog(u"$ %1 %2\n"_s.arg(m_program, m_cleanupArgs.join(u' ')));
        launch(m_program, m_cleanupArgs, m_workingDirectory);
        return;
    }
    // pkexec: 126 = dismissed by the user, 127 = not authorized. What the helper starts can
    // end with the same codes, but then the helper has announced itself first.
    if (!success && usesHelper() && (exitCode == 126 || exitCode == 127) && !m_helperStarted) {
        m_failureReason = tr("Authentication was cancelled or denied. Nothing was changed.");
    } else if (!success) {
        appendLog(tr("\nThe operation failed (exit code %1).\n").arg(exitCode));
    }
    finish(success);
}

void Transaction::finish(bool success) {
    if (!success && m_cleaning && m_kind == Install) {
        m_failureReason = tr("Packages were installed, but the optional add-ons could not be marked as dependencies.");
    }
    m_cleaning = false;
    if (!m_partial.isEmpty()) {
        appendLog(u"\n"_s);
    }
    m_success = success;
    setState(Finished);
    emit finished(success);
    // the window may have been closed while the transaction kept the application alive
    if (QGuiApplication::quitOnLastWindowClosed() && std::ranges::none_of(QGuiApplication::topLevelWindows(), &QWindow::isVisible)) {
        QCoreApplication::quit();
    }
}

void Transaction::copyLog() const {
    QGuiApplication::clipboard()->setText(m_log.stringList().join(u'\n'));
}

void Transaction::cancel() {
    switch (m_state) {
    case Planning:
        ++m_generation;  // Ignore the result even if another plan is already running.
        [[fallthrough]];
    case Confirm: setState(Idle); break;
    case Running:
        // Never interrupt pacman itself; only work done as the user can be stopped.
        if (cancellable()) {
            interrupt();
        }
        break;
    default: break;
    }
}

void Transaction::dismiss() {
    if (m_state == Finished) {
        setState(Idle);
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include "transaction.hpp"
#include "helper/shared.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QRegularExpression>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <array>
#include <csignal>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

constexpr std::array HELPER_KINDS{Transaction::Install, Transaction::Remove, Transaction::Upgrade, Transaction::RateMirrors};
constexpr std::array FLATPAK_KINDS{Transaction::FlatpakInstall, Transaction::FlatpakRemove, Transaction::FlatpakUpdate, Transaction::FlatpakSetup};

/// What the helper is asked to do. No default: a new kind has to be named here.
QString helperVerb(Transaction::Kind kind) {
    switch (kind) {
    case Transaction::Install:
        return u"install"_s;
    case Transaction::Remove:
        return u"remove"_s;
    case Transaction::Upgrade:
        return u"upgrade"_s;
    case Transaction::RateMirrors:
        return u"rate-mirrors"_s;
    case Transaction::AurInstall:
    case Transaction::FlatpakInstall:
    case Transaction::FlatpakRemove:
    case Transaction::FlatpakUpdate:
    case Transaction::FlatpakSetup:
        break;
    }
    return {};
}

/// Operations previewed with lock-free libalpm dry-run before running.
bool plannable(Transaction::Kind kind) {
    return kind == Transaction::Install || kind == Transaction::Remove || kind == Transaction::Upgrade;
}

alpmdb::PlanOp toPlanOp(Transaction::Kind kind) {
    switch (kind) {
    case Transaction::Remove:
        return alpmdb::PlanOp::Remove;
    case Transaction::Upgrade:
        return alpmdb::PlanOp::Upgrade;
    default:
        return alpmdb::PlanOp::Install;
    }
}

/// pacman redraws progress bars after '\r': only the last drawing of a line counts.
QStringView latest(QStringView line) {
    while (line.endsWith(u'\r')) {
        line.chop(1);
    }
    return line.sliced(line.lastIndexOf(u'\r') + 1);
}

QString stripPkgVersion(const QString& nameVer) {
    static const QRegularExpression suffix(u"^(.+)-[^-]+-[^-]+$"_s);
    if (const auto match = suffix.match(nameVer); match.hasMatch()) {
        return match.captured(1);
    }
    return nameVer;
}

}  // namespace

int OptionalModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

QVariant OptionalModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size()) {
        return {};
    }
    const auto& entry = m_entries.at(index.row());
    switch (role) {
    case NameRole:
        return entry.name;
    case DescriptionRole:
        return entry.description;
    case SelectedRole:
        return entry.checked;
    case CompanionRole:
        return entry.companion;
    default:
        return {};
    }
}

QHash<int, QByteArray> OptionalModel::roleNames() const {
    return {
        {NameRole, "name"_ba},
        {DescriptionRole, "description"_ba},
        {SelectedRole, "selected"_ba},
        {CompanionRole, "companion"_ba},
    };
}

void OptionalModel::clear() {
    if (m_entries.isEmpty()) {
        return;
    }
    beginResetModel();
    m_entries.clear();
    endResetModel();
}

void OptionalModel::setEntries(QList<OptionalEntry> entries) {
    beginResetModel();
    m_entries = std::move(entries);
    endResetModel();
}

bool OptionalModel::toggle(const QString& name) {
    for (qsizetype i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].name == name) {
            m_entries[i].checked = !m_entries[i].checked;
            const auto idx       = index(static_cast<int>(i));
            emit dataChanged(idx, idx, {SelectedRole});
            return true;
        }
    }
    return false;
}

QString Transaction::helperPath() {
#ifdef PI_TRANSACTION_TESTING
    if (auto path = qEnvironmentVariable("CACHYOS_PI_HELPER"); !path.isEmpty()) {
        return path;
    }
#endif
    // an uninstalled build runs its own helper, behind polkit's generic prompt
    const auto installed = u"" PI_HELPER_PATH ""_s;
    return QFileInfo::exists(installed) ? installed : QCoreApplication::applicationDirPath() + u"/cachyos-pi-helper"_s;
}

Transaction::Transaction(QObject* parent)
  : QObject(parent),
    m_planner([](alpmdb::PlanOp op, const QStringList& targets, const QString& db, const QStringList& optionalTargets) {
        return alpmdb::plan(op, targets, db, optionalTargets);
    }),
    m_discoverer([](const QStringList& targets, const QStringList& companions, const QString& db) {
        return alpmdb::discoverOptionals(targets, companions, db);
    }) { }

Transaction::~Transaction() {
    if (m_process && m_state == Running) {
        // ~QProcess would SIGKILL it and wait: let it go and finish on its own
        m_process->setParent(nullptr);
    }
}

bool Transaction::isFlatpak() const {
    return std::ranges::contains(FLATPAK_KINDS, m_kind);
}

bool Transaction::mixedPlan() const {
    return m_kind != Remove && std::ranges::any_of(m_plan, &PlanEntry::removing);
}

int Transaction::selectedOptionalCount() const {
    return static_cast<int>(std::ranges::count_if(m_optionals.entries(), &OptionalEntry::checked));
}

bool Transaction::hasPrecheckedOptionals() const {
    return std::ranges::any_of(m_optionals.entries(), &OptionalEntry::checked);
}

QStringList Transaction::selectedOptionalNames() const {
    QStringList out;
    for (const auto& entry : m_optionals.entries()) {
        if (entry.checked) {
            out << entry.name;
        }
    }
    return out;
}

QString Transaction::title() const {
    const auto target = m_targets.value(0);
    switch (m_kind) {
    case Install:
    case FlatpakInstall:
        return tr("Install %1").arg(target);
    case Remove:
    case FlatpakRemove:
        return tr("Remove %1").arg(target);
    case Upgrade:
        return tr("Update the system");
    case FlatpakUpdate:
        return tr("Update Flatpak apps");
    case FlatpakSetup:
        return tr("Add Flathub");
    case RateMirrors:
        return tr("Rank the mirrors");
    default:
        return m_targets.size() > 1 ? tr("Build %n package(s) from the AUR", "", static_cast<int>(m_targets.size()))
                                    : tr("Build %1 from the AUR").arg(target);
    }
}

QString Transaction::summary() const {
    switch (m_kind) {
    case FlatpakInstall:
        return tr("Flatpak will download the app and the runtime it needs, and install them for all users. It asks for permission itself if that is required.");
    case FlatpakRemove:
        return tr("The app will be removed, and with it the runtimes that no other app needs. Its data in your home directory is kept.");
    case FlatpakUpdate:
        return tr("Every installed Flatpak app and runtime will be updated.");
    case FlatpakSetup:
        return tr("Flathub will be added as an app source for all users.");
    case RateMirrors:
        return tr("The download speed of the Arch and CachyOS mirrors will be measured and the mirror lists rewritten to prefer the fast ones. This takes a minute or two; a copy of the current lists is kept until the next ranking.");
    case AurInstall:
        return m_targets.size() > 1
            ? tr("paru will download the sources, build %1 as your user and then ask for permission to install them. This can take a while.").arg(m_targets.join(", "_L1))
            : tr("paru will download the sources, build the package as your user and then ask for permission to install it. This can take a while.");
    case Remove:
        return tr("%n package(s) will be removed:", "", planCount());
    case Upgrade: {
        if (m_plan.isEmpty()) {
            return tr("The package databases will be refreshed and every available update installed.");
        }
        const auto removingCount = static_cast<int>(std::ranges::count_if(m_plan, &PlanEntry::removing));
        const auto addingCount   = planCount() - removingCount;
        const auto sizeStr       = QLocale().formattedDataSize(m_downloadSize, 1, QLocale::DataSizeIecFormat);
        return removingCount > 0
            ? tr("%n package(s) will be updated (%1 to download), %2 removed:", "", addingCount).arg(sizeStr).arg(removingCount)
            : tr("%n package(s) will be updated (%1 to download):", "", addingCount).arg(sizeStr);
    }
    default: {
        const auto removingCount = static_cast<int>(std::ranges::count_if(m_plan, &PlanEntry::removing));
        const auto addingCount   = planCount() - removingCount;
        const auto sizeStr       = QLocale().formattedDataSize(m_downloadSize, 1, QLocale::DataSizeIecFormat);
        return removingCount > 0
            ? tr("%n package(s) will be installed (%1 to download), %2 removed:", "", addingCount).arg(sizeStr).arg(removingCount)
            : tr("%n package(s) will be installed (%1 to download):", "", addingCount).arg(sizeStr);
    }
    }
}

QString Transaction::confirmLabel() const {
    if (hasConflicts()) {
        if (m_kind == Upgrade) {
            return m_destructiveConflict ? tr("Remove and update") : tr("Replace and update");
        }
        return m_destructiveConflict ? tr("Remove and install") : tr("Replace and install");
    }
    switch (m_kind) {
    case Remove:
    case FlatpakRemove:
        return tr("Remove");
    case Upgrade:
    case FlatpakUpdate:
        return tr("Update");
    case FlatpakSetup:
        return tr("Add");
    case RateMirrors:
        return tr("Rank");
    default:
        return tr("Install");
    }
}

QString Transaction::conflictNotice() const {
    if (m_conflicts.isEmpty()) {
        return {};
    }
    if (m_conflicts.size() == 1) {
        const auto& c = m_conflicts.front();
        if (m_midRunConflict) {
            return m_destructiveConflict
                ? tr("A conflict was found in the refreshed repositories: “%1” conflicts with installed “%2”. Continuing will remove “%2”.")
                      .arg(c.incoming, c.removing)
                : tr("A conflict was found in the refreshed repositories: “%1” conflicts with installed “%2”. Continuing will replace “%2”.")
                      .arg(c.incoming, c.removing);
        }
        return m_destructiveConflict
            ? tr("“%1” conflicts with “%2”, which is currently installed. Continuing will remove “%2”.")
                  .arg(c.incoming, c.removing)
            : tr("“%1” conflicts with “%2”, which is currently installed. Continuing will replace “%2”.")
                  .arg(c.incoming, c.removing);
    }
    QStringList removing;
    for (const auto& c : m_conflicts) {
        if (!removing.contains(c.removing)) {
            removing << c.removing;
        }
    }
    return tr("This operation conflicts with %n installed package(s) (%1). Continuing will remove them.", "",
        static_cast<int>(removing.size()))
        .arg(removing.join(u", "_s));
}

bool Transaction::usesHelper() const {
    return std::ranges::contains(HELPER_KINDS, m_kind);
}

QStringList Transaction::buildHelperArgs(bool replace) const {
    QStringList args{helperPath(), helperVerb(m_kind)};
    // Upgrade only passes --replace once pacman -Syu has refreshed /var/lib/pacman/sync and
    // conflict recovery planned against those exact databases, never against a stale cache.
    const bool passReplace = replace && (m_kind == Install || (m_kind == Upgrade && m_midRunConflict));
    if (passReplace) {
        args << u"--replace"_s;
    }
    if (m_kind == Remove || (m_kind == Install && !m_installAsDeps)) {
        args << m_targets;
    }
    if (m_kind == Install) {
        QStringList asDeps;
        if (m_installAsDeps) {
            asDeps << m_targets;
        }
        for (const auto& opt : m_addedOptionals) {
            if (!asDeps.contains(opt)) {
                asDeps << opt;
            }
        }
        if (!asDeps.isEmpty()) {
            args << u"--asdeps"_s << asDeps;
        }
    }
    return args;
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

void Transaction::setReplanning(bool replanning) {
    if (m_replanning != replanning) {
        m_replanning = replanning;
        emit replanningChanged();
    }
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
        if (m_state == Running) {
            m_runLines.append(lines);
            if (const auto runExcess = m_runLines.size() - MAX_LOG_LINES; runExcess > 0) {
                m_runLines.remove(0, runExcess);
            }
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

void Transaction::prepare(Kind kind, const QStringList& targets, const QString& syncedDbPath) {
    // AUR packages are only built from reviewed checkouts, see prepareAur()
    if (m_state != Idle || !std::ranges::contains(HELPER_KINDS, kind)) {
        return;
    }
    if (kind == Install) {
        prepareInstall(targets, {});
        return;
    }
    m_companions.clear();
    m_installAsDeps = false;
    m_syncedDbPath  = syncedDbPath;
    m_program       = u"pkexec"_s;
#ifdef PI_TRANSACTION_TESTING
    if (const auto pkexec = qEnvironmentVariable("CACHYOS_PI_PKEXEC"); !pkexec.isEmpty()) {
        m_program = pkexec;
    }
#endif
    m_kind    = kind;
    m_targets = targets;
    m_addedOptionals.clear();
    m_args             = buildHelperArgs(false);
    m_workingDirectory = u"/"_s;
    begin(kind, targets);
}

void Transaction::prepareInstall(const QStringList& targets, const QStringList& companions, bool asDeps) {
    if (m_state != Idle || targets.isEmpty()) {
        return;
    }
    m_syncedDbPath.clear();
    m_companions    = companions;
    m_installAsDeps = asDeps;
    m_program       = u"pkexec"_s;
#ifdef PI_TRANSACTION_TESTING
    if (const auto pkexec = qEnvironmentVariable("CACHYOS_PI_PKEXEC"); !pkexec.isEmpty()) {
        m_program = pkexec;
    }
#endif
    m_kind    = Install;
    m_targets = targets;
    m_addedOptionals.clear();
    m_args             = buildHelperArgs(false);
    m_workingDirectory = u"/"_s;
    begin(Install, targets);
}

void Transaction::prepareAur(const QStringList& names, const QStringList& directories, const QString& workingDirectory) {
    if (m_state != Idle || names.isEmpty() || directories.isEmpty()) {
        return;
    }
    m_syncedDbPath.clear();
    m_companions.clear();
    m_installAsDeps = false;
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
    m_syncedDbPath.clear();
    m_companions.clear();
    m_installAsDeps    = false;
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
    m_plan.clear();
    m_optionals.clear();
    m_conflicts.clear();
    m_addedOptionals.clear();
    m_approvedRemovals.clear();
    m_planError.clear();
    m_downloadSize        = 0;
    m_destructiveConflict = false;
    m_approvedDestructive = false;
    m_replaceConfirmed    = false;
    m_midRunConflict      = false;
    setReplanning(false);
    m_log.setStringList({});
    m_runLines.clear();
    m_decoder.resetState();
    m_partial.clear();
    m_lastLine.clear();
    m_helperStarted = false;
    m_success       = false;
    m_failureReason.clear();
    emit optionalsChanged();
    emit lastLineChanged();

    if ((usesHelper() || kind == AurInstall) && !QFileInfo(helperPath()).isExecutable()) {
        m_planError = tr("%1 is missing. Reinstall the package installer.").arg(helperPath());
    }
    if (!m_planError.isEmpty() || !plannable(kind)) {
        emit planChanged();
        setState(Confirm);
        return;
    }
    emit planChanged();
    if (kind == Install) {
        startInitialInstallPlanning();
    } else {
        startPlanning(kind == Upgrade ? m_syncedDbPath : QString());
    }
}

void Transaction::startInitialInstallPlanning() {
    const auto gen = ++m_generation;
    setState(Planning);
    QtConcurrent::run([discoverer = m_discoverer, planner = m_planner, targets = m_targets, companions = m_companions] {
        auto candidates = discoverer(targets, companions, {});
        QStringList prechecked;
        for (const auto& c : candidates) {
            if (c.companion) {
                prechecked << c.name;
            }
        }
        auto result = planner(alpmdb::PlanOp::Install, targets, {}, prechecked);
        return std::pair{std::move(candidates), std::move(result)};
    }).then(this, [this, gen](std::pair<QList<alpmdb::OptionalCandidate>, alpmdb::PlanResult> outcome) {
        if (gen != m_generation || m_state != Planning) {
            return;
        }
        QList<OptionalEntry> entries;
        entries.reserve(outcome.first.size());
        for (const auto& c : outcome.first) {
            entries.push_back({
                .name        = c.name,
                .description = c.description,
                .checked     = c.companion,
                .companion   = c.companion,
            });
        }
        m_optionals.setEntries(std::move(entries));
        emit optionalsChanged();
        onPlanFinished(std::move(outcome.second));
    });
}

void Transaction::startPlanning(const QString& dbPathOverride) {
    const auto gen = ++m_generation;
    setState(Planning);
    const auto op       = toPlanOp(m_kind);
    const auto optNames = m_kind == Install ? selectedOptionalNames() : QStringList{};
    QtConcurrent::run([planner = m_planner, op, targets = m_targets, dbPathOverride, optNames] {
        return planner(op, targets, dbPathOverride, optNames);
    }).then(this, [this, gen](alpmdb::PlanResult result) {
        if (gen == m_generation && m_state == Planning) {
            onPlanFinished(std::move(result));
        }
    });
}

void Transaction::toggleOptional(const QString& name) {
    if (m_state != Confirm || m_kind != Install) {
        return;
    }
    if (!m_optionals.toggle(name)) {
        return;
    }
    emit optionalsChanged();
    setReplanning(true);
    const auto gen      = ++m_generation;
    const auto selected = selectedOptionalNames();
    QtConcurrent::run([planner = m_planner, targets = m_targets, selected] {
        return planner(alpmdb::PlanOp::Install, targets, {}, selected);
    }).then(this, [this, gen](alpmdb::PlanResult result) {
        if (gen == m_generation && m_state == Confirm) {
            onReplanFinished(std::move(result));
        }
    });
}

void Transaction::applyPlanResult(alpmdb::PlanResult result) {
    m_plan.clear();
    m_plan.reserve(result.items.size());
    for (const auto& item : result.items) {
        m_plan.push_back({item.name, item.version, item.requested, item.removing, item.conflict});
    }
    m_conflicts           = std::move(result.conflicts);
    m_addedOptionals      = std::move(result.addedOptionals);
    m_downloadSize        = result.downloadSize;
    m_destructiveConflict = std::ranges::any_of(m_conflicts, [](const auto& c) { return !c.dropIn; });
}

void Transaction::launch(const QString& program, const QStringList& args, const QString& workingDirectory, const QProcessEnvironment& env) {
    auto* process = new QProcess(this);
    m_process     = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    // script that asks reads the end of input, not a pipe that stays open
    process->setStandardInputFile(QProcess::nullDevice());
    process->setWorkingDirectory(workingDirectory);
    process->setProcessEnvironment(env);
    // a group of its own, so one SIGINT reaches everything it started (makepkg, ...)
    process->setChildProcessModifier([] { ::setpgid(0, 0); });
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        if (process == m_process && m_state == Running) {
            appendLog(m_decoder(process->readAllStandardOutput()));
        }
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        if (process != m_process) {
            return;  // cancelled
        }
        m_process = nullptr;
        if (m_state == Running) {
            appendLog(m_decoder(process->readAllStandardOutput()));
            onRunFinished(exitCode, status);
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || process != m_process) {
            return;
        }
        process->deleteLater();
        m_process          = nullptr;
        const auto message = tr("Could not start %1").arg(process->program());
        if (m_state == Running) {
            appendLog(message + u'\n');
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

void Transaction::onPlanFinished(alpmdb::PlanResult result) {
    const auto error = result.error;
    applyPlanResult(std::move(result));

    if (m_midRunConflict) {
        if (!error.isEmpty()) {
            m_failureReason = error;
            emit planChanged();
            finish(false);
            return;
        }
        if (m_conflicts.isEmpty()) {
            m_failureReason = tr("Could not finish because of conflicting packages.");
            emit planChanged();
            finish(false);
            return;
        }
    } else {
        if (!error.isEmpty()) {
            if (m_kind != Upgrade) {
                m_planError = error;
            }
        } else if (m_plan.isEmpty() && m_kind != Upgrade) {
            m_planError = m_kind == Install ? tr("Already installed and up to date.") : tr("Nothing to do.");
        }
    }

    if (usesHelper()) {
        m_args = buildHelperArgs(!m_conflicts.isEmpty());
    }
    emit planChanged();
    setState(Confirm);

    // If the user already confirmed these exact upgrade conflict removals against the cached DB
    // and refreshing /var/lib/pacman/sync introduced no unseen conflicts, proceed directly.
    if (m_midRunConflict && m_kind == Upgrade && !m_approvedRemovals.isEmpty()) {
        const bool allApproved = (!m_destructiveConflict || m_approvedDestructive)
            && std::ranges::all_of(m_conflicts, [&](const auto& c) {
                   return m_approvedRemovals.contains(c.removing);
               });
        m_approvedRemovals.clear();
        if (allApproved) {
            confirm();
        }
    }
}

void Transaction::onReplanFinished(alpmdb::PlanResult result) {
    setReplanning(false);
    const auto error = result.error;
    applyPlanResult(std::move(result));
    m_planError.clear();
    if (!error.isEmpty()) {
        m_planError = error;
    } else if (m_plan.isEmpty()) {
        m_planError = tr("Already installed and up to date.");
    }
    if (usesHelper()) {
        m_args = buildHelperArgs(!m_conflicts.isEmpty());
    }
    emit planChanged();
}

void Transaction::confirm() {
    if (m_state != Confirm || m_replanning || !m_planError.isEmpty()) {
        return;
    }
    m_replaceConfirmed = usesHelper() && m_args.contains(u"--replace"_s);
    m_approvedRemovals.clear();
    m_approvedDestructive = false;
    if (m_kind == Upgrade && !m_midRunConflict && !m_conflicts.isEmpty()) {
        m_approvedDestructive = m_destructiveConflict;
        for (const auto& c : m_conflicts) {
            if (!m_approvedRemovals.contains(c.removing)) {
                m_approvedRemovals << c.removing;
            }
        }
    }
    m_helperStarted = false;
    m_runLines.clear();
    setState(Running);
    appendLog(u"$ %1 %2\n"_s.arg(m_program, m_args.join(u' ')));
    launch(m_program, m_args, m_workingDirectory);
}

void Transaction::onRunFinished(int exitCode, QProcess::ExitStatus status) {
    const bool success = status == QProcess::NormalExit && exitCode == 0;
    if (m_cleaning) {
        // what was asked for is done; the cleanup is a courtesy
        m_cleaning = false;
        if (!success) {
            appendLog(tr("\nThe unused runtimes could not be removed (exit code %1).\n").arg(exitCode));
        }
        finish(true);
        return;
    }
    if (success && !m_cleanupArgs.isEmpty()) {
        m_cleaning = true;
        m_runLines.clear();
        appendLog(u"$ %1 %2\n"_s.arg(m_program, m_cleanupArgs.join(u' ')));
        launch(m_program, m_cleanupArgs, m_workingDirectory);
        return;
    }
    // pkexec: 126 = dismissed by the user, 127 = not authorized. What the helper starts can
    // end with the same codes, but then the helper has announced itself first.
    if (!success && usesHelper() && (exitCode == 126 || exitCode == 127) && !m_helperStarted) {
        m_failureReason = tr("Authentication was cancelled or denied. Nothing was changed.");
        finish(false);
        return;
    }

    if (!success) {
        if (!m_partial.isEmpty()) {
            appendLog(u"\n"_s);
        }
        static const QRegularExpression conflictLine(uR"(^:: (\S+) and (\S+) are in conflict(?:\s+\(.*\))?$)"_s);
        QString conflictA;
        QString conflictB;
        bool logHasConflict = false;
        for (const auto& line : m_runLines) {
            const auto trimmed = line.trimmed();
            if (trimmed.contains("failed to prepare transaction (conflicting dependencies)"_L1)
                || trimmed.contains("unresolvable package conflicts detected"_L1)
                || trimmed.contains("can not install conflicting packages with --noconfirm"_L1)) {
                logHasConflict = true;
            }
            if (const auto match = conflictLine.match(trimmed); match.hasMatch()) {
                logHasConflict = true;
                if (conflictA.isEmpty()) {
                    conflictA = stripPkgVersion(match.captured(1));
                    conflictB = stripPkgVersion(match.captured(2));
                }
            }
        }

        const auto windows      = QGuiApplication::topLevelWindows();
        const bool windowHidden = !windows.isEmpty() && std::ranges::none_of(windows, &QWindow::isVisible);
        if (logHasConflict && (m_kind == Install || m_kind == Upgrade) && !m_replaceConfirmed && !m_midRunConflict
            && !windowHidden) {
            m_midRunConflict = true;
            m_syncedDbPath.clear();
            startPlanning({});
            return;
        }

        if (logHasConflict) {
            m_failureReason = (!conflictA.isEmpty() && !conflictB.isEmpty())
                ? tr("Could not finish because “%1” and “%2” conflict with each other.").arg(conflictA, conflictB)
                : tr("Could not finish because of conflicting packages.");
        }
        appendLog(tr("\nThe operation failed (exit code %1).\n").arg(exitCode));
    }
    finish(success);
}

void Transaction::finish(bool success) {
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
        ++m_generation;
        setReplanning(false);
        interrupt();
        m_process = nullptr;
        setState(Idle);
        break;
    case Confirm:
        ++m_generation;
        setReplanning(false);
        setState(Idle);
        break;
    case Running:
        // Never interrupt pacman itself; only work done as the user can be stopped.
        if (cancellable()) {
            interrupt();
        }
        break;
    default:
        break;
    }
}

void Transaction::dismiss() {
    if (m_state == Finished) {
        setState(Idle);
    }
}

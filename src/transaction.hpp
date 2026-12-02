// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "alpmdb.hpp"

#include <QAbstractListModel>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QStringDecoder>
#include <QStringListModel>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <functional>

/// One package that a planned repository operation installs, updates, or removes.
struct PlanEntry {
    Q_GADGET
    QML_VALUE_TYPE(planEntry)
    Q_PROPERTY(QString name MEMBER name FINAL)
    Q_PROPERTY(QString version MEMBER version FINAL)
    Q_PROPERTY(bool requested MEMBER requested FINAL)
    Q_PROPERTY(bool removing MEMBER removing FINAL)
    Q_PROPERTY(bool conflict MEMBER conflict FINAL)

 public:
    QString name;
    QString version;
    bool requested = false;  ///< one of the targets rather than a dependency
    bool removing  = false;
    bool conflict  = false;  ///< removed because of a package conflict
};

/// One selectable optional add-on shown during installation confirmation.
struct OptionalEntry {
    Q_GADGET
    QML_VALUE_TYPE(optionalEntry)
    Q_PROPERTY(QString name MEMBER name FINAL)
    Q_PROPERTY(QString description MEMBER description FINAL)
    Q_PROPERTY(bool checked MEMBER checked FINAL)
    Q_PROPERTY(bool companion MEMBER companion FINAL)

 public:
    QString name{};
    QString description{};
    bool checked   = false;
    bool companion = false;

    bool operator==(const OptionalEntry&) const = default;
};

/// List model backing selectable optional add-ons so toggling a row updates in place without
/// resetting ListView scroll position or dropping keyboard focus.
class OptionalModel : public QAbstractListModel {
    Q_OBJECT

 public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        DescriptionRole,
        SelectedRole,
        CompanionRole,
    };

    explicit OptionalModel(QObject* parent = nullptr) : QAbstractListModel(parent) { }

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void clear();
    void setEntries(QList<OptionalEntry> entries);
    bool toggle(const QString& name);

    const QList<OptionalEntry>& entries() const { return m_entries; }

 private:
    QList<OptionalEntry> m_entries;
};

/// One operation on the system, most of them on packages: plan (lock-free libalpm), confirm, run.
///
/// Repository operations and the mirror ranking run through the pkexec helper; AUR installs are
/// delegated to paru, which runs as the user and elevates through the helper too.
/// Flatpak operations run the flatpak command as the user.
///
/// pacman is never interrupted once it runs. Only work done as the user (paru
/// builds, flatpak) can be stopped, the way Ctrl+C in a terminal stops it: SIGINT to its
/// own process group. The helper puts pacman in a session of its own, out of that reach.
class Transaction : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by Backend")
    Q_PROPERTY(State state READ state NOTIFY stateChanged FINAL)
    Q_PROPERTY(Kind kind READ kind NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString title READ title NOTIFY stateChanged FINAL)
    /// What will happen, shown before it is confirmed.
    Q_PROPERTY(QString summary READ summary NOTIFY planChanged FINAL)
    Q_PROPERTY(QString confirmLabel READ confirmLabel NOTIFY planChanged FINAL)
    Q_PROPERTY(QString conflictNotice READ conflictNotice NOTIFY planChanged FINAL)
    Q_PROPERTY(bool hasConflicts READ hasConflicts NOTIFY planChanged FINAL)
    Q_PROPERTY(bool destructiveConflict READ destructiveConflict NOTIFY planChanged FINAL)
    Q_PROPERTY(bool mixedPlan READ mixedPlan NOTIFY planChanged FINAL)
    Q_PROPERTY(QList<PlanEntry> plan READ plan NOTIFY planChanged FINAL)
    Q_PROPERTY(int planCount READ planCount NOTIFY planChanged FINAL)
    Q_PROPERTY(QString planError READ planError NOTIFY planChanged FINAL)
    Q_PROPERTY(QAbstractItemModel* optionals READ optionals CONSTANT FINAL)
    Q_PROPERTY(int optionalCount READ optionalCount NOTIFY optionalsChanged FINAL)
    Q_PROPERTY(int selectedOptionalCount READ selectedOptionalCount NOTIFY optionalsChanged FINAL)
    Q_PROPERTY(bool hasPrecheckedOptionals READ hasPrecheckedOptionals NOTIFY optionalsChanged FINAL)
    Q_PROPERTY(bool replanning READ replanning NOTIFY replanningChanged FINAL)
    Q_PROPERTY(QAbstractItemModel* log READ log CONSTANT FINAL)
    Q_PROPERTY(QString lastLine READ lastLine NOTIFY lastLineChanged FINAL)
    Q_PROPERTY(bool success READ success NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString failureReason READ failureReason NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool cancellable READ cancellable NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool isFlatpak READ isFlatpak NOTIFY stateChanged FINAL)

 public:
    enum State { Idle,
        Planning,
        Confirm,
        Running,
        Finished };
    Q_ENUM(State)
    enum Kind { Install,
        Remove,
        Upgrade,
        AurInstall,
        FlatpakInstall,
        FlatpakRemove,
        FlatpakUpdate,
        FlatpakSetup,
        RateMirrors };
    Q_ENUM(Kind)

    using Planner            = std::function<alpmdb::PlanResult(alpmdb::PlanOp, const QStringList&, const QString&, const QStringList&)>;
    using OptionalDiscoverer = std::function<QList<alpmdb::OptionalCandidate>(const QStringList&, const QStringList&, const QString&)>;

    explicit Transaction(QObject* parent = nullptr);
    ~Transaction() override;

    State state() const { return m_state; }
    Kind kind() const { return m_kind; }
    QString title() const;
    QString summary() const;
    QString confirmLabel() const;
    QString conflictNotice() const;
    bool hasConflicts() const { return !m_conflicts.isEmpty(); }
    bool destructiveConflict() const { return m_destructiveConflict; }
    bool mixedPlan() const;
    QList<PlanEntry> plan() const { return m_plan; }
    int planCount() const { return static_cast<int>(m_plan.size()); }
    QString planError() const { return m_planError; }
    QAbstractItemModel* optionals() { return &m_optionals; }
    int optionalCount() const { return static_cast<int>(m_optionals.entries().size()); }
    int selectedOptionalCount() const;
    bool hasPrecheckedOptionals() const;
    bool replanning() const { return m_replanning; }
    /// The output, one row per line ("display" role), capped to the last MAX_LOG_LINES.
    QAbstractItemModel* log() { return &m_log; }
    QString lastLine() const { return m_lastLine; }
    bool success() const { return m_success; }
    /// A plain explanation for well-known failures; empty when only the log can tell.
    QString failureReason() const { return m_failureReason; }
    /// A flatpak operation; it runs as the user and Flatpak asks for permission itself.
    bool isFlatpak() const;
    /// Only work done as the user can be stopped; pacman is never interrupted.
    bool cancellable() const { return m_state == Running && (m_kind == AurInstall || isFlatpak()); }

    /// Starts a new operation and computes what it would do. Ignored while one is active.
    Q_INVOKABLE void prepare(Kind kind, const QStringList& targets, const QString& syncedDbPath = {});
    /// Starts an install with optional curated companions pre-selected (`asDeps` marks targets `--asdeps`).
    void prepareInstall(const QStringList& targets, const QStringList& companions = {}, bool asDeps = false);
    /// Toggles an optional add-on during Confirm and re-plans live.
    Q_INVOKABLE void toggleOptional(const QString& name);
    /// Builds reviewed AUR checkouts. `directories` hold the PKGBUILDs of `names`;
    /// `workingDirectory` must be empty, paru also looks for PKGBUILDs below it.
    void prepareAur(const QStringList& names, const QStringList& directories, const QString& workingDirectory);
    /// Runs `flatpak` with `arguments`; `names` is what the dialog calls the operation.
    /// `cleanup` is a second run that follows a successful first one and may fail.
    void prepareFlatpak(Kind kind, const QStringList& names, const QStringList& arguments, const QStringList& cleanup = {});
    Q_INVOKABLE void confirm();
    /// Aborts planning/confirmation, or interrupts a cancellable running operation.
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void copyLog() const;
    /// Returns to Idle after the result has been shown.
    Q_INVOKABLE void dismiss();

#ifdef PI_TRANSACTION_TESTING
    void setPlanner(Planner planner) { m_planner = std::move(planner); }
    void setOptionalDiscoverer(OptionalDiscoverer discoverer) { m_discoverer = std::move(discoverer); }
#endif

    static constexpr qsizetype MAX_LOG_LINES = 5000;

 signals:
    void stateChanged();
    void planChanged();
    void optionalsChanged();
    void replanningChanged();
    void lastLineChanged();
    void finished(bool success);

 private:
    /// The root helper. An uninstalled build uses the one next to it.
    static QString helperPath();
    QStringList selectedOptionalNames() const;
    QStringList buildHelperArgs(bool replace) const;
    void setState(State state);
    void setReplanning(bool replanning);
    void begin(Kind kind, const QStringList& targets);
    void startInitialInstallPlanning();
    void startPlanning(const QString& dbPathOverride);
    void applyPlanResult(alpmdb::PlanResult result);
    void launch(const QString& program, const QStringList& args, const QString& workingDirectory,
        const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment());
    void interrupt();
    void appendLog(const QString& text);
    void onPlanFinished(alpmdb::PlanResult result);
    void onReplanFinished(alpmdb::PlanResult result);
    void onRunFinished(int exitCode, QProcess::ExitStatus status);
    void finish(bool success);
    bool usesHelper() const;

    Planner m_planner;
    OptionalDiscoverer m_discoverer;
    QPointer<QProcess> m_process;  ///< released, never destroyed, while it runs
    State m_state = Idle;
    Kind m_kind   = Install;
    QStringList m_targets;
    QStringList m_companions;
    QString m_syncedDbPath;
    QString m_program;
    QStringList m_args;
    QStringList m_cleanupArgs;  ///< a run of `m_program` after the main one, if not empty
    QString m_workingDirectory;
    QList<PlanEntry> m_plan;
    OptionalModel m_optionals;
    QList<alpmdb::ConflictPair> m_conflicts;
    QStringList m_addedOptionals;
    QStringList m_approvedRemovals;
    QString m_planError;
    qint64 m_downloadSize      = 0;
    bool m_installAsDeps       = false;
    bool m_destructiveConflict = false;
    bool m_approvedDestructive = false;
    bool m_replaceConfirmed    = false;
    bool m_midRunConflict      = false;
    bool m_replanning          = false;
    bool m_cleaning            = false;  ///< the cleanup run is the one that is running
    QStringListModel m_log;
    QStringList m_runLines;  ///< lines emitted by the currently active process run only
    QStringDecoder m_decoder{QStringDecoder::Utf8};
    QString m_partial;  ///< the line being written, before its '\n'
    QString m_lastLine;
    bool m_helperStarted = false;  ///< pkexec let the helper through: a 126 or 127 is then not a refusal
    QString m_failureReason;
    bool m_success                = false;
    bool m_quitOnLastWindowClosed = true;
    std::uint64_t m_generation    = 0;
};

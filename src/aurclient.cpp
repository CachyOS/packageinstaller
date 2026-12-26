// SPDX-License-Identifier: GPL-3.0-or-later
#include "aurclient.hpp"
#include "gitoutput.hpp"
#include "memory.hpp"
#include "packagelist.hpp"
#include "process.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrlQuery>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <array>
#include <memory>
#include <ranges>
#include <utility>

using namespace Qt::StringLiterals;

namespace {

/// Where recipes and package information come from unless the user sets another
/// AUR-compatible address in the settings.
constexpr auto AUR_HOST = "https://aur.archlinux.org"_L1;
/// Names per info request, which keeps the address well below the limit of the AUR.
constexpr qsizetype INFO_BATCH = 100;
/// Packages a dependency plan may grow to before it is given up.
constexpr qsizetype MAX_PLAN = 60;
/// how long a checkout may be shown again for another package of the same recipe
constexpr qint64 REUSE_SECONDS = 30 * 60;
/// What a git command may print here: the version lines of a thousand versions of a recipe.
constexpr qsizetype MAX_GIT_OUTPUT = 4 * 1024 * 1024;
/// Changes larger than this are not shown: nobody reads them, and one text view would crawl.
constexpr qsizetype MAX_CHANGES = 64 * 1024;
/// Versions of a recipe that are looked through for the installed one.
constexpr int MAX_VERSIONS = 1000;
/// The commit last accepted after review, and its version, per package base.
constexpr auto REVIEWED_KEY = "aur/reviewed/%1"_L1;
/// What pkgscan::followSource() remembers about the source of a build, per package name.
constexpr auto SOURCE_KEY = "aur/source/%1"_L1;
/// How long the commit of a source is taken as current; every reload checks for updates.
constexpr qint64 REMOTE_SECONDS = 10 * 60;
/// Sources asked at the same time.
constexpr int PARALLEL_SOURCES = 4;
/// How long one source may take to answer.
constexpr int REMOTE_TIMEOUT = 30000;

/// A full commit id, as git prints it.
bool isObjectName(const QString& text) {
    static const QRegularExpression hash(u"^[0-9a-f]{40,64}$"_s);
    return hash.match(text).hasMatch();
}

/// Packages that build the newest source code: the version they install is never in their history.
bool buildsNewestSource(QStringView pkgbase) {
    return std::ranges::any_of(std::array{"-git"_L1, "-svn"_L1, "-hg"_L1, "-bzr"_L1, "-fossil"_L1, "-darcs"_L1},
        [&](QLatin1StringView suffix) { return pkgbase.endsWith(suffix); });
}

/// Said when the history of a checkout cannot be read; the page shows the full files instead.
QString unreadableHistory() {
    return AurClient::tr("The changes since the installed version could not be read from the history of this package. Read the full files below.");
}

/// Commit a checkout is at, read from the repository itself.
QString headCommit(const QString& directory) {
    const auto read = [&](const QString& name) {
        QFile file(directory + u"/.git/"_s + name);
        return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.read(256)).trimmed() : QString();
    };
    auto head = read(u"HEAD"_s);
    static const QRegularExpression reference(u"^ref: (refs/heads/[A-Za-z0-9._-]+)$"_s);
    if (const auto match = reference.match(head); match.hasMatch()) {
        head = read(match.captured(1));
    }
    return isObjectName(head) ? head : QString();
}

struct TreeDigests {
    QByteArray digest;  ///< names, link targets and contents
    QByteArray stamp;   ///< names, link targets, sizes and modification times
};

/// Digests over every file of a checkout, without ".git". The commit alone does not show
/// whether a file was edited after the review. Without `contents` only the cheap stamp is
/// computed. Both are empty when the tree has grown beyond what a fresh clone holds, as after a build.
TreeDigests treeDigests(const QString& directory, bool contents) {
    constexpr qint64 MAX_BYTES = 16 * 1024 * 1024;
    constexpr qsizetype MAX_ENTRIES = 2000;

    QStringList paths;
    const QDir root(directory);
    for (const auto& entry : QDirListing(directory, QDirListing::IteratorFlag::Recursive | QDirListing::IteratorFlag::IncludeHidden)) {
        const auto relative = root.relativeFilePath(entry.filePath());
        if (relative == ".git"_L1 || relative.startsWith(".git/"_L1)) {
            continue;
        }
        paths << relative;
        if (paths.size() > MAX_ENTRIES) {
            return {};
        }
    }
    paths.sort();

    QCryptographicHash digest(QCryptographicHash::Sha256);
    QCryptographicHash stamp(QCryptographicHash::Sha256);
    const auto add = [&](QByteArrayView data) {
        digest.addData(data);
        stamp.addData(data);
    };
    qint64 total = 0;
    for (const auto& relative : std::as_const(paths)) {
        const QFileInfo info(root.filePath(relative));
        add(relative.toUtf8());
        add(QByteArrayView("\0", 1));
        if (info.isSymLink()) {
            add("link:");
            add(info.symLinkTarget().toUtf8());
        } else if (info.isDir()) {
            add("dir");
        } else if (total += info.size(); total > MAX_BYTES) {
            return {};
        } else {
            stamp.addData(QByteArray::number(info.size()) + ':' + QByteArray::number(info.lastModified().toMSecsSinceEpoch()));
            if (QFile file(info.filePath()); contents && (!file.open(QIODevice::ReadOnly) || !digest.addData(&file))) {
                return {};
            }
        }
        add(QByteArrayView("\0", 1));
    }
    return {contents ? digest.result() : QByteArray(), stamp.result()};
}

/// "foo>=1.2" -> "foo"
QString dependName(QString depend) {
    static const QRegularExpression constraint(u"[<>=].*$"_s);
    return depend.remove(constraint);
}

QNetworkRequest request(const QUrl& url) {
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, u"cachyos-pi/" PI_VERSION ""_s);
    req.setTransferTimeout(20000);
    return req;
}

QUrl infoUrl(const QString& address, const QStringList& names) {
    QUrl url(address + "/rpc/v5/info"_L1);
    QUrlQuery query;
    for (const auto& name : names) {
        query.addQueryItem(u"arg[]"_s, QString::fromLatin1(QUrl::toPercentEncoding(name)));
    }
    url.setQuery(query);
    return url;
}

}  // namespace

AurClient::AurClient(const PackageList* packages, QObject* parent) : QObject(parent), m_packages(packages), m_address(AUR_HOST) {
    // Checkouts only live as long as the window they were reviewed in. Each window has a
    // directory of its own and holds a lock for it, so that a second window does not delete
    // what the first one is building; whatever no running window holds is left over.
    const auto base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + u"/aur"_s;
    QDir().mkpath(base);
    for (const auto& entry : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const auto path = base + u'/' + entry;
        QLockFile lock(path + u".lock"_s);
        lock.setStaleLockTime(0);  // only a lock whose process is gone counts as stale
        if (lock.tryLock(0)) {
            QDir(path).removeRecursively();
            lock.unlock();
        }
    }
    m_cacheRoot = base + u'/' + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_cacheLock = std::make_unique<QLockFile>(m_cacheRoot + u".lock"_s);
    m_cacheLock->setStaleLockTime(0);
    m_cacheLock->tryLock(0);
    QDir().mkpath(m_cacheRoot);
}

AurClient::~AurClient() {
    if (!m_keepCheckouts) {
        QDir(m_cacheRoot).removeRecursively();
    }
}

bool AurClient::intact(const Checkout& checkout, bool verifyContents) {
    const auto& expected = verifyContents ? checkout.digest : checkout.stamp;
    if (checkout.commit.isEmpty() || expected.isEmpty() || headCommit(checkout.directory) != checkout.commit) {
        return false;
    }
    const auto tree = treeDigests(checkout.directory, verifyContents);
    return (verifyContents ? tree.digest : tree.stamp) == expected;
}

void AurClient::setError(const QString& error) {
    if (m_error != error) {
        m_error = error;
        emit errorChanged();
    }
}

QString AurClient::pageUrl(const QString& name) const {
    return m_address + "/packages/"_L1 + QString::fromLatin1(QUrl::toPercentEncoding(name));
}

void AurClient::setAddress(const QString& address) {
    if (m_address == address) {
        return;
    }
    m_address = address;
    emit addressChanged();
    // Nothing learned from the previous address may be reused: a recipe, a review or
    // a version of one service says nothing about another. The generations move on so
    // that answers that are still on their way in are dropped as well.
    m_checkouts.clear();
    m_pkgbaseOf.clear();
    m_accepted.clear();
    m_sources.clear();
    m_remoteCommits.clear();
    m_behindSource.clear();
    ++m_detailsGeneration;
    m_details = {};
    m_pkgbuild.clear();
    m_revision.clear();
    m_files.clear();
    m_findings.clear();
    m_analysis = {};
    m_unreadable.clear();
    m_lookAlike.clear();
    setChanges({}, {});
    emit detailsChanged();
    emit pkgbuildChanged();
    emit filesChanged();
    emit findingsChanged();
    // empty requests drop the results and the plan, and end what is still running
    search({});
    resolve({});
    clearUpdates();
}

QString AurClient::installedAurVersion(const QString& name) const {
    // a package of that name from a repository is not this one
    const auto* local = m_packages->find(name);
    return local != nullptr && local->installed() && local->foreign() ? local->installedVersion : QString();
}

void AurClient::applyLocal(AurPackage& package) const {
    const auto* local        = m_packages->find(package.name);
    // a package of that name from a repository is not this one
    package.installed        = local != nullptr && local->installed() && local->foreign();
    package.installedVersion = package.installed ? local->installedVersion : QString();
    const bool newer         = package.installed && alpmdb::vercmp(package.installedVersion, package.version) < 0;
    // found by checkSources() for this very build: a rebuild ends it
    const auto behind        = m_behindSource.constFind(package.name);
    package.newSource        = package.installed && !newer && behind != m_behindSource.cend()
        && behind->version == package.installedVersion && behind->installDate == local->installDate;
    package.upgradable       = newer || package.newSource;
    package.heldBack         = package.installed && local->ignored;
    package.inRepos          = local != nullptr && !local->foreign();
}

AurPackage AurClient::fromJson(const QJsonObject& object) const {
    AurPackage package{
        .name           = object.value("Name"_L1).toString(),
        .pkgbase        = object.value("PackageBase"_L1).toString(),
        .version        = object.value("Version"_L1).toString(),
        .description    = object.value("Description"_L1).toString(),
        .url            = object.value("URL"_L1).toString(),
        .maintainer     = object.value("Maintainer"_L1).toString(),
        .submitter      = object.value("Submitter"_L1).toString(),
        .firstSubmitted = object.value("FirstSubmitted"_L1).toInteger(),
        .votes          = object.value("NumVotes"_L1).toInt(),
        .popularity     = object.value("Popularity"_L1).toDouble(),
        .outOfDate      = !object.value("OutOfDate"_L1).isNull(),
        .lastModified   = object.value("LastModified"_L1).toInteger(),
        .licenses       = object.value("License"_L1).toVariant().toStringList(),
        .depends        = object.value("Depends"_L1).toVariant().toStringList(),
        .makeDepends    = object.value("MakeDepends"_L1).toVariant().toStringList(),
        .checkDepends   = object.value("CheckDepends"_L1).toVariant().toStringList(),
    };
    applyLocal(package);
    return package;
}

void AurClient::fetchInfo(const QStringList& names, std::function<void(QList<AurPackage>, bool)> done) {
    struct Lookup {
        qsizetype pending = 0;
        bool failed       = false;
        QList<AurPackage> found;
    };
    const auto lookup = std::make_shared<Lookup>();
    lookup->pending   = (names.size() + INFO_BATCH - 1) / INFO_BATCH;
    if (lookup->pending == 0) {
        done({}, false);
        return;
    }
    for (qsizetype first = 0; first < names.size(); first += INFO_BATCH) {
        auto* reply = m_network.get(request(infoUrl(m_address, names.mid(first, INFO_BATCH))));
        connect(reply, &QNetworkReply::finished, this, [this, reply, lookup, done] {
            reply->deleteLater();
            // a captive portal or an error page can answer with status 200 as well
            const auto json    = QJsonDocument::fromJson(reply->readAll()).object();
            const auto results = json.value("results"_L1);
            lookup->failed     = lookup->failed || reply->error() != QNetworkReply::NoError
                || json.value("type"_L1).toString() != "multiinfo"_L1 || !results.isArray();
            for (const auto& item : results.toArray()) {
                lookup->found << fromJson(item.toObject());
            }
            if (--lookup->pending == 0) {
                done(std::move(lookup->found), lookup->failed);
            }
        });
    }
}

void AurClient::git(const QStringList& arguments, std::function<void(bool)> done) {
    gitRead(arguments, MAX_GIT_OUTPUT, [done = std::move(done)](const GitOutput& output) { done(output.has_value()); });
}

void AurClient::gitRead(const QStringList& arguments, qsizetype maxSize, std::function<void(GitOutput)> done, int timeout) {
    static const auto environment = [] {
        auto env = plainEnvironment();
        for (const auto& [key, value] : std::to_array<std::pair<QString, QString>>({{u"GIT_CONFIG_NOSYSTEM"_s, u"1"_s},
                 {u"GIT_CONFIG_GLOBAL"_s, u"/dev/null"_s}, {u"GIT_TERMINAL_PROMPT"_s, u"0"_s},
                 {u"GIT_HTTP_LOW_SPEED_LIMIT"_s, u"1000"_s}, {u"GIT_HTTP_LOW_SPEED_TIME"_s, u"30"_s}})) {
            env.insert(key, value);
        }
        // a source that is gone or private answers with a request for a password, which the
        // desktop's askpass program would show in a window at every check
        env.remove(u"GIT_ASKPASS"_s);
        env.remove(u"SSH_ASKPASS"_s);
        return env;
    }();
    // the .gitattributes of a package must not hide its changes, for example as binary
    readOutput(this, u"git"_s,
        QStringList{u"-c"_s, u"core.hooksPath=/dev/null"_s, u"-c"_s, u"core.quotePath=false"_s, u"--attr-source=%1"_s.arg(git::EMPTY_TREE)}
            + arguments,
        environment, maxSize, std::move(done), timeout);
}

void AurClient::search(const QString& query) {
    const auto term       = query.trimmed();
    const int generation  = ++m_generation;
    const bool wasSearching = std::exchange(m_searching, term.size() >= 2);
    setError({});
    if (wasSearching != m_searching) {
        emit searchingChanged();
    }
    if (!m_searching) {
        m_results.clear();
        emit resultsChanged();
        return;
    }

    QUrl url(m_address + "/rpc/v5/search/"_L1 + QString::fromLatin1(QUrl::toPercentEncoding(term)));
    url.setQuery(u"by=name-desc"_s);
    auto* reply = m_network.get(request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, term = term.toLower()] {
        reply->deleteLater();
        if (generation != m_generation) {
            return;  // superseded by a newer search
        }
        m_searching = false;
        emit searchingChanged();

        const auto json = QJsonDocument::fromJson(reply->readAll()).object();
        QList<AurPackage> packages;
        if (reply->error() != QNetworkReply::NoError && json.isEmpty()) {
            setError(tr("Could not reach the AUR: %1").arg(reply->errorString()));
        } else if (json.value("type"_L1).toString() == "error"_L1) {
            setError(json.value("error"_L1).toString());
        } else {
            for (const auto& item : json.value("results"_L1).toArray()) {
                packages << fromJson(item.toObject());
            }
            std::ranges::sort(packages, std::ranges::greater{}, &AurPackage::popularity);
            // the package that is called what was typed comes first
            std::ranges::stable_partition(packages, [&term](const AurPackage& package) { return package.name == term; });
        }
        m_results = std::move(packages);
        emit resultsChanged();
    });
}

void AurClient::loadDetails(const QString& name, const QString& pkgbase, bool upgradable) {
    const int generation = ++m_detailsGeneration;
    m_details = {};
    m_pkgbuild.clear();
    m_revision.clear();
    m_files.clear();
    m_findings.clear();
    m_analysis = {};
    m_unreadable.clear();
    m_lookAlike.clear();
    setChanges({}, {});
    emit detailsChanged();
    emit pkgbuildChanged();
    emit filesChanged();
    emit findingsChanged();

    const auto finishOne = [this] {
        --m_pending;
        emit loadingDetailsChanged();
    };
    m_pending += 2;
    emit loadingDetailsChanged();

    fetchInfo({name}, [this, generation, finishOne](const QList<AurPackage>& found, bool) {
        finishOne();
        if (generation != m_detailsGeneration || found.isEmpty()) {
            return;
        }
        m_details = found.first();
        emit detailsChanged();
        m_lookAlike = pkgscan::similarName(m_details.name, m_repoNames);
        rescan();
    });

    // A fresh clone per review: everything shown comes from this one commit, and this
    // directory is what gets built. Cloning runs none of the code in the repository.
    if (!pkgscan::validPkgbase(pkgbase)) {
        finishOne();
        return;
    }
    m_pkgbaseOf.insert(name, pkgbase);

    // Packages built from one recipe share one checkout. When another of them was accepted
    // a moment ago, show that same checkout: a new clone would invalidate the acceptance,
    // and the two could then never be built together.
    const auto installed = changesBase(name, upgradable);
    const auto existing  = m_checkouts.value(pkgbase);
    const bool sibling  = std::ranges::any_of(m_accepted.asKeyValueRange(), [&](const auto& entry) {
        const auto& [other, commit] = entry;
        return other != name && m_pkgbaseOf.value(other) == pkgbase && commit == existing.commit;
    });
    if (sibling && (installed.isEmpty() || existing.history) && existing.cloned.secsTo(QDateTime::currentDateTimeUtc()) < REUSE_SECONDS
        && intact(existing)) {
        m_revision = existing.commit;
        readCheckout(existing.directory);
        loadChanges(existing.directory, pkgbase, installed, generation);
        finishOne();
        return;
    }
    m_checkouts.remove(pkgbase);
    m_accepted.removeIf([&](const auto& entry) { return m_pkgbaseOf.value(entry.key()) == pkgbase; });

    const auto directory = u"%1/%2/%3"_s.arg(m_cacheRoot).arg(++m_cloneCount).arg(pkgbase);
    QDir().mkpath(QFileInfo(directory).path());

    const auto fail = [directory, finishOne] {
        QDir(directory).removeRecursively();
        finishOne();
    };
    QStringList clone{u"clone"_s, u"--quiet"_s, u"--no-tags"_s};
    if (installed.isEmpty()) {
        clone << u"--depth=1"_s;
    }
    git(clone + QStringList{u"--"_s, u"%1/%2.git"_s.arg(m_address, pkgbase), directory},
        [this, installed, pkgbase, directory, generation, finishOne, fail](bool cloned) {
            if (!cloned || generation != m_detailsGeneration) {
                fail();
                return;
            }
            // nothing may move the checkout to another commit between the last check and the build
            git({u"-C"_s, directory, u"remote"_s, u"remove"_s, u"origin"_s}, [this, installed, pkgbase, directory, generation, finishOne, fail](bool detached) {
                const auto commit = headCommit(directory);
                auto tree         = treeDigests(directory, true);
                if (!detached || generation != m_detailsGeneration || commit.isEmpty() || tree.digest.isEmpty()) {
                    fail();
                    return;
                }
                const auto version = pkgscan::srcinfoVersion(pkgscan::readText(directory + u"/.SRCINFO"_s).value_or(QString()));
                m_checkouts.insert(pkgbase, {directory, commit, std::move(tree.digest), std::move(tree.stamp), QDateTime::currentDateTimeUtc(),
                                                version, !installed.isEmpty()});
                m_revision = commit;
                readCheckout(directory);
                loadChanges(directory, pkgbase, installed, generation);
                finishOne();
            });
        });
}

void AurClient::setChanges(git::Diff changes, const QString& note) {
    m_changes        = std::move(changes);
    m_changesNote    = note;
    emit changesChanged();
}

QString AurClient::changesBase(const QString& name, bool upgradable) const {
    // for an update, the history holds the version that is installed: the changes start there
    return upgradable && !buildsNewestSource(m_pkgbaseOf.value(name)) ? installedAurVersion(name) : QString();
}

void AurClient::loadChanges(const QString& directory, const QString& pkgbase, const QString& installed, int generation) {
    if (installed.isEmpty()) {
        return;
    }
    ++m_pending;
    emit loadingDetailsChanged();
    // what is found only counts while the same package is shown
    const auto done = [this, generation, installed](std::expected<git::Diff, QString> changes) {
        if (generation == m_detailsGeneration) {
            if (!changes) {
                setChanges({}, changes.error());
            } else if (changes->text.isEmpty()) {
                setChanges({}, tr("The recipe of this package has not changed since version %1.").arg(installed));
            } else {
                setChanges(*std::move(changes), {});
            }
        }
        --m_pending;
        emit loadingDetailsChanged();
    };
    findCommit(directory, pkgbase, installed, [this, directory, done](const std::expected<QString, QString>& commit) {
        if (commit) {
            diffSince(directory, *commit, done);
        } else {
            done(std::unexpected(commit.error()));
        }
    });
}

void AurClient::findCommit(const QString& directory, const QString& pkgbase, const QString& version,
    std::function<void(std::expected<QString, QString>)> done) {
    const auto search = [this, directory, version, done] { searchCommit(directory, version, done); };
    // best: the commit that was reviewed before the installed version was built
    const auto reviewed = QSettings().value(REVIEWED_KEY.arg(pkgbase)).toStringList();
    if (reviewed.size() != 2 || !isObjectName(reviewed.at(0)) || alpmdb::vercmp(reviewed.at(1), version) != 0) {
        search();
        return;
    }
    const auto& commit = reviewed.at(0);
    gitRead({u"-C"_s, directory, u"cat-file"_s, u"-t"_s, commit}, MAX_GIT_OUTPUT, [commit, done, search](const GitOutput& type) {
        if (type && type->trimmed() == "commit") {
            done(commit);
        } else {
            search();
        }
    });
}

void AurClient::searchCommit(const QString& directory, const QString& version, std::function<void(std::expected<QString, QString>)> done) {
    // the commits that changed the .SRCINFO, newest first
    gitRead({u"-C"_s, directory, u"rev-list"_s, u"--max-count=%1"_s.arg(MAX_VERSIONS), u"HEAD"_s, u"--"_s, u".SRCINFO"_s}, MAX_GIT_OUTPUT,
        [this, directory, version, done](const GitOutput& list) {
            const auto commits = list ? QString::fromLatin1(*list).split(u'\n', Qt::SkipEmptyParts) : QStringList{};
            if (commits.isEmpty()) {
                done(std::unexpected(unreadableHistory()));
                return;
            }
            // only the lines that make up the version, and where the packages start
            gitRead(QStringList{u"-C"_s, directory, u"grep"_s, u"--text"_s, u"--extended-regexp"_s,
                        u"^[[:space:]]*(pkgname|pkgver|pkgrel|epoch) = "_s}
                    + commits + QStringList{u"--"_s, u".SRCINFO"_s},
                MAX_GIT_OUTPUT, [version, done](const GitOutput& output) {
                    if (!output) {
                        done(std::unexpected(unreadableHistory()));
                        return;
                    }
                    // The oldest commit with that version. A maintainer can name an old version
                    // again later; starting there could leave out what was added in between.
                    const auto matches = git::grepByCommit(QString::fromUtf8(*output));
                    const auto found   = std::ranges::find_last_if(matches, [&](const git::GrepMatch& match) {
                        const auto own = pkgscan::srcinfoVersion(match.lines);
                        return !own.isEmpty() && alpmdb::vercmp(own, version) == 0;
                    });
                    if (found.empty()) {
                        done(std::unexpected(tr("The installed version %1 is not in the history of this package, so the changes since cannot be shown. "
                                                "This is usual for packages that build the newest source code, whose names end in “-git”. Read the full files below.")
                                                 .arg(version)));
                        return;
                    }
                    done(found.front().commit);
                });
        });
}

void AurClient::diffSince(const QString& directory, const QString& commit, std::function<void(std::expected<git::Diff, QString>)> done) {
    gitRead({u"-C"_s, directory, u"diff"_s, u"--no-color"_s, u"--no-ext-diff"_s, u"--no-textconv"_s, u"--no-renames"_s, u"--unified=3"_s, commit,
                u"HEAD"_s, u"--"_s, u"."_s, u":(exclude).SRCINFO"_s},
        MAX_CHANGES, [done](const GitOutput& diff) {
            if (diff) {
                done(git::readableDiff(QString::fromUtf8(*diff)));
            } else if (diff.error() == OutputFailure::TooLarge) {
                done(std::unexpected(tr("The changes since the installed version are too large to show here. Read the full files below.")));
            } else {
                done(std::unexpected(unreadableHistory()));
            }
        });
}

void AurClient::readCheckout(const QString& directory) {
    auto pkgbuild = pkgscan::readText(directory + u"/PKGBUILD"_s);
    if (!pkgbuild) {
        m_pkgbuild.clear();
        m_revision.clear();
        emit pkgbuildChanged();
        return;
    }
    m_pkgbuild = *std::move(pkgbuild);
    // makepkg runs the PKGBUILD, but the AUR web page shows the sources from .SRCINFO
    m_analysis = pkgscan::scanPkgbuild(m_pkgbuild, pkgscan::readText(directory + u"/.SRCINFO"_s).value_or(QString()));
    auto local   = pkgscan::collectFiles(QDir(directory), m_analysis);
    m_unreadable = std::move(local.unreadable);
    m_files      = std::move(local.files);
    emit pkgbuildChanged();
    emit filesChanged();
    rescan();
}

void AurClient::resolve(const QStringList& names) {
    const int generation = ++m_planGeneration;
    m_plan.clear();
    m_problems.clear();
    m_planInfo.clear();
    m_needs.clear();
    m_unresolved.clear();
    m_planTargets = names;
    m_resolving   = !names.isEmpty();
    emit planChanged();
    if (m_resolving) {
        resolveNext(names, {}, generation);
    }
}

void AurClient::resolveNext(const QStringList& wanted, const QHash<QString, QStringList>& wantedBy, int generation) {
    fetchInfo(wanted, [this, wanted, wantedBy, generation](const QList<AurPackage>& found, bool failed) {
        if (generation != m_planGeneration) {
            return;
        }
        if (failed) {
            m_problems << tr("The AUR could not be asked about dependencies, so nothing can be built right now.");
            // nothing is known about these packages, which blocks them in blockedReason()
            m_planInfo.clear();
            finishResolve();
            return;
        }
        QHash<QString, QStringList> dependsOf;
        QSet<QString> all;
        for (const auto& package : found) {
            m_planInfo.insert(package.name, package);
            m_pkgbaseOf.insert(package.name, package.pkgbase);
            auto& depends = dependsOf[package.name];
            depends << package.depends << package.makeDepends << package.checkDepends;
            all.unite(QSet<QString>(depends.cbegin(), depends.cend()));
        }
        // asked for, but not a package in the AUR
        for (const auto& name : wanted) {
            if (!m_planInfo.contains(name)) {
                for (const auto& package : wantedBy.value(name, {name})) {
                    m_unresolved[package] << name;
                }
            }
        }

        QtConcurrent::run(alpmdb::unsatisfied, all.values()).then(this, [this, dependsOf, generation](const QStringList& result) {
            releaseFreedMemory();  // the databases read for the check
            if (generation != m_planGeneration) {
                return;
            }
            const QSet<QString> missing(result.cbegin(), result.cend());
            QHash<QString, QStringList> next;
            for (const auto& [package, depends] : dependsOf.asKeyValueRange()) {
                for (const auto& depend : depends) {
                    const auto name = dependName(depend);
                    if (!missing.contains(depend) || name == package) {
                        continue;
                    }
                    if (auto& needs = m_needs[package]; !needs.contains(name)) {
                        needs << name;
                    }
                    if (!m_planInfo.contains(name) && !next[name].contains(package)) {
                        next[name] << package;
                    }
                }
            }
            if (next.isEmpty()) {
                finishResolve();
            } else if (m_planInfo.size() + next.size() > MAX_PLAN) {
                m_problems << tr("These packages need more than %1 other AUR packages, which is too many to review here.").arg(MAX_PLAN);
                m_planInfo.clear();
                finishResolve();
            } else {
                resolveNext(next.keys(), next, generation);
            }
        });
    });
}

void AurClient::finishResolve() {
    m_resolving = false;
    auto names  = m_planInfo.keys();
    names.sort();
    for (const auto& name : std::as_const(names)) {
        if (m_planTargets.contains(name)) {
            continue;
        }
        auto package = m_planInfo.value(name);
        for (const auto& [other, needs] : m_needs.asKeyValueRange()) {
            if (needs.contains(name)) {
                package.neededBy << other;
            }
        }
        package.neededBy.sort();
        m_plan << std::move(package);
    }
    auto packages = m_unresolved.keys();
    packages.sort();
    for (const auto& package : std::as_const(packages)) {
        const auto& depends = m_unresolved[package];
        m_problems << (depends == QStringList{package}
                ? tr("%1 is not a package in the AUR.").arg(package)
                : tr("%1 needs %2, which is neither in the repositories nor a package in the AUR.").arg(package, depends.join(", "_L1)));
    }
    emit planChanged();
}

void AurClient::accept(const QString& name) {
    const auto pkgbase  = m_pkgbaseOf.value(name);
    const auto checkout = m_checkouts.value(pkgbase);
    // only what is on screen right now can have been read
    if (m_pending == 0 && !checkout.commit.isEmpty() && checkout.commit == m_revision && !m_pkgbuild.isEmpty()
        && m_details.pkgbase == pkgbase) {
        m_accepted.insert(name, checkout.commit);
    }
}

QString AurClient::blockedReason(const QStringList& names, bool verifyContents) const {
    if (m_resolving) {
        return tr("The dependencies are still being worked out.");
    }
    for (const auto& name : names) {
        if (!m_planInfo.contains(name)) {
            return m_problems.isEmpty() ? tr("The dependencies of %1 are not known.").arg(name) : m_problems.first();
        }
        if (const auto unresolved = m_unresolved.constFind(name); unresolved != m_unresolved.cend()) {
            return tr("%1 needs %2, which is neither in the repositories nor a package in the AUR.").arg(name, unresolved->join(", "_L1));
        }
        // every AUR package it needs, directly or not, has to be part of the build
        QStringList open = m_needs.value(name);
        QSet<QString> seen;
        while (!open.isEmpty()) {
            const auto depend = open.takeLast();
            if (seen.contains(depend)) {
                continue;
            }
            seen << depend;
            if (!names.contains(depend)) {
                return tr("%1 needs the AUR package %2, which was not reviewed and accepted.").arg(name, depend);
            }
            open += m_needs.value(depend);
        }
        const auto checkout = m_checkouts.value(m_pkgbaseOf.value(name));
        // the commit and every file have to be what was on screen during the review
        if (checkout.commit != m_accepted.value(name) || !intact(checkout, verifyContents)) {
            return tr("%1 has to be reviewed again.").arg(name);
        }
    }
    return {};
}

std::expected<QStringList, QString> AurClient::buildDirectories(const QStringList& names) const {
    if (auto reason = blockedReason(names, true); !reason.isEmpty()) {
        return std::unexpected(std::move(reason));
    }
    QStringList directories;
    for (const auto& name : names) {
        directories << m_checkouts.value(m_pkgbaseOf.value(name)).directory;
    }
    directories.removeDuplicates();
    return directories;
}

QString AurClient::buildWorkingDirectory() const {
    const auto directory = m_cacheRoot + u"/empty"_s;
    QDir(directory).removeRecursively();
    QDir().mkpath(directory);
    return directory;
}

void AurClient::rescan() {
    auto findings = m_analysis.findings;
    for (const auto& file : std::as_const(m_files)) {
        findings += pkgscan::scanScript(file.text, file.name);
    }
    for (const auto& name : std::as_const(m_unreadable)) {
        findings << pkgscan::Finding{u"unreadable-file"_s, pkgscan::Severity::Warning, {}, 0,
            tr("“%1” could not be checked").arg(name),
            tr("This file is part of the package and may run on your machine, but it could not be loaded for review."), {}};
    }
    // the search result lacks the submission details, wait for the full record
    if (m_details.firstSubmitted > 0) {
        findings += pkgscan::scanMetadata({m_details.name, m_details.maintainer, m_details.submitter, m_details.votes,
                                              m_details.popularity, m_details.firstSubmitted, m_details.lastModified},
            QDateTime::currentDateTimeUtc());
    }
    if (!m_lookAlike.isEmpty()) {
        findings << pkgscan::Finding{u"look-alike"_s, pkgscan::Severity::Warning, {}, 0,
            tr("The name is almost the same as “%1”").arg(m_lookAlike),
            tr("“%1” is a package in the repositories. Make sure that this is not an imitation with a misspelled name.").arg(m_lookAlike), {}};
    }
    pkgscan::sort(findings);
    m_findings = std::move(findings);
    emit findingsChanged();
}

void AurClient::checkUpdates() {
    // held back packages are listed as well, only not counted as updates
    const auto names = m_packages->packages()
        | std::views::filter([](const Package& package) { return package.foreign() && package.installed(); })
        | std::views::transform(&Package::name) | std::ranges::to<QStringList>();

    const int generation = ++m_updatesGeneration;
    if (names.isEmpty()) {
        setInstalled({});
        return;
    }
    if (m_updateChecks++ == 0) {
        emit checkingUpdatesChanged();
    }
    fetchInfo(names, [this, generation](QList<AurPackage> found, bool failed) {
        // a check that could not reach the AUR keeps the previous list
        if (generation == m_updatesGeneration && !failed) {
            setInstalled(std::move(found));
            checkSources(m_installed, generation);
        }
        if (--m_updateChecks == 0) {
            emit checkingUpdatesChanged();
        }
    });
}

struct AurClient::SourceCheck {
    int generation = 0;
    QStringList queue;                      ///< package bases still to ask
    QHash<QString, qint64> lastModified;    ///< by package base
    QHash<QString, QStringList> names;      ///< package base -> its installed packages
    QHash<QString, bool> behind;            ///< package name -> verdict, for those that could be asked
    int running = 0;
};

void AurClient::checkSources(const QList<AurPackage>& installed, int generation) {
    auto check        = std::make_shared<SourceCheck>();
    check->generation = generation;
    for (const auto& package : installed) {
        // a newer version in the AUR is an update already
        if (!buildsNewestSource(package.pkgbase) || !pkgscan::validPkgbase(package.pkgbase)
            || alpmdb::vercmp(package.installedVersion, package.version) < 0) {
            continue;
        }
        if (!check->names.contains(package.pkgbase)) {
            check->queue << package.pkgbase;
        }
        check->names[package.pkgbase] << package.name;
        check->lastModified.insert(package.pkgbase, package.lastModified);
    }
    if (check->queue.isEmpty()) {
        return;
    }
    if (m_updateChecks++ == 0) {
        emit checkingUpdatesChanged();
    }
    checkNextSource(check);
}

void AurClient::checkNextSource(const std::shared_ptr<SourceCheck>& check) {
    // a newer check, or the AUR turned off: what is still running only finishes
    if (check->generation != m_updatesGeneration) {
        check->queue.clear();
    }
    if (check->queue.isEmpty() && check->running == 0) {
        finishSources(check);
        return;
    }
    while (!check->queue.isEmpty() && check->running < PARALLEL_SOURCES) {
        const auto pkgbase = check->queue.takeFirst();
        ++check->running;
        const auto finishOne = [this, check] {
            --check->running;
            checkNextSource(check);
        };
        fetchSource(pkgbase, check->lastModified.value(pkgbase),
            [this, check, pkgbase, finishOne](const std::optional<pkgscan::GitSource>& source, bool failed) {
                if (check->generation != m_updatesGeneration) {
                    finishOne();
                    return;
                }
                if (!source) {
                    // nothing to follow; a failure keeps what was found before
                    if (!failed) {
                        for (const auto& name : check->names.value(pkgbase)) {
                            check->behind.insert(name, false);
                        }
                    }
                    finishOne();
                    return;
                }
                // a commit asked before the newest of them was installed may be older than that build
                qint64 built = 0;
                for (const auto& name : check->names.value(pkgbase)) {
                    if (const auto* local = m_packages->find(name); local != nullptr) {
                        built = std::max(built, local->installDate);
                    }
                }
                fetchRemoteCommit(*source, built, [this, check, pkgbase, finishOne](const QString& commit) {
                    if (check->generation == m_updatesGeneration && !commit.isEmpty()) {
                        for (const auto& name : check->names.value(pkgbase)) {
                            check->behind.insert(name, behindSource(name, commit));
                        }
                    }
                    finishOne();
                });
            });
    }
}

void AurClient::finishSources(const std::shared_ptr<SourceCheck>& check) {
    if (check->generation == m_updatesGeneration) {
        for (const auto& [name, behind] : check->behind.asKeyValueRange()) {
            if (behind) {
                if (const auto* local = m_packages->find(name); local != nullptr && local->installed() && local->foreign()) {
                    m_behindSource.insert(name, {local->installedVersion, local->installDate});
                }
            } else {
                m_behindSource.remove(name);
            }
        }
        setInstalled(m_installed);
    }
    if (--m_updateChecks == 0) {
        emit checkingUpdatesChanged();
    }
}

void AurClient::fetchSource(const QString& pkgbase, qint64 lastModified,
    std::function<void(std::optional<pkgscan::GitSource>, bool)> done) {
    if (const auto known = m_sources.constFind(pkgbase); known != m_sources.cend() && known->lastModified == lastModified) {
        done(known->source, false);
        return;
    }
    QUrl url(m_address + "/cgit/aur.git/plain/.SRCINFO"_L1);
    // encoded, as a "+" in a query stands for a space
    url.setQuery(u"h="_s + QString::fromLatin1(QUrl::toPercentEncoding(pkgbase)));
    auto* reply = m_network.get(request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, pkgbase, lastModified, done] {
        reply->deleteLater();
        constexpr qint64 MAX_SRCINFO = 256 * 1024;
        const auto text = reply->read(MAX_SRCINFO + 1);
        if (reply->error() != QNetworkReply::NoError || text.size() > MAX_SRCINFO) {
            done(std::nullopt, true);
            return;
        }
        const auto srcinfo = QString::fromUtf8(text);
        if (pkgscan::srcinfoVersion(srcinfo).isEmpty()) {
            // a captive portal or proxy page is not a .SRCINFO: do not cache it as "no source"
            done(std::nullopt, true);
            return;
        }
        auto source = pkgscan::trackedGitSource(srcinfo);
        m_sources.insert(pkgbase, {lastModified, source});
        done(std::move(source), false);
    });
}

void AurClient::fetchRemoteCommit(const pkgscan::GitSource& source, qint64 builtAt, std::function<void(QString)> done) {
    const auto key = source.url + u'\n' + source.ref;
    const auto now = QDateTime::currentDateTimeUtc();
    // a source that could not be reached is not asked again before the others either
    if (const auto known = m_remoteCommits.constFind(key);
        known != m_remoteCommits.cend() && known->checked.secsTo(now) < REMOTE_SECONDS && known->checked.toSecsSinceEpoch() > builtAt) {
        done(known->commit);
        return;
    }
    // The address comes from a recipe nobody reviewed: https only, so that no other transport
    // runs anything, and after "--", so that it is never taken for an option. No repository,
    // so that the configuration of one the app was started in does not apply.
    gitRead({u"--git-dir=/dev/null"_s, u"-c"_s, u"protocol.allow=never"_s, u"-c"_s, u"protocol.https.allow=always"_s, u"ls-remote"_s,
                u"--"_s, source.url, source.ref},
        64 * 1024,
        [this, key, ref = source.ref, done](const GitOutput& output) {
            const auto commit = output ? pkgscan::remoteCommit(QString::fromUtf8(*output), ref) : QString();
            m_remoteCommits.insert(key, {commit, QDateTime::currentDateTimeUtc()});
            done(commit);
        },
        REMOTE_TIMEOUT);
}

bool AurClient::behindSource(const QString& name, const QString& remote) const {
    const auto* local = m_packages->find(name);
    if (local == nullptr || !local->installed()) {
        return false;
    }
    QSettings settings;
    const auto key    = SOURCE_KEY.arg(name);
    const auto record = settings.value(key).toStringList();
    const auto state  = pkgscan::followSource(record, local->installedVersion, local->installDate, remote);
    if (state.record.isEmpty()) {
        settings.remove(key);
    } else if (state.record != record) {
        settings.setValue(key, state.record);
    }
    return state.behind;
}

void AurClient::setInstalled(QList<AurPackage> installed) {
    // The records of a check were compared with the database as their batch came in, and
    // a reload may have come between the batches or before the last one.
    for (auto& package : installed) {
        applyLocal(package);
    }
    // installed packages that moved into a repository are updated from there
    installed.removeIf([](const AurPackage& package) { return !package.installed || package.inRepos; });
    std::ranges::sort(installed, [](const AurPackage& a, const AurPackage& b) {
        return a.offered() != b.offered() ? a.offered() : a.name < b.name;
    });
    // every reload ends in a check: the same answer must not rebuild the page's list
    if (installed != m_installed) {
        m_installed = std::move(installed);
        emit updatesChanged();
    }
}

QList<AurPackage> AurClient::updates() const {
    return m_installed | std::views::filter(&AurPackage::offered) | std::ranges::to<QList>();
}

void AurClient::clearUpdates() {
    ++m_updatesGeneration;
    setInstalled({});
}

void AurClient::refreshInstalled() {
    m_repoNames = m_packages->packages() | std::views::filter([](const Package& package) { return !package.foreign(); })
        | std::views::transform(&Package::name) | std::ranges::to<QStringList>();

    const auto refresh = [this](AurPackage& package) {
        const auto before = package;
        applyLocal(package);
        return package != before;
    };
    const auto refreshAll = [&refresh](QList<AurPackage>& packages) {
        bool changed = false;
        for (auto& package : packages) {
            changed |= refresh(package);
        }
        return changed;
    };
    if (refreshAll(m_results)) {
        emit resultsChanged();
    }
    // what was updated or removed since the last check shows at once; what is new in the
    // AUR, or newly installed, comes with the next check
    setInstalled(m_installed);
    // An accepted checkout that is now installed is where the changes of its next update start.
    // Only now, after the build: accepting alone must not replace what was built before.
    for (const auto& [name, commit] : m_accepted.asKeyValueRange()) {
        const auto pkgbase  = m_pkgbaseOf.value(name);
        const auto checkout = m_checkouts.value(pkgbase);
        const auto entry    = QStringList{commit, checkout.version};
        if (checkout.commit == commit && !checkout.version.isEmpty() && alpmdb::vercmp(installedAurVersion(name), checkout.version) == 0
            && QSettings().value(REVIEWED_KEY.arg(pkgbase)).toStringList() != entry) {
            QSettings().setValue(REVIEWED_KEY.arg(pkgbase), entry);
        }
    }
    const auto before = m_details.installedVersion;
    if (!m_details.name.isEmpty() && refresh(m_details)) {
        emit detailsChanged();
        // the changes count from the installed version, which is another one now
        if (m_details.installedVersion != before) {
            setChanges({}, {});
            const auto pkgbase = m_pkgbaseOf.value(m_details.name);
            if (const auto checkout = m_checkouts.constFind(pkgbase); checkout != m_checkouts.cend() && checkout->history) {
                loadChanges(checkout->directory, pkgbase, changesBase(m_details.name, m_details.upgradable), m_detailsGeneration);
            }
        }
    }
}

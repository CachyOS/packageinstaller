// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QUrl>

#include <compare>
#include <optional>

/// AppImages from GitHub releases or a direct download URL. Nothing is fetched here.
namespace appimage {

/// No AppImage larger than this is downloaded.
inline constexpr qint64 MAX_DOWNLOAD_BYTES = 4LL * 1024 * 1024 * 1024;

/// A direct HTTPS link, with its query intact and its fragment removed.
QUrl parseDownloadUrl(const QString& link);
QString directSourceValue(const QUrl& url);
QUrl directSourceFromValue(const QString& value);

/// What a server said about a file, to tell later whether the file changed.
struct DownloadValidators {
    QByteArray resource;  ///< fingerprint of the URL that sent the ETag, after redirects
    QByteArray etag;      ///< fingerprint of the strong ETag
    QDateTime lastModified;
    bool operator==(const DownloadValidators&) const = default;
};
DownloadValidators downloadValidators(const QUrl& url, const QByteArray& etag, const QDateTime& lastModified);

enum class DownloadChange { Unknown,
    Same,
    Changed };
/// ETags are only compared when the same URL sent them: a link can lead to another mirror each time.
DownloadChange compareDownloads(const DownloadValidators& installed, const DownloadValidators& offered);

/// A repository on github.com.
struct Source {
    QString owner;
    QString repo;
    QString file;  ///< the release file the link named, if it named one

    /// "owner/repo"
    QString slug() const { return owner + u'/' + repo; }
};

/// Reads "https://github.com/owner/repo", any page or release file below it, or just
/// "owner/repo". Nothing for anything else.
std::optional<Source> parseSource(const QString& link);

/// What a menu entry stores for `source`, and back. Nothing for a value that is not one.
QString sourceValue(const Source& source);
std::optional<Source> sourceFromValue(const QString& value);

/// Where the API tells about the newest release.
QUrl latestReleaseUrl(const Source& source);

/// One AppImage file of a release.
struct Asset {
    qint64 id = 0;  ///< GitHub's number for this very upload
    QString name;
    QUrl url;
    qint64 size = 0;
    QByteArray sha256;  ///< empty when GitHub lists none
};

struct Release {
    QString tag;
    QList<Asset> assets;  ///< the AppImage files for this kind of computer only
};

/// Reads the answer for one release. Files that are no AppImage, are built for another
/// processor or have a name or address that is not usable are left out, so `assets` may
/// be empty. Nothing when the answer does not describe a release.
std::optional<Release> parseRelease(const QByteArray& answer);

/// How the release `installed` stands to `offered` when both are named by a version:
/// "1.9" is less than "v1.10". Nothing for names that are not ("nightly", "1.2-rc1").
std::optional<std::strong_ordering> compareReleases(QStringView installed, QStringView offered);

/// True when both name the same release: "1.2.0" and "v1.2" do. Never for an empty name.
bool sameRelease(QStringView one, QStringView other);

/// A file name without its version: "App-1.2.3-x86_64.AppImage" and "App-1.10-x86_64.AppImage"
/// give the same text. Tells the files of one release apart across releases.
QString variant(const QString& fileName);

/// The file of `assets` that continues `variant`: the one of that kind. For an empty
/// `variant` the only file there is, and so for a `guessed` one, which another program's
/// records gave and which may name no file at all. -1 when that is not clear.
qsizetype choose(const QList<Asset>& assets, const QString& variant, bool guessed = false);

}  // namespace appimage

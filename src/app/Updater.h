#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVector>

#include <array>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;

// Update check and download, without any UI. The feed is GitHub's "latest
// release" API; the design is shared with the other apps (docs/shared-spec.md).
namespace Update {

struct Asset {
    QString name;
    QUrl url;
    qint64 size = -1;
};

struct Release {
    QString version;   // "0.3.0", without the tag's leading "v"
    QUrl page;         // the release's web page
    QString notes;     // Markdown, without the Downloads section
    QVector<Asset> assets;

    const Asset* asset(const QString& name) const;
};

// WADDLE_UPDATE_FEED if set (for testing), else the GitHub API.
QUrl defaultFeed();

std::optional<std::array<int, 3>> parseVersion(const QString& version);
// True only if candidate parses and is strictly newer than current.
bool isNewer(const QString& candidate, const QString& current);
// The release body up to the "## Downloads" heading.
QString releaseNotes(const QString& body);
std::optional<Release> parseRelease(const QByteArray& json, QString* error = nullptr);
// Lower-case hex digest for fileName in a sha256sum-style file, or empty.
QString sha256For(const QByteArray& sums, const QString& fileName);

QString appImageAssetName(const QString& version);
// The AppImage this process runs from ($APPIMAGE), or empty.
QString runningAppImage();
// Why this copy can't replace itself, or empty if it can.
QString cannotSelfUpdateReason(const QString& appImage);
// Makes downloaded executable and renames it over target (same folder, atomic).
bool replaceFile(const QString& downloaded, const QString& target, QString* error);

}

Q_DECLARE_METATYPE(Update::Release)

// Fetches the feed once.
class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(const QUrl& feed = Update::defaultFeed(), QObject* parent = nullptr);
    void start();

signals:
    // On failure release.version is empty and error says why.
    void finished(const Update::Release& release, const QString& error);

private:
    QUrl m_feed;
    QNetworkAccessManager* m_net;
};

// Downloads one release asset to destPath and checks its size and the SHA-256
// listed in the release's SHA256SUMS. destPath is removed on any failure.
class UpdateDownloader : public QObject {
    Q_OBJECT
public:
    UpdateDownloader(const Update::Release& release, const QString& assetName, const QString& destPath,
                     QObject* parent = nullptr);
    void start();
    void cancel();

signals:
    void progress(qint64 received, qint64 total);
    void finished(const QString& error);   // empty = verified file at destPath

private:
    void downloadAsset();
    void fail(const QString& error);

    Update::Release m_release;
    Update::Asset m_asset;
    QString m_dest;
    QString m_expectedHash;
    QNetworkAccessManager* m_net;
    QPointer<QNetworkReply> m_reply;
    QFile m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    bool m_done = false;
};

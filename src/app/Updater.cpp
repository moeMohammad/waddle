#include "Updater.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace Update {

const Asset* Release::asset(const QString& name) const
{
    for (const Asset& a : assets)
        if (a.name == name) return &a;
    return nullptr;
}

QUrl defaultFeed()
{
    const QString env = qEnvironmentVariable("WADDLE_UPDATE_FEED");
    if (!env.isEmpty()) return QUrl::fromUserInput(env);
    return QUrl(QStringLiteral("https://api.github.com/repos/moeMohammad/waddle/releases/latest"));
}

std::optional<std::array<int, 3>> parseVersion(const QString& version)
{
    static const QRegularExpression re(QStringLiteral(R"(^v?(\d+)\.(\d+)\.(\d+)$)"));
    const auto m = re.match(version.trimmed());
    if (!m.hasMatch()) return std::nullopt;
    std::array<int, 3> v{};
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        v[size_t(i)] = m.captured(i + 1).toInt(&ok);
        if (!ok) return std::nullopt;
    }
    return v;
}

bool isNewer(const QString& candidate, const QString& current)
{
    const auto a = parseVersion(candidate);
    const auto b = parseVersion(current);
    return a && b && *a > *b;
}

QString releaseNotes(const QString& body)
{
    QStringList out;
    const QStringList lines = QString(body).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).split('\n');
    for (const QString& l : lines) {
        if (l.trimmed() == QLatin1String("## Downloads")) break;
        out << l;
    }
    return out.join('\n').trimmed();
}

std::optional<Release> parseRelease(const QByteArray& json, QString* error)
{
    auto failWith = [error](const QString& e) -> std::optional<Release> {
        if (error) *error = e;
        return std::nullopt;
    };
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) return failWith(QObject::tr("The update server sent an unreadable answer."));
    const QJsonObject o = doc.object();
    Release r;
    const QString tag = o.value(QLatin1String("tag_name")).toString();
    if (!parseVersion(tag)) return failWith(QObject::tr("The latest release has no version number (%1).").arg(tag));
    r.version = tag.startsWith('v') ? tag.mid(1) : tag;
    r.page = QUrl(o.value(QLatin1String("html_url")).toString());
    r.notes = releaseNotes(o.value(QLatin1String("body")).toString());
    for (const QJsonValue& v : o.value(QLatin1String("assets")).toArray()) {
        const QJsonObject a = v.toObject();
        Asset asset;
        asset.name = a.value(QLatin1String("name")).toString();
        asset.url = QUrl(a.value(QLatin1String("browser_download_url")).toString());
        asset.size = qint64(a.value(QLatin1String("size")).toDouble(-1));
        if (!asset.name.isEmpty() && asset.url.isValid()) r.assets.append(asset);
    }
    return r;
}

QString sha256For(const QByteArray& sums, const QString& fileName)
{
    static const QRegularExpression re(QStringLiteral(R"(^([0-9a-fA-F]{64})\s+\*?(.+)$)"));
    for (const QByteArray& raw : sums.split('\n')) {
        const auto m = re.match(QString::fromUtf8(raw).trimmed());
        if (m.hasMatch() && m.captured(2).trimmed() == fileName) return m.captured(1).toLower();
    }
    return {};
}

QString appImageAssetName(const QString& version)
{
    return QStringLiteral("Waddle-%1-x86_64.AppImage").arg(version);
}

QString runningAppImage()
{
    const QString path = qEnvironmentVariable("APPIMAGE");
    return !path.isEmpty() && QFileInfo(path).isFile() ? path : QString();
}

QString cannotSelfUpdateReason(const QString& appImage)
{
    if (appImage.isEmpty())
        return QObject::tr("This copy of Waddle wasn't started from the AppImage, so it can't update itself.");
    const QFileInfo fi(appImage);
    if (!fi.isWritable() || !QFileInfo(fi.absolutePath()).isWritable())
        return QObject::tr("Waddle can't write to %1, so it can't update itself.")
            .arg(QDir::toNativeSeparators(fi.absolutePath()));
    return {};
}

bool replaceFile(const QString& downloaded, const QString& target, QString* error)
{
    QFile f(downloaded);
    if (!f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner | QFile::ReadGroup
                          | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther)) {
        *error = f.errorString();
        return false;
    }
    // rename(2) replaces the target in one step. The running AppImage keeps the
    // old file open, so this process carries on unaffected.
    if (std::rename(QFile::encodeName(downloaded).constData(), QFile::encodeName(target).constData()) != 0) {
        *error = QString::fromLocal8Bit(std::strerror(errno));
        return false;
    }
    return true;
}

}

namespace {
QNetworkRequest makeRequest(const QUrl& url, const char* accept)
{
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", "Waddle/" WADDLE_VERSION);
    req.setRawHeader("Accept", accept);
    req.setRawHeader("Accept-Language", "en");   // else Qt sends the user's language
    req.setTransferTimeout(30000);   // no data for 30 s
    return req;
}

QString replyError(QNetworkReply* reply)
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 403 || status == 429)
        return QObject::tr("GitHub is limiting requests right now. Try again later.");
    return reply->errorString();
}
}

UpdateChecker::UpdateChecker(const QUrl& feed, QObject* parent)
    : QObject(parent), m_feed(feed), m_net(new QNetworkAccessManager(this))
{
}

void UpdateChecker::start()
{
    QNetworkReply* reply = m_net->get(makeRequest(m_feed, "application/vnd.github+json"));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit finished({}, replyError(reply));
            return;
        }
        QString error;
        const auto release = Update::parseRelease(reply->readAll(), &error);
        emit finished(release.value_or(Update::Release{}), release ? QString() : error);
    });
}

UpdateDownloader::UpdateDownloader(const Update::Release& release, const QString& assetName,
                                   const QString& destPath, QObject* parent)
    : QObject(parent), m_release(release), m_dest(destPath), m_net(new QNetworkAccessManager(this))
{
    if (const Update::Asset* a = release.asset(assetName)) m_asset = *a;
    m_asset.name = assetName;
}

UpdateDownloader::~UpdateDownloader()
{
    if (!m_done && m_file.isOpen()) m_file.remove();   // Waddle quit during the download
}

void UpdateDownloader::start()
{
    const Update::Asset* sums = m_release.asset(QStringLiteral("SHA256SUMS"));
    if (!m_asset.url.isValid() || !sums) {
        fail(tr("Waddle %1 has no %2 download.").arg(m_release.version, m_asset.name));
        return;
    }
    m_reply = m_net->get(makeRequest(sums->url, "application/octet-stream"));
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (m_done) return;
        if (reply->error() != QNetworkReply::NoError) {
            fail(replyError(reply));
            return;
        }
        m_expectedHash = Update::sha256For(reply->readAll(), m_asset.name);
        if (m_expectedHash.isEmpty()) {
            fail(tr("SHA256SUMS has no checksum for %1.").arg(m_asset.name));
            return;
        }
        downloadAsset();
    });
}

void UpdateDownloader::downloadAsset()
{
    m_file.setFileName(m_dest);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(tr("Can't write %1: %2").arg(QDir::toNativeSeparators(m_dest), m_file.errorString()));
        return;
    }
    m_reply = m_net->get(makeRequest(m_asset.url, "application/octet-stream"));
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (m_done) return;
        const QByteArray chunk = reply->readAll();
        m_hash.addData(chunk);
        if (m_file.write(chunk) != chunk.size()) {
            fail(tr("Can't write %1: %2").arg(QDir::toNativeSeparators(m_dest), m_file.errorString()));
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        emit progress(received, total > 0 ? total : m_asset.size);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (m_done) return;
        if (reply->error() != QNetworkReply::NoError) {
            fail(replyError(reply));
            return;
        }
        const QByteArray rest = reply->readAll();
        m_hash.addData(rest);
        m_file.write(rest);
        if (!m_file.flush()) {
            fail(m_file.errorString());
            return;
        }
        const qint64 size = m_file.size();
        m_file.close();
        if (m_asset.size >= 0 && size != m_asset.size) {
            fail(tr("The download is incomplete (%1 of %2 bytes).").arg(size).arg(m_asset.size));
            return;
        }
        if (QString::fromLatin1(m_hash.result().toHex()) != m_expectedHash) {
            fail(tr("The download doesn't match its checksum, so it wasn't installed."));
            return;
        }
        m_done = true;
        emit finished(QString());
    });
}

void UpdateDownloader::cancel()
{
    fail(tr("The download was cancelled."));
}

void UpdateDownloader::fail(const QString& error)
{
    if (m_done) return;
    m_done = true;
    if (m_reply) m_reply->abort();
    m_file.close();
    QFile::remove(m_dest);
    emit finished(error);
}

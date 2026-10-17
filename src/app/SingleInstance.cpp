#include "SingleInstance.h"

#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QUrl>

namespace {
QString serverName()
{
    // Per user and session. Inside Flatpak XDG_RUNTIME_DIR is the app's private
    // runtime dir, so instances of the same Flatpak still find each other.
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const QString name = QStringLiteral("waddle-%1").arg(qEnvironmentVariable("USER"));
    return runtime.isEmpty() ? name : QDir(runtime).filePath(name + QStringLiteral(".sock"));
}

QString absolute(const QString& arg)
{
    const QUrl url(arg);
    if (url.isLocalFile()) return url.toLocalFile();   // file:// URIs from some launchers
    return QFileInfo(arg).absoluteFilePath();
}
}

SingleInstance::SingleInstance(QObject* parent) : QObject(parent) {}

bool SingleInstance::forwardToRunningInstance(const QStringList& files)
{
    QLocalSocket sock;
    sock.connectToServer(serverName());
    if (!sock.waitForConnected(300)) return false;   // nobody listening: we are the first instance
    QStringList abs;
    for (const QString& f : files) abs << absolute(f);
    // Line 1: XDG activation token (lets the running window raise itself on Wayland).
    QByteArray msg = qgetenv("XDG_ACTIVATION_TOKEN") + '\n' + abs.join('\n').toUtf8();
    sock.write(msg);
    sock.flush();
    sock.waitForBytesWritten(1000);
    sock.disconnectFromServer();
    if (sock.state() != QLocalSocket::UnconnectedState) sock.waitForDisconnected(1000);
    return true;
}

void SingleInstance::listen()
{
    QLocalServer::removeServer(serverName());   // stale socket after a crash
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(serverName())) {
        qWarning("Single instance server failed: %s", qPrintable(m_server.errorString()));
        return;
    }
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* sock = m_server.nextPendingConnection()) {
            auto* buffer = new QByteArray;
            connect(sock, &QLocalSocket::readyRead, sock, [sock, buffer] { buffer->append(sock->readAll()); });
            connect(sock, &QLocalSocket::disconnected, this, [this, sock, buffer] {
                buffer->append(sock->readAll());
                QList<QByteArray> lines = buffer->split('\n');
                delete buffer;
                sock->deleteLater();
                const QByteArray token = lines.isEmpty() ? QByteArray() : lines.takeFirst();
                QStringList files;
                for (const QByteArray& l : lines)
                    if (!l.isEmpty()) files << QString::fromUtf8(l);
                emit filesReceived(files, token);
            });
        }
    });
}

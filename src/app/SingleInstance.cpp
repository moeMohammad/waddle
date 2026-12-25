#include "SingleInstance.h"

#include <QDir>
#include <QLocalSocket>
#include <QUrl>

namespace {
QString serverName()
{
    // Per user: XDG_RUNTIME_DIR belongs to one user.
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const QString name = QStringLiteral("waddle-%1").arg(qEnvironmentVariable("USER"));
    return runtime.isEmpty() ? name : QDir(runtime).filePath(name + QStringLiteral(".sock"));
}
}

SingleInstance::SingleInstance(QObject* parent) : QObject(parent) {}

bool SingleInstance::forwardToRunningInstance(const QStringList& files)
{
    QLocalSocket sock;
    sock.connectToServer(serverName());
    if (!sock.waitForConnected(300)) return false;   // nobody listening: we are the first instance
    // Line 1: XDG activation token (lets the running window raise itself on Wayland).
    // Then one path per line. A path that contains a newline goes as a file:// URL.
    QByteArray msg = qgetenv("XDG_ACTIVATION_TOKEN");
    for (const QString& file : files)
        msg += '\n' + (file.contains('\n') ? QUrl::fromLocalFile(file).toEncoded() : file.toUtf8());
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
            connect(sock, &QLocalSocket::disconnected, this, [this, sock] {
                QList<QByteArray> lines = sock->readAll().split('\n');
                sock->deleteLater();
                const QByteArray token = lines.takeFirst();
                QStringList files;
                for (const QByteArray& l : lines)
                    if (!l.isEmpty())
                        files << (l.startsWith("file:") ? QUrl::fromEncoded(l).toLocalFile() : QString::fromUtf8(l));
                emit filesReceived(files, token);
            });
        }
    });
}

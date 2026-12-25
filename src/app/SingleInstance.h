#pragma once

#include <QLocalServer>
#include <QObject>
#include <QStringList>

// Makes double-clicking a PDF in the file manager open a tab in the running
// window: later instances forward their files over a local socket and exit.
class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(QObject* parent = nullptr);

    // True if a running instance accepted the files (the caller should exit).
    // Takes absolute paths: the running instance has another working directory.
    static bool forwardToRunningInstance(const QStringList& files);
    void listen();
    // Stop accepting files and remove the socket, so a restarted Waddle becomes
    // the first instance instead of handing its files back to this one.
    void stop() { m_server.close(); }

signals:
    // activationToken: XDG activation token from the launcher (may be empty)
    void filesReceived(const QStringList& files, const QByteArray& activationToken);

private:
    QLocalServer m_server;
};

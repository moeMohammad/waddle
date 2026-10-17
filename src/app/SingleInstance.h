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
    static bool forwardToRunningInstance(const QStringList& files);
    void listen();

signals:
    // activationToken: XDG activation token from the launcher (may be empty)
    void filesReceived(const QStringList& files, const QByteArray& activationToken);

private:
    QLocalServer m_server;
};

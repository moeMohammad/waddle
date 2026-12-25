#pragma once

#include "app/Updater.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

class QWidget;

// The update UI: automatic daily checks, Help → Check for Updates…, the
// "Update Available" prompt, and replacing the AppImage plus restarting.
class UpdateManager : public QObject {
    Q_OBJECT
public:
    static UpdateManager* instance();

    // A few seconds after startup, then hourly; each run checks only if the
    // setting is on and the last check was 24 hours ago or more.
    void startAutomaticChecks();
    void automaticCheck();
    void checkNow(QWidget* parent);

    // main() calls this after the event loop ends: starts the new AppImage if an
    // update was installed and Waddle quit to restart.
    static void relaunchIfRequested();

private:
    explicit UpdateManager(QObject* parent = nullptr);
    void check(bool manual, QWidget* parent);
    void offer(const Update::Release& release, QWidget* parent);
    void install(const Update::Release& release, QWidget* parent);

    QTimer m_timer;
    bool m_busy = false;
    bool m_manual = false;        // the user asked for the running check
    QPointer<QWidget> m_parent;   // and from this window
};

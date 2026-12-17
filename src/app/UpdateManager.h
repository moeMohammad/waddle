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
    void checkNow(QWidget* parent);

    // main() calls this after the event loop ends: starts the new AppImage if an
    // update was installed and Waddle quit to restart.
    static void relaunchIfRequested();

private:
    explicit UpdateManager(QObject* parent = nullptr);
    void automaticCheck();
    void check(bool manual, QWidget* parent);
    void offer(const Update::Release& release, bool manual, QWidget* parent);
    void install(const Update::Release& release, QWidget* parent);

    QTimer m_timer;
    bool m_busy = false;
};

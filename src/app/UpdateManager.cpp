#include "UpdateManager.h"

#include "app/MainWindow.h"
#include "app/Settings.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <algorithm>

namespace {
constexpr int kStartupDelayMs = 5000;
constexpr int kTimerIntervalMs = 60 * 60 * 1000;
constexpr qint64 kCheckIntervalSecs = 24 * 60 * 60;

QString g_relaunch;   // AppImage to start once the event loop has ended
QStringList g_relaunchArguments;

QWidget* dialogParent(QWidget* preferred)
{
    if (preferred) return preferred->window();
    if (QWidget* w = QApplication::activeWindow()) return w;
    const auto windows = MainWindow::windows();
    return windows.isEmpty() ? nullptr : windows.last();
}

// Don't pop a dialog over a presentation, a full-screen document or another dialog.
bool busyForPrompt()
{
    if (QApplication::activeModalWidget()) return true;
    const auto widgets = QApplication::topLevelWidgets();
    return std::any_of(widgets.cbegin(), widgets.cend(), [](QWidget* w) { return w->isVisible() && w->isFullScreen(); });
}
}

UpdateManager* UpdateManager::instance()
{
    static auto* manager = new UpdateManager(qApp);
    return manager;
}

UpdateManager::UpdateManager(QObject* parent) : QObject(parent)
{
    m_timer.setInterval(kTimerIntervalMs);
    connect(&m_timer, &QTimer::timeout, this, &UpdateManager::automaticCheck);
}

void UpdateManager::startAutomaticChecks()
{
    QTimer::singleShot(kStartupDelayMs, this, &UpdateManager::automaticCheck);
    m_timer.start();
}

void UpdateManager::automaticCheck()
{
    if (!Settings::checkForUpdates()) return;
    const QDateTime last = Settings::lastUpdateCheck();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (last.isValid() && last <= now && last.secsTo(now) < kCheckIntervalSecs) return;
    check(false, nullptr);
}

void UpdateManager::checkNow(QWidget* parent)
{
    check(true, parent);
}

void UpdateManager::check(bool manual, QWidget* parent)
{
    // A manual check during an automatic one takes it over, so its result is shown.
    if (manual || !m_busy) {
        m_manual = manual;
        m_parent = parent;
    }
    if (m_busy) return;
    m_busy = true;
    auto* checker = new UpdateChecker(Update::defaultFeed(), this);
    connect(checker, &UpdateChecker::finished, this,
            [this, checker](const Update::Release& release, const QString& error) {
                checker->deleteLater();
                m_busy = false;
                const bool manual = m_manual;
                QWidget* parent = dialogParent(m_parent);
                if (!error.isEmpty()) {
                    // Automatic checks stay quiet and try again within the hour.
                    if (manual) QMessageBox::warning(parent, tr("Check for Updates"),
                                                     tr("Couldn't check for updates.\n\n%1").arg(error));
                    return;
                }
                if (!Update::isNewer(release.version, QStringLiteral(WADDLE_VERSION))) {
                    Settings::setLastUpdateCheck(QDateTime::currentDateTimeUtc());
                    if (manual) QMessageBox::information(parent, tr("Check for Updates"),
                                                         tr("You're using the latest version (%1).").arg(QStringLiteral(WADDLE_VERSION)));
                    return;
                }
                if (!manual && release.version == Settings::skippedUpdateVersion()) {
                    Settings::setLastUpdateCheck(QDateTime::currentDateTimeUtc());
                    return;
                }
                if (!manual && busyForPrompt()) return;   // ask at the next hourly run
                Settings::setLastUpdateCheck(QDateTime::currentDateTimeUtc());
                offer(release, parent);
            });
    checker->start();
}

void UpdateManager::offer(const Update::Release& release, QWidget* parent)
{
    const QString appImage = Update::runningAppImage();
    QString reason = Update::cannotSelfUpdateReason(appImage);
    if (reason.isEmpty() && !release.asset(Update::appImageAssetName(release.version)))
        reason = tr("This release has no AppImage download.");

    QDialog dlg(parent);
    dlg.setWindowTitle(tr("Update Available"));
    auto* layout = new QVBoxLayout(&dlg);
    auto* heading = new QLabel(tr("<b>Waddle %1 is available.</b> You have %2.")
                                   .arg(release.version.toHtmlEscaped(), QStringLiteral(WADDLE_VERSION)), &dlg);
    layout->addWidget(heading);
    if (!release.notes.isEmpty()) {
        auto* notes = new QTextBrowser(&dlg);
        notes->setOpenExternalLinks(true);
        notes->setMarkdown(release.notes);
        notes->setMinimumSize(480, 240);
        layout->addWidget(notes, 1);
    }
    if (!reason.isEmpty()) {
        auto* why = new QLabel(reason, &dlg);
        why->setWordWrap(true);
        layout->addWidget(why);
    }
    auto* box = new QDialogButtonBox(&dlg);
    QPushButton* primary = box->addButton(reason.isEmpty() ? tr("Install and Restart") : tr("Open Download Page"),
                                          QDialogButtonBox::AcceptRole);
    QPushButton* skip = box->addButton(tr("Skip This Version"), QDialogButtonBox::ActionRole);
    box->addButton(tr("Later"), QDialogButtonBox::RejectRole);
    primary->setDefault(true);
    QAbstractButton* chosen = nullptr;
    connect(box, &QDialogButtonBox::clicked, &dlg, [&](QAbstractButton* b) {
        chosen = b;
        dlg.accept();
    });
    layout->addWidget(box);
    dlg.exec();

    if (chosen == skip) {
        Settings::setSkippedUpdateVersion(release.version);
    } else if (chosen == primary) {
        if (reason.isEmpty()) install(release, parent);
        else QDesktopServices::openUrl(release.page);
    }
}

void UpdateManager::install(const Update::Release& release, QWidget* parent)
{
    if (m_busy) return;
    m_busy = true;
    const QString target = Update::runningAppImage();
    const QString assetName = Update::appImageAssetName(release.version);
    // Same folder as the AppImage, so the final rename is atomic.
    const QString part = QFileInfo(target).dir().filePath(QStringLiteral(".%1.part").arg(assetName));

    auto* downloader = new UpdateDownloader(release, assetName, part, this);
    QPointer progress = new QProgressDialog(tr("Downloading Waddle %1…").arg(release.version), tr("Cancel"), 0, 100, parent);
    progress->setWindowTitle(tr("Update Available"));
    progress->setWindowModality(Qt::WindowModal);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setMinimumDuration(0);
    progress->setValue(0);
    connect(progress, &QProgressDialog::canceled, downloader, &UpdateDownloader::cancel);
    connect(downloader, &UpdateDownloader::progress, progress, [progress](qint64 received, qint64 total) {
        if (total > 0) progress->setValue(int(received * 100 / total));
    });
    QPointer<QWidget> guard(parent);
    connect(downloader, &UpdateDownloader::finished, this,
            [this, downloader, progress, release, part, target, guard](const QString& error) {
                downloader->deleteLater();
                const bool cancelled = progress && progress->wasCanceled();
                if (progress) progress->deleteLater();
                m_busy = false;
                QWidget* parent = dialogParent(guard);
                if (!error.isEmpty()) {
                    if (!cancelled) QMessageBox::warning(parent, tr("Update Failed"), error);
                    return;
                }
                QString replaceError;
                if (!Update::replaceFile(part, target, &replaceError)) {
                    QFile::remove(part);
                    QMessageBox::warning(parent, tr("Update Failed"),
                                         tr("Couldn't replace %1.\n\n%2").arg(QDir::toNativeSeparators(target), replaceError));
                    return;
                }
                // The new AppImage is in place. Quit the usual way (unsaved work is
                // asked about), then main() starts it.
                if (MainWindow::quitAll()) {
                    g_relaunch = target;
                    g_relaunchArguments = MainWindow::restartArguments();
                } else {
                    QMessageBox::information(parent, tr("Update Installed"),
                                             tr("Waddle %1 is installed. It starts the next time you open Waddle.")
                                                 .arg(release.version));
                }
            });
    downloader->start();
}

void UpdateManager::relaunchIfRequested()
{
    if (g_relaunch.isEmpty()) return;
    if (!QProcess::startDetached(g_relaunch, g_relaunchArguments, QDir::homePath()))
        qWarning("Couldn't restart Waddle from %s", qPrintable(g_relaunch));
}

#include "app/MainWindow.h"
#include "app/Settings.h"
#include "app/SingleInstance.h"
#include "app/UpdateManager.h"
#include "mupdf/MuContext.h"
#include "render/RenderQueue.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>
#include <QUrl>
#include <QtDebug>

namespace {
QStringList toLocalPaths(const QStringList& args)
{
    QStringList out;
    for (const QString& a : args) {
        const QUrl url(a);
        out << (url.isLocalFile() ? url.toLocalFile() : QFileInfo(a).absoluteFilePath());
    }
    return out;
}

QIcon appIcon()
{
    QIcon icon = QIcon::fromTheme(QStringLiteral(WADDLE_APP_ID));   // installed theme icon if present
    if (icon.isNull()) {
        for (int s : {16, 24, 32, 48, 64, 128, 256, 512})
            icon.addFile(QStringLiteral(":/icons/%1x%1/apps/" WADDLE_APP_ID ".png").arg(s), QSize(s, s));
    }
    return icon;
}
}

int main(int argc, char** argv)
{
    // Qt 6 defaults to PassThrough (true fractional scaling). Set explicitly anyway.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Waddle"));
    QApplication::setOrganizationName(QStringLiteral("Waddle"));
    QApplication::setApplicationVersion(QStringLiteral(WADDLE_VERSION));
    // MUST match the .desktop file name: on Wayland this is the app_id, which
    // picks the taskbar icon and groups windows.
    QGuiApplication::setDesktopFileName(QStringLiteral(WADDLE_APP_ID));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Waddle — read, annotate and present PDF documents"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption newWindow(QStringLiteral("new-window"),
                                 QStringLiteral("Open in a new, independent window instead of a tab of the running one."));
    parser.addOption(newWindow);
    // Used by the updater's restart: bring the tabs back even if the preference is off.
    QCommandLineOption restore(QStringLiteral("restore-session"), QStringLiteral("Reopen the previous tabs."));
    restore.setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOption(restore);
    parser.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Documents to open."), QStringLiteral("[files...]"));
    parser.process(app);
    const QStringList files = toLocalPaths(parser.positionalArguments());
    const bool independent = parser.isSet(newWindow);

    qInfo() << "Platform:" << QGuiApplication::platformName();   // expect "wayland"

    if (!independent && SingleInstance::forwardToRunningInstance(files)) return 0;

    MainWindow::setSessionSavingEnabled(!independent);
    MuContext::init();
    RenderQueue::instance();   // create on the UI thread
    Settings::loadToolOptions();
    QApplication::setWindowIcon(appIcon());

    SingleInstance instance;
    if (!independent) instance.listen();

    auto* w = new MainWindow;
    w->show();
    if (files.isEmpty() && !independent && (Settings::restoreSession() || parser.isSet(restore)))
        w->restoreSession();
    else
        w->openFiles(files);

    QObject::connect(&instance, &SingleInstance::filesReceived, &app,
                     [](const QStringList& paths, const QByteArray& token) {
                         MainWindow* target = qobject_cast<MainWindow*>(QApplication::activeWindow());
                         if (!target && !MainWindow::windows().isEmpty()) target = MainWindow::windows().last();
                         if (!target || (Settings::openInNewWindow() && !paths.isEmpty())) {
                             target = new MainWindow;
                             target->show();
                         }
                         target->openFiles(paths);
                         target->activateWithToken(token);
                     });
    if (!independent) UpdateManager::instance()->startAutomaticChecks();

    const int rc = app.exec();
    instance.stop();
    UpdateManager::relaunchIfRequested();
    return rc;
}

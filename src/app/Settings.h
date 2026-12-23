#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

// Thin QSettings wrapper. Everything persistent goes through here.
namespace Settings {

struct FileState {
    int page = 0;
    int zoomMode = 0;        // DocumentView::ZoomMode
    double zoom = 1.0;
    int rotation = 0;
    bool sidebarVisible = true;
    bool twoPage = false;
    bool valid = false;
};

struct SessionEntry {
    QString path;
    FileState state;
};

FileState fileState(const QString& path);
void setFileState(const QString& path, const FileState& s);

QVector<int> bookmarks(const QString& path);      // sorted page indexes
void setBookmarks(const QString& path, const QVector<int>& pages);
QVector<int> toggledBookmark(QVector<int> pages, int page);

QStringList recentFiles();
void addRecentFile(const QString& path);
void clearRecentFiles();

bool restoreSession();
void setRestoreSession(bool on);
QVector<SessionEntry> session(int* currentIndex = nullptr);
void setSession(const QVector<SessionEntry>& entries, int currentIndex);

bool openInNewWindow();
void setOpenInNewWindow(bool on);

QString presentationScreen();     // QScreen::name(); empty = screen of the main window
void setPresentationScreen(const QString& name);

constexpr int kMinWheelSpeed = 25;
constexpr int kMaxWheelSpeed = 300;
int wheelSpeedPercent();
void setWheelSpeedPercent(int percent);

bool darkMode();
void setDarkMode(bool on);

// Update checks (see app/UpdateManager.h)
bool checkForUpdates();
void setCheckForUpdates(bool on);
QDateTime lastUpdateCheck();
void setLastUpdateCheck(const QDateTime& when);
QString skippedUpdateVersion();
void setSkippedUpdateVersion(const QString& version);

bool searchMatchCase();
void setSearchMatchCase(bool on);
bool searchWholeWord();
void setSearchWholeWord(bool on);

QByteArray windowGeometry();
QByteArray windowState();
void setWindowGeometry(const QByteArray& geometry, const QByteArray& state);

void loadToolOptions();
void saveToolOptions();

}

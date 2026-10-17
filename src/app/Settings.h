#pragma once

#include <QByteArray>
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
    bool valid = false;
};

struct SessionEntry {
    QString path;
    FileState state;
};

FileState fileState(const QString& path);
void setFileState(const QString& path, const FileState& s);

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

bool darkMode();
void setDarkMode(bool on);

QByteArray windowGeometry();
QByteArray windowState();
void setWindowGeometry(const QByteArray& geometry, const QByteArray& state);

void loadToolOptions();
void saveToolOptions();

}

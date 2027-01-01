#include "Settings.h"

#include "tools/ToolMode.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QSettings>

#include <algorithm>

namespace Settings {

namespace {
QString fileKey(const QString& path)
{
    QString canonical = QFileInfo(path).canonicalFilePath();
    if (canonical.isEmpty()) canonical = path;
    return QStringLiteral("files/") +
           QString::fromLatin1(QCryptographicHash::hash(canonical.toUtf8(), QCryptographicHash::Sha1).toHex());
}

void writeState(QSettings& s, const FileState& st)
{
    s.setValue("page", st.page);
    s.setValue("zoomMode", st.zoomMode);
    s.setValue("zoom", st.zoom);
    s.setValue("rotation", st.rotation);
    s.setValue("sidebar", st.sidebarVisible);
    s.setValue("twoPage", st.twoPage);
}

FileState readState(QSettings& s)
{
    FileState st;
    st.valid = s.contains("page");
    st.page = s.value("page", st.page).toInt();
    st.zoomMode = s.value("zoomMode", st.zoomMode).toInt();
    st.zoom = s.value("zoom", st.zoom).toDouble();
    st.rotation = s.value("rotation", st.rotation).toInt();
    st.sidebarVisible = s.value("sidebar", st.sidebarVisible).toBool();
    st.twoPage = s.value("twoPage", st.twoPage).toBool();
    return st;
}
}

FileState fileState(const QString& path)
{
    QSettings s;
    s.beginGroup(fileKey(path));
    return readState(s);
}

void setFileState(const QString& path, const FileState& st)
{
    QSettings s;
    s.beginGroup(fileKey(path));
    writeState(s, st);
}

QVector<int> bookmarks(const QString& path)
{
    QSettings s;
    s.beginGroup(fileKey(path));
    QVector<int> pages;
    for (const QVariant& v : s.value("bookmarks").toList()) pages.append(v.toInt());
    return pages;
}

void setBookmarks(const QString& path, const QVector<int>& pages)
{
    QSettings s;
    s.beginGroup(fileKey(path));
    QVariantList list;
    for (int page : pages) list.append(page);
    s.setValue("bookmarks", list);
}

QVector<int> toggledBookmark(QVector<int> pages, int page)
{
    if (pages.removeAll(page) > 0) return pages;
    pages.append(page);
    std::sort(pages.begin(), pages.end());
    return pages;
}

QStringList recentFiles()
{
    return QSettings().value("recentFiles").toStringList();
}

void addRecentFile(const QString& path)
{
    QStringList l = recentFiles();
    l.removeAll(path);
    l.prepend(path);
    while (l.size() > 12) l.removeLast();
    QSettings().setValue("recentFiles", l);
}

void clearRecentFiles()
{
    QSettings().remove("recentFiles");
}

bool restoreSession() { return QSettings().value("restoreSession", true).toBool(); }
void setRestoreSession(bool on) { QSettings().setValue("restoreSession", on); }

QVector<SessionEntry> session(int* currentIndex)
{
    QSettings s;
    QVector<SessionEntry> out;
    const int n = s.beginReadArray("session");
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        SessionEntry e;
        e.path = s.value("path").toString();
        e.state = readState(s);
        out.append(e);
    }
    s.endArray();
    if (currentIndex) *currentIndex = s.value("sessionCurrent", 0).toInt();
    return out;
}

void setSession(const QVector<SessionEntry>& entries, int currentIndex)
{
    QSettings s;
    s.remove("session");
    s.beginWriteArray("session", int(entries.size()));
    for (int i = 0; i < entries.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue("path", entries[i].path);
        writeState(s, entries[i].state);
    }
    s.endArray();
    s.setValue("sessionCurrent", currentIndex);
}

bool openInNewWindow() { return QSettings().value("openInNewWindow", false).toBool(); }
void setOpenInNewWindow(bool on) { QSettings().setValue("openInNewWindow", on); }

QString presentationScreen() { return QSettings().value("presentationScreen").toString(); }
void setPresentationScreen(const QString& name) { QSettings().setValue("presentationScreen", name); }

bool checkForUpdates() { return QSettings().value("updates/checkAutomatically", true).toBool(); }
void setCheckForUpdates(bool on) { QSettings().setValue("updates/checkAutomatically", on); }
QDateTime lastUpdateCheck() { return QSettings().value("updates/lastCheck").toDateTime(); }
void setLastUpdateCheck(const QDateTime& when) { QSettings().setValue("updates/lastCheck", when); }
QString skippedUpdateVersion() { return QSettings().value("updates/skippedVersion").toString(); }
void setSkippedUpdateVersion(const QString& version) { QSettings().setValue("updates/skippedVersion", version); }

bool searchMatchCase() { return QSettings().value("searchMatchCase", false).toBool(); }
void setSearchMatchCase(bool on) { QSettings().setValue("searchMatchCase", on); }
bool searchWholeWord() { return QSettings().value("searchWholeWord", false).toBool(); }
void setSearchWholeWord(bool on) { QSettings().setValue("searchWholeWord", on); }

// Wheel input can arrive hundreds of times a second. Read the preference
// once and share changes immediately across all open tabs and windows.
static int& wheelSpeed()
{
    static int percent = std::clamp(QSettings().value("wheelSpeedPercent", 100).toInt(),
                                    kMinWheelSpeed, kMaxWheelSpeed);
    return percent;
}

int wheelSpeedPercent() { return wheelSpeed(); }

void setWheelSpeedPercent(int percent)
{
    wheelSpeed() = percent;
    QSettings().setValue("wheelSpeedPercent", wheelSpeed());
}

bool darkMode() { return QSettings().value("darkMode", false).toBool(); }
void setDarkMode(bool on) { QSettings().setValue("darkMode", on); }

QByteArray windowGeometry() { return QSettings().value("window/geometry").toByteArray(); }
QByteArray windowState() { return QSettings().value("window/state").toByteArray(); }
void setWindowGeometry(const QByteArray& geometry, const QByteArray& state)
{
    QSettings s;
    s.setValue("window/geometry", geometry);
    s.setValue("window/state", state);
}

void loadToolOptions()
{
    QSettings s;
    ToolOptions& o = ToolOptions::instance();
    s.beginGroup("tools");
    for (auto it = o.colors.begin(); it != o.colors.end(); ++it) {
        const QString k = QStringLiteral("color%1").arg(it.key());
        if (s.contains(k)) it.value() = QColor(s.value(k).toString());
    }
    o.penWidth = s.value("penWidth", o.penWidth).toDouble();
    o.fontSize = s.value("fontSize", o.fontSize).toDouble();
    o.textFont = s.value("textFont", o.textFont).toString();
}

void saveToolOptions()
{
    QSettings s;
    const ToolOptions& o = ToolOptions::instance();
    s.beginGroup("tools");
    for (auto it = o.colors.cbegin(); it != o.colors.cend(); ++it)
        s.setValue(QStringLiteral("color%1").arg(it.key()), it.value().name());
    s.setValue("penWidth", o.penWidth);
    s.setValue("fontSize", o.fontSize);
    s.setValue("textFont", o.textFont);
}

}

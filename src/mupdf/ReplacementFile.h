#pragma once

#include <QString>

// Replaces a file in one step: write to path(), then commit(). Without a
// commit the old file stays as it was and the temporary one is deleted.
class ReplacementFile {
public:
    explicit ReplacementFile(const QString& target);   // throws MuError if it's read-only
    ~ReplacementFile();
    ReplacementFile(const ReplacementFile&) = delete;
    ReplacementFile& operator=(const ReplacementFile&) = delete;

    QString path() const { return m_temp; }
    void commit();                                     // throws MuError

    // The file that writing to `path` replaces. A symlink stays a symlink: the
    // file it points to gets the new contents, not the link.
    static QString resolve(const QString& path);

private:
    QString m_target;
    QString m_temp;   // in the same folder, so the rename can't cross file systems
};

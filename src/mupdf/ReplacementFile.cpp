#include "ReplacementFile.h"

#include "MuError.h"

#include <QFile>
#include <QFileInfo>

#include <cstdio>

ReplacementFile::ReplacementFile(const QString& target)
    : m_target(resolve(target)), m_temp(m_target + QStringLiteral(".waddle-tmp"))
{
    // The rename only needs a writable folder, so a read-only file has to be refused here.
    const QFileInfo info(m_target);
    if (info.exists() && !info.isWritable()) throw MuError("The file is read-only");
    QFile::remove(m_temp);
}

ReplacementFile::~ReplacementFile()
{
    if (!m_temp.isEmpty()) QFile::remove(m_temp);
}

void ReplacementFile::commit()
{
    if (QFile::exists(m_target)) QFile::setPermissions(m_temp, QFile::permissions(m_target));
    if (std::rename(QFile::encodeName(m_temp).constData(), QFile::encodeName(m_target).constData()) != 0)
        throw MuError("Cannot replace the file");
    m_temp.clear();
}

QString ReplacementFile::resolve(const QString& path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? path : canonical;
}

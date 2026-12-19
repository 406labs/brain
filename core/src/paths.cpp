#include "brain/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace brain {

namespace {

QString absoluteClean(const QString &path)
{
    return QDir::cleanPath(QDir(path).absolutePath());
}

QString fromEnv(const char *name)
{
    const QString value = qEnvironmentVariable(name);
    return value.trimmed().isEmpty() ? QString() : absoluteClean(value);
}

} // namespace

Paths Paths::fromEnvironment()
{
    // The Generic locations plus "Brain" give the AppData/Cache locations of an application named
    // Brain with no organisation, whatever the calling executable is called.
    QString data = fromEnv("BRAIN_DATA_DIR");
    if (data.isEmpty())
        data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Brain");

    QString cache = fromEnv("BRAIN_CACHE_DIR");
    if (cache.isEmpty())
        cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/Brain");

    return Paths(data, cache);
}

Paths::Paths(const QString &dataDir, const QString &cacheDir)
    : m_dataDir(absoluteClean(dataDir)), m_cacheDir(absoluteClean(cacheDir))
{
}

QString Paths::databasePath() const
{
    return m_dataDir + QStringLiteral("/brain.db");
}

QString Paths::backupsDir() const
{
    return m_dataDir + QStringLiteral("/backups");
}

Outcome Paths::ensureDataDir() const
{
    return ensureDir(m_dataDir);
}

Outcome Paths::ensureCacheDir() const
{
    return ensureDir(m_cacheDir);
}

Outcome Paths::ensureBackupsDir() const
{
    const Outcome data = ensureDataDir();
    if (!data)
        return data;
    return ensureDir(backupsDir());
}

Outcome Paths::ensureDir(const QString &dir)
{
    const QFileInfo info(dir);
    if (info.isDir())
        return Outcome::success();
    if (info.exists())
        return Outcome::error(QStringLiteral("%1 exists and is not a folder").arg(dir));

    // Parents keep the platform defaults; only Brain's own folder is private.
    const QString parent = info.absolutePath();
    if (!QDir().mkpath(parent))
        return Outcome::error(QStringLiteral("cannot create folder %1").arg(parent));

    const QFile::Permissions ownerOnly = QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner;
    if (!QDir().mkdir(info.absoluteFilePath(), ownerOnly)) {
        // Another process may have created it between the check and now.
        if (QFileInfo(dir).isDir())
            return Outcome::success();
        return Outcome::error(QStringLiteral("cannot create folder %1").arg(dir));
    }
    return Outcome::success();
}

} // namespace brain

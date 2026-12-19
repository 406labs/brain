#pragma once

#include "brain/result.h"

#include <QString>

namespace brain {

// Where Brain keeps its files. A value type: resolve it once and pass it along.
class Paths
{
public:
    // BRAIN_DATA_DIR and BRAIN_CACHE_DIR if set; otherwise the platform's per-user data and cache
    // locations with a `Brain` folder (no organisation folder). Does not touch the disk.
    static Paths fromEnvironment();

    Paths(const QString &dataDir, const QString &cacheDir);

    QString dataDir() const { return m_dataDir; }
    QString cacheDir() const { return m_cacheDir; }
    QString databasePath() const; // <data>/brain.db
    QString backupsDir() const;   // <data>/backups

    // Folders are created when something is first written, never just by asking for a path.
    Outcome ensureDataDir() const;
    Outcome ensureCacheDir() const;
    Outcome ensureBackupsDir() const;

    // Creates `dir` with permissions 0700 if it does not exist. An existing folder is left as it is.
    static Outcome ensureDir(const QString &dir);

private:
    QString m_dataDir;
    QString m_cacheDir;
};

} // namespace brain

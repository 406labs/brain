#pragma once

#include "brain/clock.h"
#include "brain/database.h"
#include "brain/paths.h"
#include "brain/result.h"

#include <QList>
#include <QString>

namespace brain {

struct BackupInfo
{
    QString path;
    QString fileName;  // brain-<UTC timestamp>.db, or ...-<n>.db for a later one in the same second
    QString createdAt; // from the file name, in the stored time format
    qint64 bytes = 0;
};

// Snapshots of the database in <data>/backups.
class Backup
{
public:
    // Backups kept after create(); older ones are removed.
    static constexpr int KeepCount = 10;

    // Works on a read-only or a read-write Database. It must not be inside a transaction.
    Backup(Database &db, const Paths &paths, const Clock &clock = SystemClock::instance());

    // Copies the database with SQLite's online backup API, so other connections may keep
    // writing: the copy is one consistent moment. The copy is checked with PRAGMA integrity_check
    // and only then given its final name; a copy that fails the check is deleted and nothing else
    // is touched. After a good backup the oldest ones beyond KeepCount are removed. Only files
    // named like a backup are ever removed, and never the one just made.
    //
    // A backup is a single self-contained file (rollback-journal mode, no -wal or -shm).
    Result<BackupInfo> create();

    // Newest first. Files in the folder that are not named like a backup are ignored.
    Result<QList<BackupInfo>> list() const;

    // PRAGMA integrity_check on a backup file, opened read-only.
    static Outcome verify(const QString &path);

private:
    Database &m_db;
    Paths m_paths;
    const Clock *m_clock;
};

} // namespace brain

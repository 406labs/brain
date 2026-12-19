#include "brain/backup.h"

#include "internal_p.h"
#include "sqliteutil_p.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QThread>

#include <sqlite3.h>

#include <algorithm>

namespace brain {

namespace {

const QString kNameFormat = QStringLiteral("yyyyMMdd'T'HHmmss'Z'");

struct ParsedName
{
    QString stamp; // 20261218T140322Z; sorts in time order
    int sequence = 1;
};

std::optional<ParsedName> parseName(const QString &fileName)
{
    static const QRegularExpression re(QStringLiteral("\\Abrain-(\\d{8}T\\d{6}Z)(?:-(\\d{1,6}))?\\.db\\z"));
    const QRegularExpressionMatch match = re.match(fileName);
    if (!match.hasMatch())
        return std::nullopt;
    ParsedName parsed;
    parsed.stamp = match.captured(1);
    if (!match.captured(2).isEmpty())
        parsed.sequence = match.captured(2).toInt();
    if (parsed.sequence < 1)
        return std::nullopt;
    return parsed;
}

QString fileNameFor(const ParsedName &name)
{
    return name.sequence <= 1 ? QStringLiteral("brain-%1.db").arg(name.stamp)
                              : QStringLiteral("brain-%1-%2.db").arg(name.stamp).arg(name.sequence);
}

QString isoFromStamp(const QString &stamp)
{
    // 20261218T140322Z -> 2026-12-18T14:03:22Z
    return QStringLiteral("%1-%2-%3T%4:%5:%6Z")
        .arg(stamp.mid(0, 4), stamp.mid(4, 2), stamp.mid(6, 2), stamp.mid(9, 2), stamp.mid(11, 2), stamp.mid(13, 2));
}

struct Listed
{
    ParsedName name;
    BackupInfo info;
};

// Newest first.
QList<Listed> listBackups(const QString &dir)
{
    QList<Listed> out;
    const QFileInfoList files = QDir(dir).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoSymLinks);
    for (const QFileInfo &file : files) {
        const auto parsed = parseName(file.fileName());
        if (!parsed)
            continue;
        Listed listed;
        listed.name = *parsed;
        listed.info.path = file.absoluteFilePath();
        listed.info.fileName = file.fileName();
        listed.info.createdAt = isoFromStamp(parsed->stamp);
        listed.info.bytes = file.size();
        out << listed;
    }
    std::sort(out.begin(), out.end(), [](const Listed &a, const Listed &b) {
        if (a.name.stamp != b.name.stamp)
            return a.name.stamp > b.name.stamp;
        return a.name.sequence > b.name.sequence;
    });
    return out;
}

bool isBusy(int rc)
{
    const int primary = rc & 0xff;
    return primary == SQLITE_BUSY || primary == SQLITE_LOCKED;
}

// Copies `source` into a new file at `path`, leaves it as a single checked file, and closes it.
Outcome copyAndCheck(sqlite3 *source, const QString &path, int busyTimeoutMs)
{
    sqlite3 *dest = nullptr;
    int rc = sqlite3_open_v2(path.toUtf8().constData(), &dest, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        const QString detail = dest ? QString::fromUtf8(sqlite3_errmsg(dest)) : QStringLiteral("out of memory");
        sqlite3_close(dest);
        return Outcome::error(QStringLiteral("cannot create the backup file %1: %2").arg(path, detail));
    }
    sqlite3_extended_result_codes(dest, 1);

    Outcome result = Outcome::success();
    sqlite3_backup *backup = sqlite3_backup_init(dest, "main", source, "main");
    if (!backup) {
        result = Outcome::error(QStringLiteral("cannot start the backup: %1").arg(QString::fromUtf8(sqlite3_errmsg(dest))));
    } else {
        QElapsedTimer timer;
        timer.start();
        for (;;) {
            rc = sqlite3_backup_step(backup, -1);
            if (rc == SQLITE_DONE)
                break;
            if (rc == SQLITE_OK)
                continue;
            if (isBusy(rc) && timer.elapsed() < busyTimeoutMs) {
                QThread::msleep(10);
                continue;
            }
            break;
        }
        const int finished = sqlite3_backup_finish(backup);
        if (rc != SQLITE_DONE) {
            result = isBusy(rc) ? Outcome::busy(QStringLiteral("the database is busy; no backup was made"))
                                : Outcome::error(QStringLiteral("the backup failed: %1")
                                                     .arg(QString::fromUtf8(sqlite3_errstr(rc))));
        } else if (finished != SQLITE_OK) {
            result = Outcome::error(
                QStringLiteral("the backup failed: %1").arg(QString::fromUtf8(sqlite3_errmsg(dest))));
        }
    }

    if (result) {
        // The copy carries the source's WAL setting. A backup should be one file that can be
        // copied anywhere on its own, so switch it to a rollback journal before checking it.
        rc = sqlite3_exec(dest, "PRAGMA journal_mode = DELETE", nullptr, nullptr, nullptr);
        if (rc != SQLITE_OK) {
            result = Outcome::error(QStringLiteral("cannot finish the backup file: %1")
                                        .arg(QString::fromUtf8(sqlite3_errmsg(dest))));
        }
    }
    if (result)
        result = detail::integrityCheck(dest);

    if (sqlite3_close(dest) != SQLITE_OK && result)
        result = Outcome::error(QStringLiteral("cannot close the backup file %1").arg(path));
    return result;
}

void removeWithSideFiles(const QString &path)
{
    QFile::remove(path);
    QFile::remove(path + QStringLiteral("-wal"));
    QFile::remove(path + QStringLiteral("-shm"));
    QFile::remove(path + QStringLiteral("-journal"));
}

} // namespace

Backup::Backup(Database &db, const Paths &paths, const Clock &clock) : m_db(db), m_paths(paths), m_clock(&clock) {}

Result<BackupInfo> Backup::create()
{
    if (!m_db.isOpen())
        return Outcome::error(QStringLiteral("the database is not open"));
    if (m_db.inTransaction())
        return Outcome::error(QStringLiteral("a backup cannot be made inside a transaction"));
    BRAIN_TRY(m_paths.ensureBackupsDir());

    const QString dir = m_paths.backupsDir();
    // Name allocation, partial-file cleanup and retention share a directory
    // across the window, CLI and workers, even on read-only DB connections.
    QLockFile lock(dir + QStringLiteral("/.brain-backup.lock"));
    lock.setStaleLockTime(0);
    QElapsedTimer wait;
    wait.start();
    while (!lock.tryLock()) {
        if (lock.error() != QLockFile::LockFailedError)
            return Outcome::error(QStringLiteral("cannot lock the backup folder"));
        if (wait.elapsed() >= m_db.busyTimeoutMs())
            return Outcome::busy(QStringLiteral("another backup is in progress"));
        QThread::msleep(10);
    }
    ParsedName name;
    name.stamp = m_clock->now().toUTC().toString(kNameFormat);
    for (const Listed &existing : listBackups(dir)) {
        // A second backup in the same second gets the next number, so names stay in time order.
        if (existing.name.stamp == name.stamp)
            name.sequence = std::max(name.sequence, existing.name.sequence + 1);
    }
    const QString fileName = fileNameFor(name);
    const QString finalPath = dir + QLatin1Char('/') + fileName;
    // Not named like a backup until it has passed the check.
    const QString partialPath = dir + QStringLiteral("/.") + fileName + QStringLiteral(".partial");
    removeWithSideFiles(partialPath);

    const Outcome copied = copyAndCheck(m_db.handle(), partialPath, m_db.busyTimeoutMs());
    if (!copied) {
        removeWithSideFiles(partialPath);
        if (copied.isBusy())
            return copied;
        return Outcome::error(QStringLiteral("no backup was made: %1").arg(copied.message()));
    }
    if (!QFile::setPermissions(partialPath, QFile::ReadOwner | QFile::WriteOwner)) {
        removeWithSideFiles(partialPath);
        return Outcome::error(QStringLiteral("cannot protect the backup file"));
    }
    if (QFileInfo::exists(finalPath) || !QFile::rename(partialPath, finalPath)) {
        removeWithSideFiles(partialPath);
        return Outcome::error(QStringLiteral("cannot write the backup file %1").arg(finalPath));
    }

    BackupInfo made;
    made.path = finalPath;
    made.fileName = fileName;
    made.createdAt = isoFromStamp(name.stamp);
    made.bytes = QFileInfo(finalPath).size();

    // Retention. The new backup always stays, even if the clock says older ones are newer.
    int kept = 1;
    for (const Listed &existing : listBackups(dir)) {
        if (existing.info.fileName == fileName)
            continue;
        if (kept < KeepCount)
            ++kept;
        else
            QFile::remove(existing.info.path);
    }
    return made;
}

Result<QList<BackupInfo>> Backup::list() const
{
    QList<BackupInfo> out;
    for (const Listed &listed : listBackups(m_paths.backupsDir()))
        out << listed.info;
    return out;
}

Outcome Backup::verify(const QString &path)
{
    if (!QFileInfo(path).isFile())
        return Outcome::notFound(QStringLiteral("there is no backup at %1").arg(path));

    sqlite3 *db = nullptr;
    const int rc = sqlite3_open_v2(path.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr);
    if (rc != SQLITE_OK) {
        const QString detail = db ? QString::fromUtf8(sqlite3_errmsg(db)) : QStringLiteral("out of memory");
        sqlite3_close(db);
        return Outcome::error(QStringLiteral("cannot open %1: %2").arg(path, detail));
    }
    const Outcome checked = detail::integrityCheck(db);
    sqlite3_close(db);
    if (checked || checked.isBusy())
        return checked;
    return Outcome::error(QStringLiteral("%1 is not a usable backup: %2").arg(path, checked.message()));
}

} // namespace brain

#pragma once

#include "brain/result.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <optional>

struct sqlite3;
struct sqlite3_stmt;

namespace brain {

class Database;

// A prepared statement. Values only ever reach SQL through bind(); never build SQL from input.
//
// A statement that failed to prepare is still safe to use: binds do nothing, next() returns
// false and outcome() carries the error. So the usual shape is bind, step, then check once.
class Statement
{
public:
    Statement() = default;
    ~Statement();
    Statement(Statement &&other) noexcept;
    Statement &operator=(Statement &&other) noexcept;
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;

    bool isValid() const { return m_stmt != nullptr; }

    // Parameters are numbered from 1, as in SQLite (?1, ?2, ...).
    Statement &bind(int index, const QString &value); // always TEXT; a null QString binds ''
    Statement &bind(int index, int value);
    Statement &bind(int index, qint64 value);
    Statement &bind(int index, double value);
    Statement &bindBlob(int index, const QByteArray &value);
    Statement &bindNull(int index);
    Statement &bindNullable(int index, const std::optional<QString> &value);
    Statement &bindNullable(int index, const std::optional<int> &value);

    // Steps to the next row. False when there are no more rows or on error; check failed().
    bool next();
    // Runs to completion and discards any rows. True on success.
    bool run();
    // Makes the statement reusable and clears its bindings.
    void reset();

    bool failed() const;
    // Success, Busy (the busy timeout ran out) or Error with SQLite's message.
    Outcome outcome() const;

    // Columns are numbered from 0. Only valid after next() returned true.
    int columnCount() const;
    bool isNull(int column) const;
    QString text(int column) const;
    std::optional<QString> optText(int column) const;
    int intValue(int column) const;
    qint64 int64Value(int column) const;
    std::optional<int> optInt(int column) const;
    double doubleValue(int column) const;
    QByteArray blob(int column) const;

private:
    friend class Database;
    Statement(sqlite3 *db, sqlite3_stmt *stmt, int rc, const QString &error);
    void finalize();
    void noteBind(int rc);

    sqlite3 *m_db = nullptr;
    sqlite3_stmt *m_stmt = nullptr;
    int m_rc = 0; // last SQLite result code that was an error, else 0
    bool m_done = false; // ran to completion; next() stays false until reset()
    QString m_error;
};

// One SQLite connection. Not shared between threads: every thread and process opens its own.
class Database
{
public:
    enum class Mode {
        ReadWrite, // creates the file and its folder, sets WAL, migrates to the latest schema
        // Never creates the database, never migrates it, never changes its content.
        // One caveat that is SQLite's, not ours: if the -wal and -shm side files are missing (no
        // other connection is open), SQLite creates them next to the database, and the open fails
        // with a clear error if the folder is not writable.
        ReadOnly,
        // ReadOnly for another app's database: no Brain schema is expected in it.
        Foreign,
    };

    struct Options
    {
        Mode mode = Mode::ReadWrite;
        // How long to wait for another connection's lock before giving up with Busy.
        int busyTimeoutMs = 3000;
    };

    enum class TransactionMode {
        Immediate, // takes the write lock up front; use for anything that writes
        Deferred,  // a consistent read snapshot
    };

    // The schema version this build creates and understands.
    static int latestSchemaVersion();

    Database();
    ~Database();
    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;

    // ReadWrite: fails without changing the file if it is not a Brain database or its schema is newer
    // than this build understands. ReadOnly: also fails if the file is missing or its schema is older.
    Outcome open(const QString &path, const Options &options);
    Outcome open(const QString &path) { return open(path, Options()); }
    void close();

    bool isOpen() const { return m_db != nullptr; }
    bool isReadOnly() const { return m_options.mode != Mode::ReadWrite; }
    QString path() const { return m_path; }
    int busyTimeoutMs() const { return m_options.busyTimeoutMs; }

    // PRAGMA user_version of the open database.
    Result<int> schemaVersion();
    // Changes made by other connections since the last observation.
    Result<int> dataVersion();

    // PRAGMA integrity_check: Ok, or Error with what SQLite found. Reads the whole file.
    Outcome integrityCheck();

    // The SQL must be a constant or built only from constants and placeholders.
    Statement prepare(QByteArrayView sql);

    // Runs constant SQL without parameters (several statements allowed). Not for anything with input.
    Outcome exec(const char *sql);

    Outcome begin(TransactionMode mode = TransactionMode::Immediate);
    Outcome commit();
    void rollback();
    bool inTransaction() const;

    // Rows changed by the last INSERT, UPDATE or DELETE on this connection.
    qint64 changes() const;

    // For brain-core itself (backup API). Nothing outside the library should need it.
    sqlite3 *handle() const { return m_db; }

private:
    Outcome fail(const QString &what);
    Outcome openReadWrite();
    Outcome openReadOnly();
    Outcome runBusyRetrying(const char *sql);
    Outcome readPragmaInt(const char *sql, int *value);

    sqlite3 *m_db = nullptr;
    QString m_path;
    Options m_options;
};

// Rolls back on destruction unless committed. Statements used inside must be finished or
// destroyed before commit().
class Transaction
{
public:
    explicit Transaction(Database &db, Database::TransactionMode mode = Database::TransactionMode::Immediate);
    ~Transaction();
    Transaction(const Transaction &) = delete;
    Transaction &operator=(const Transaction &) = delete;

    // The result of BEGIN. If this is not ok, nothing was started.
    const Outcome &status() const { return m_status; }
    bool isActive() const { return m_active; }

    Outcome commit();
    void rollback();

private:
    Database &m_db;
    Outcome m_status;
    bool m_active = false;
    bool m_nested = false;
};

} // namespace brain

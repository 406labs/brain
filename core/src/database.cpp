#include "brain/database.h"
#include <QStringDecoder>

#include "brain/paths.h"
#include "migrations_p.h"
#include "sqliteutil_p.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include <sqlite3.h>

namespace brain {

namespace {

bool isBusy(int rc)
{
    const int primary = rc & 0xff;
    return primary == SQLITE_BUSY || primary == SQLITE_LOCKED;
}

QString busyMessage()
{
    return QStringLiteral("the database is busy (another Brain process is writing); try again");
}

Outcome outcomeFor(int rc, const QString &detail)
{
    if (rc == SQLITE_OK)
        return Outcome::success();
    if (isBusy(rc))
        return Outcome::busy(busyMessage());
    if ((rc & 0xff) == SQLITE_READONLY)
        return Outcome::error(QStringLiteral("the database is read-only"));
    return Outcome::error(detail.isEmpty() ? QStringLiteral("database error %1").arg(rc) : detail);
}

} // namespace

// ---- Statement -------------------------------------------------------------------------------

Statement::Statement(sqlite3 *db, sqlite3_stmt *stmt, int rc, const QString &error)
    : m_db(db), m_stmt(stmt), m_rc(rc), m_error(error)
{
}

Statement::~Statement()
{
    finalize();
}

Statement::Statement(Statement &&other) noexcept
    : m_db(other.m_db), m_stmt(other.m_stmt), m_rc(other.m_rc), m_done(other.m_done),
      m_error(std::move(other.m_error))
{
    other.m_db = nullptr;
    other.m_stmt = nullptr;
}

Statement &Statement::operator=(Statement &&other) noexcept
{
    if (this != &other) {
        finalize();
        m_db = other.m_db;
        m_stmt = other.m_stmt;
        m_rc = other.m_rc;
        m_done = other.m_done;
        m_error = std::move(other.m_error);
        other.m_db = nullptr;
        other.m_stmt = nullptr;
    }
    return *this;
}

void Statement::finalize()
{
    if (m_stmt) {
        sqlite3_finalize(m_stmt);
        m_stmt = nullptr;
    }
}

void Statement::noteBind(int rc)
{
    if (rc != SQLITE_OK && m_rc == 0) {
        m_rc = rc;
        m_error = m_db ? QString::fromUtf8(sqlite3_errmsg(m_db)) : QStringLiteral("bind failed");
    }
}

Statement &Statement::bind(int index, const QString &value)
{
    if (m_stmt) {
        const QByteArray utf8 = value.toUtf8();
        // Never pass a null pointer: that would bind NULL instead of the empty string.
        noteBind(sqlite3_bind_text(m_stmt, index, utf8.isNull() ? "" : utf8.constData(), int(utf8.size()),
                                   SQLITE_TRANSIENT));
    }
    return *this;
}

Statement &Statement::bind(int index, int value)
{
    if (m_stmt)
        noteBind(sqlite3_bind_int(m_stmt, index, value));
    return *this;
}

Statement &Statement::bind(int index, qint64 value)
{
    if (m_stmt)
        noteBind(sqlite3_bind_int64(m_stmt, index, value));
    return *this;
}

Statement &Statement::bind(int index, double value)
{
    if (m_stmt)
        noteBind(sqlite3_bind_double(m_stmt, index, value));
    return *this;
}

Statement &Statement::bindBlob(int index, const QByteArray &value)
{
    if (m_stmt) {
        noteBind(sqlite3_bind_blob(m_stmt, index, value.isNull() ? "" : value.constData(), int(value.size()),
                                   SQLITE_TRANSIENT));
    }
    return *this;
}

Statement &Statement::bindNull(int index)
{
    if (m_stmt)
        noteBind(sqlite3_bind_null(m_stmt, index));
    return *this;
}

Statement &Statement::bindNullable(int index, const std::optional<QString> &value)
{
    return value ? bind(index, *value) : bindNull(index);
}

Statement &Statement::bindNullable(int index, const std::optional<int> &value)
{
    return value ? bind(index, *value) : bindNull(index);
}

bool Statement::next()
{
    // Stepping a finished statement again would run it a second time.
    if (!m_stmt || m_rc != 0 || m_done)
        return false;
    const int rc = sqlite3_step(m_stmt);
    if (rc == SQLITE_ROW)
        return true;
    if (rc == SQLITE_DONE) {
        m_done = true;
    } else {
        m_rc = rc;
        m_error = QString::fromUtf8(sqlite3_errmsg(m_db));
    }
    // Releases the statement's locks; the bindings stay.
    sqlite3_reset(m_stmt);
    return false;
}

bool Statement::run()
{
    while (next()) { }
    return !failed();
}

void Statement::reset()
{
    if (m_stmt) {
        sqlite3_reset(m_stmt);
        sqlite3_clear_bindings(m_stmt);
        m_rc = 0;
        m_done = false;
        m_error.clear();
    }
}

bool Statement::failed() const
{
    return m_rc != 0 || !m_stmt;
}

Outcome Statement::outcome() const
{
    if (m_rc == 0 && m_stmt)
        return Outcome::success();
    if (m_rc == 0)
        return Outcome::error(QStringLiteral("statement was never prepared"));
    return outcomeFor(m_rc, m_error);
}

int Statement::columnCount() const
{
    return m_stmt ? sqlite3_column_count(m_stmt) : 0;
}

bool Statement::isNull(int column) const
{
    return !m_stmt || sqlite3_column_type(m_stmt, column) == SQLITE_NULL;
}

QString Statement::text(int column) const
{
    if (!m_stmt)
        return QString();
    const unsigned char *data = sqlite3_column_text(m_stmt, column);
    const int bytes = sqlite3_column_bytes(m_stmt, column);
    if (!data)
        return {};
    // A column is a string, not a file. Preserve a leading U+FEFF.
    QStringDecoder decode(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
    return decode(QByteArrayView(reinterpret_cast<const char *>(data), bytes));
}

std::optional<QString> Statement::optText(int column) const
{
    if (isNull(column))
        return std::nullopt;
    return text(column);
}

int Statement::intValue(int column) const
{
    return m_stmt ? sqlite3_column_int(m_stmt, column) : 0;
}

qint64 Statement::int64Value(int column) const
{
    return m_stmt ? sqlite3_column_int64(m_stmt, column) : 0;
}

std::optional<int> Statement::optInt(int column) const
{
    if (isNull(column))
        return std::nullopt;
    return intValue(column);
}

double Statement::doubleValue(int column) const
{
    return m_stmt ? sqlite3_column_double(m_stmt, column) : 0.0;
}

QByteArray Statement::blob(int column) const
{
    if (!m_stmt)
        return QByteArray();
    const void *data = sqlite3_column_blob(m_stmt, column);
    const int bytes = sqlite3_column_bytes(m_stmt, column);
    return data ? QByteArray(static_cast<const char *>(data), bytes) : QByteArray();
}

// ---- Database --------------------------------------------------------------------------------

int Database::latestSchemaVersion()
{
    return detail::migrations().back().version;
}

Database::Database() = default;

Database::~Database()
{
    close();
}

void Database::close()
{
    if (m_db) {
        // _v2 tolerates statements that are still alive; the handle is freed once they are gone.
        sqlite3_close_v2(m_db);
        m_db = nullptr;
    }
    m_path.clear();
}

Outcome Database::fail(const QString &what)
{
    const int rc = m_db ? sqlite3_extended_errcode(m_db) : SQLITE_ERROR;
    const QString detail = m_db ? QString::fromUtf8(sqlite3_errmsg(m_db)) : QString();
    const QString path = m_path;
    close();
    if (isBusy(rc))
        return Outcome::busy(QStringLiteral("%1 (%2): %3").arg(what, path, busyMessage()));
    return Outcome::error(detail.isEmpty() ? QStringLiteral("%1 (%2)").arg(what, path)
                                           : QStringLiteral("%1 (%2): %3").arg(what, path, detail));
}

Outcome Database::open(const QString &path, const Options &options)
{
    close();
    if (path.isEmpty())
        return Outcome::error(QStringLiteral("no database path given"));

    m_path = path;
    m_options = options;
    if (m_options.busyTimeoutMs < 0)
        m_options.busyTimeoutMs = 0;

    return m_options.mode == Mode::ReadWrite ? openReadWrite() : openReadOnly();
}

Outcome Database::readPragmaInt(const char *sql, int *value)
{
    Statement st = prepare(sql);
    if (st.next()) {
        *value = st.intValue(0);
        return Outcome::success();
    }
    return st.failed() ? st.outcome() : Outcome::error(QStringLiteral("pragma returned nothing"));
}

Outcome Database::runBusyRetrying(const char *sql)
{
    // Switching the journal mode takes locks without going through the busy handler, so wait
    // here instead. The deadline is the same busy timeout.
    QElapsedTimer timer;
    timer.start();
    for (;;) {
        const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, nullptr);
        if (rc == SQLITE_OK)
            return Outcome::success();
        if (!isBusy(rc) || timer.elapsed() >= m_options.busyTimeoutMs)
            return outcomeFor(rc, QString::fromUtf8(sqlite3_errmsg(m_db)));
        QThread::msleep(5);
    }
}

Outcome Database::openReadWrite()
{
    const QString folder = QFileInfo(m_path).absolutePath();
    const Outcome dir = Paths::ensureDir(folder);
    if (!dir) {
        close();
        return dir;
    }

    int rc = sqlite3_open_v2(m_path.toUtf8().constData(), &m_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                             nullptr);
    if (rc != SQLITE_OK)
        return fail(QStringLiteral("cannot open the database"));
    sqlite3_extended_result_codes(m_db, 1);
    sqlite3_busy_timeout(m_db, m_options.busyTimeoutMs);
    if (detail::registerSqlFunctions(m_db) != SQLITE_OK)
        return fail(QStringLiteral("cannot set up the database connection"));

    // Decide whether this file is ours before changing anything in it.
    const int latest = latestSchemaVersion();
    int version = 0;
    for (;;) {
        Outcome read = readPragmaInt("PRAGMA user_version", &version);
        if (!read)
            return fail(QStringLiteral("cannot read the database"));
        if (version != 0)
            break;

        int objects = 0;
        read = readPragmaInt("SELECT count(*) FROM sqlite_master", &objects);
        if (!read)
            return fail(QStringLiteral("cannot read the database"));
        // Another process may have created the schema between the two reads; look again.
        int again = 0;
        read = readPragmaInt("PRAGMA user_version", &again);
        if (!read)
            return fail(QStringLiteral("cannot read the database"));
        if (again != 0)
            continue;
        if (objects > 0) {
            const QString path = m_path;
            close();
            return Outcome::error(
                QStringLiteral("%1 is not a Brain database; it was left untouched").arg(path));
        }
        break;
    }

    if (version > latest) {
        const QString path = m_path;
        close();
        return Outcome::error(QStringLiteral("%1 has schema version %2, which is newer than this version of "
                                             "Brain understands (%3); update Brain. Nothing was changed")
                                  .arg(path)
                                  .arg(version)
                                  .arg(latest));
    }
    if (version > 0) {
        int applicationId = 0;
        const Outcome read = readPragmaInt("PRAGMA application_id", &applicationId);
        if (!read)
            return fail(QStringLiteral("cannot read the database"));
        if (applicationId != detail::kApplicationId) {
            const QString path = m_path;
            close();
            return Outcome::error(
                QStringLiteral("%1 is not a Brain database; it was left untouched").arg(path));
        }
    }

    Outcome pragma = runBusyRetrying("PRAGMA journal_mode = WAL");
    if (pragma) {
        QString mode;
        {
            Statement st = prepare("PRAGMA journal_mode");
            if (st.next())
                mode = st.text(0);
        }
        if (mode.compare(QLatin1String("wal"), Qt::CaseInsensitive) != 0) {
            const QString path = m_path;
            close();
            return Outcome::error(
                QStringLiteral("cannot switch %1 to WAL mode; is it on a network drive?").arg(path));
        }
    }
    if (pragma)
        pragma = runBusyRetrying("PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON;");
    if (!pragma) {
        close();
        return pragma;
    }

    const Outcome migrated = detail::applyMigrations(m_db, detail::migrations());
    if (!migrated) {
        close();
        return migrated;
    }
    return Outcome::success();
}

Outcome Database::openReadOnly()
{
    // Checked first so a missing file is reported as such and nothing gets created.
    if (!QFileInfo::exists(m_path)) {
        const QString path = m_path;
        close();
        return Outcome::notFound(QStringLiteral("there is no Brain database at %1").arg(path));
    }

    const int rc = sqlite3_open_v2(m_path.toUtf8().constData(), &m_db, SQLITE_OPEN_READONLY, nullptr);
    if (rc != SQLITE_OK)
        return fail(QStringLiteral("cannot open the database read-only"));
    sqlite3_extended_result_codes(m_db, 1);
    sqlite3_busy_timeout(m_db, m_options.busyTimeoutMs);
    if (detail::registerSqlFunctions(m_db) != SQLITE_OK)
        return fail(QStringLiteral("cannot set up the database connection"));

    // Belt and braces on top of SQLITE_OPEN_READONLY.
    sqlite3_exec(m_db, "PRAGMA query_only = ON", nullptr, nullptr, nullptr);
    if (m_options.mode == Mode::Foreign)
        return Outcome::success();

    int version = 0;
    if (!readPragmaInt("PRAGMA user_version", &version))
        return fail(QStringLiteral("cannot read the database"));

    const int latest = latestSchemaVersion();
    if (version != latest) {
        const QString path = m_path;
        close();
        if (version > latest) {
            return Outcome::error(QStringLiteral("%1 has schema version %2, which is newer than this version "
                                                 "of Brain understands (%3); update Brain")
                                      .arg(path)
                                      .arg(version)
                                      .arg(latest));
        }
        return Outcome::error(QStringLiteral("%1 has schema version %2, older than the version this Brain "
                                             "needs (%3); a read-only connection does not migrate. Run a "
                                             "Brain command that writes to upgrade it")
                                  .arg(path)
                                  .arg(version)
                                  .arg(latest));
    }

    int applicationId = 0;
    if (!readPragmaInt("PRAGMA application_id", &applicationId))
        return fail(QStringLiteral("cannot read the database"));
    if (applicationId != detail::kApplicationId) {
        const QString path = m_path;
        close();
        return Outcome::error(QStringLiteral("%1 is not a Brain database").arg(path));
    }

    return Outcome::success();
}

Result<int> Database::dataVersion()
{
    auto version = prepare("PRAGMA data_version");
    if (!version.next())
        return version.outcome();
    return version.intValue(0);
}

Result<int> Database::schemaVersion()
{
    if (!m_db)
        return Outcome::error(QStringLiteral("the database is not open"));
    int version = 0;
    const Outcome read = readPragmaInt("PRAGMA user_version", &version);
    if (!read)
        return read;
    return version;
}

Outcome Database::integrityCheck()
{
    return detail::integrityCheck(m_db);
}

Statement Database::prepare(QByteArrayView sql)
{
    if (!m_db)
        return Statement(nullptr, nullptr, SQLITE_MISUSE, QStringLiteral("the database is not open"));

    sqlite3_stmt *stmt = nullptr;
    const int rc = sqlite3_prepare_v2(m_db, sql.data(), int(sql.size()), &stmt, nullptr);
    if (rc != SQLITE_OK)
        return Statement(m_db, nullptr, rc, QString::fromUtf8(sqlite3_errmsg(m_db)));
    if (!stmt)
        return Statement(m_db, nullptr, SQLITE_ERROR, QStringLiteral("empty SQL statement"));
    return Statement(m_db, stmt, 0, QString());
}

Outcome Database::exec(const char *sql)
{
    if (!m_db)
        return Outcome::error(QStringLiteral("the database is not open"));
    const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, nullptr);
    return outcomeFor(rc, rc == SQLITE_OK ? QString() : QString::fromUtf8(sqlite3_errmsg(m_db)));
}

Outcome Database::begin(TransactionMode mode)
{
    if (isReadOnly() && mode == TransactionMode::Immediate)
        return Outcome::error(QStringLiteral("the database is read-only"));
    return exec(mode == TransactionMode::Immediate ? "BEGIN IMMEDIATE" : "BEGIN");
}

Outcome Database::commit()
{
    return exec("COMMIT");
}

void Database::rollback()
{
    if (inTransaction())
        sqlite3_exec(m_db, "ROLLBACK", nullptr, nullptr, nullptr);
}

bool Database::inTransaction() const
{
    return m_db && sqlite3_get_autocommit(m_db) == 0;
}

qint64 Database::changes() const
{
    return m_db ? sqlite3_changes64(m_db) : 0;
}

// ---- Transaction -----------------------------------------------------------------------------

Transaction::Transaction(Database &db, Database::TransactionMode mode) : m_db(db), m_status(), m_nested(db.inTransaction())
{
    m_status = m_nested ? db.exec("SAVEPOINT brain_inner") : db.begin(mode);
    m_active = m_status.ok();
}

Transaction::~Transaction()
{
    rollback();
}

Outcome Transaction::commit()
{
    if (!m_active)
        return m_status.ok() ? Outcome::error(QStringLiteral("the transaction is not active")) : m_status;
    const Outcome committed = m_nested ? m_db.exec("RELEASE brain_inner") : m_db.commit();
    if (committed)
        m_active = false;
    return committed;
}

void Transaction::rollback()
{
    if (m_active) {
        if (m_nested)
            (void)m_db.exec("ROLLBACK TO brain_inner; RELEASE brain_inner");
        else
            m_db.rollback();
        m_active = false;
    }
}

} // namespace brain

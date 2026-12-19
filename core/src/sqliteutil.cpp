#include "sqliteutil_p.h"

#include "searchterms_p.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <sqlite3.h>

namespace brain::detail {

namespace {

QString textArgument(sqlite3_value *value)
{
    const unsigned char *data = sqlite3_value_text(value);
    const int bytes = sqlite3_value_bytes(value);
    return data ? QString::fromUtf8(reinterpret_cast<const char *>(data), bytes) : QString();
}

void foldFunction(sqlite3_context *context, int, sqlite3_value **arguments)
{
    if (sqlite3_value_type(arguments[0]) == SQLITE_NULL) {
        sqlite3_result_null(context);
        return;
    }
    const unsigned char *data = sqlite3_value_text(arguments[0]);
    const int bytes = sqlite3_value_bytes(arguments[0]);
    if (!data) {
        sqlite3_result_text(context, "", 0, SQLITE_STATIC);
        return;
    }

    // Most text is ASCII, where folding is lowercasing and needs no conversion.
    bool ascii = true;
    for (int i = 0; i < bytes && ascii; ++i)
        ascii = data[i] < 0x80;

    QByteArray folded;
    if (ascii) {
        folded = QByteArray(reinterpret_cast<const char *>(data), bytes).toLower();
    } else {
        folded = caseFold(QString::fromUtf8(reinterpret_cast<const char *>(data), bytes)).toUtf8();
    }
    sqlite3_result_text64(context, folded.constData(), sqlite3_uint64(folded.size()), SQLITE_TRANSIENT,
                          SQLITE_UTF8);
}

void hasWordFunction(sqlite3_context *context, int, sqlite3_value **arguments)
{
    if (sqlite3_value_type(arguments[0]) == SQLITE_NULL || sqlite3_value_type(arguments[1]) == SQLITE_NULL) {
        sqlite3_result_int(context, 0);
        return;
    }
    const QString text = textArgument(arguments[0]);
    const QString term = textArgument(arguments[1]);
    sqlite3_result_int(context, containsWord(text, term) ? 1 : 0);
}

} // namespace

int registerSqlFunctions(sqlite3 *db)
{
    // DIRECTONLY: usable from our queries, never from a trigger or view inside a database file.
    const int flags = SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_DIRECTONLY;
    int rc = sqlite3_create_function_v2(db, "brain_fold", 1, flags, nullptr, foldFunction, nullptr, nullptr,
                                        nullptr);
    if (rc == SQLITE_OK) {
        rc = sqlite3_create_function_v2(db, "brain_has_word", 2, flags, nullptr, hasWordFunction, nullptr,
                                        nullptr, nullptr);
    }
    return rc;
}

Outcome integrityCheck(sqlite3 *db)
{
    if (!db)
        return Outcome::error(QStringLiteral("the database is not open"));

    sqlite3_stmt *stmt = nullptr;
    int rc = sqlite3_prepare_v2(db, "PRAGMA integrity_check(20)", -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        const QString detail = QString::fromUtf8(sqlite3_errmsg(db));
        sqlite3_finalize(stmt);
        return Outcome::error(QStringLiteral("the integrity check could not run: %1").arg(detail));
    }

    QStringList findings;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(stmt, 0);
        findings << (text ? QString::fromUtf8(reinterpret_cast<const char *>(text)) : QString());
    }
    const QString detail = rc == SQLITE_DONE ? QString() : QString::fromUtf8(sqlite3_errmsg(db));
    sqlite3_finalize(stmt);

    const int primary = rc & 0xff;
    if (primary == SQLITE_BUSY || primary == SQLITE_LOCKED)
        return Outcome::busy(QStringLiteral("the database is busy; the integrity check did not run"));
    if (rc != SQLITE_DONE)
        return Outcome::error(QStringLiteral("the integrity check failed: %1").arg(detail));
    if (findings.size() == 1 && findings.first() == QLatin1String("ok"))
        return Outcome::success();
    if (findings.isEmpty())
        return Outcome::error(QStringLiteral("the integrity check returned nothing"));
    return Outcome::error(QStringLiteral("the database is damaged: %1").arg(findings.join(QStringLiteral("; "))));
}

} // namespace brain::detail

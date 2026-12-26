#include "brain/t3threads.h"

#include "brain/database.h"

#include <QDir>
#include <QFileInfo>

namespace brain::t3
{
namespace
{
// A hook waits for this, so a busy database is skipped rather than waited for.
constexpr int kBusyMs = 20;

// This layout belongs to T3 Code and can change with any update. A query that no longer fits fails
// to prepare, and the caller sees an unknown thread. The CASE expression is the one T3 indexes.
constexpr char kThread[] =
    "SELECT DISTINCT thread_id FROM orchestration_v2_projection_provider_threads WHERE driver=?1 AND "
    "CASE WHEN json_valid(payload_json) THEN json_extract(payload_json, '$.nativeThreadRef.nativeId') END=?2 "
    "AND thread_id IS NOT NULL LIMIT 2";

Outcome openT3(Database &db)
{
    return db.open(databasePath(), {Database::Mode::Foreign, kBusyMs});
}
} // namespace

QString databasePath()
{
    const auto home = qEnvironmentVariable("T3CODE_HOME").trimmed();
    return (home.isEmpty() ? QDir::homePath() + "/.t3" : home) + "/userdata/statev2.sqlite";
}

QString threadFor(const QString &driver, const QString &session)
{
    Database db;
    if (driver.isEmpty() || session.isEmpty() || !openT3(db))
        return {};
    auto q = db.prepare(kThread);
    if (!q.bind(1, driver).bind(2, session).next())
        return {};
    const auto thread = q.text(0);
    // Two threads for one session say nothing about who started this one.
    return q.next() || q.failed() ? QString() : thread;
}

QString status()
{
    if (!QFileInfo::exists(databasePath()))
        return "not found";
    Database db;
    if (const auto opened = openT3(db); !opened)
        return opened.message();
    auto q = db.prepare(kThread);
    q.bind(1, QStringLiteral("codex")).bind(2, QStringLiteral("none")).next();
    return q.failed() ? q.outcome().message() : QStringLiteral("ok");
}
} // namespace brain::t3

#include <brain/recallstats.h>
#include "internal_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <brain/ids.h>
#include <brain/store.h>

namespace brain
{
namespace
{
const QString kEnabledKey = QStringLiteral("stats/enabled");
// Days of hook events with nobody ingesting them stay well under this.
constexpr qint64 kQueueLimit = 1024 * 1024;
constexpr int kIdsPerEvent = 50;
// More than any hook or lookup prints. A larger number in the queue is damage, not recall.
constexpr qint64 kBytesPerEvent = 4 * 1024 * 1024;
// Notes are mostly English prose with ids and paths, which tokenizers split at about this rate.
constexpr double kBytesPerToken = 3.5;

std::optional<RecallTrigger> parseTrigger(const QString &text)
{
    if (text == "session")
        return RecallTrigger::Session;
    if (text == "prompt")
        return RecallTrigger::Prompt;
    if (text == "explicit")
        return RecallTrigger::Explicit;
    return std::nullopt;
}

QString dayOf(qint64 at)
{
    return QDateTime::fromSecsSinceEpoch(at).toLocalTime().date().toString(Qt::ISODate);
}

QString isoTime(qint64 at)
{
    return formatTime(QDateTime::fromSecsSinceEpoch(at, QTimeZone::UTC));
}

qint64 estimate(qint64 bytes)
{
    return qRound64(double(bytes) / kBytesPerToken);
}

void discard(const QString &queue)
{
    QFile::remove(queue);
    QFile::remove(queue + ".ingesting");
}
} // namespace

QString toText(RecallTrigger trigger)
{
    switch (trigger) {
    case RecallTrigger::Session:
        return QStringLiteral("session");
    case RecallTrigger::Prompt:
        return QStringLiteral("prompt");
    case RecallTrigger::Explicit:
        return QStringLiteral("explicit");
    }
    return {};
}

RecallStats::RecallStats(Database &db, Paths paths, const Clock &clock)
    : m_db(db), m_paths(std::move(paths)), m_clock(clock)
{
}

bool RecallStats::enabled(Database &db)
{
    const auto value = Store(db).setting(kEnabledKey, QStringLiteral("on"));
    return value && *value != QStringLiteral("off");
}

QString RecallStats::queuePath(const Paths &paths)
{
    // One queue per database, like the live recall socket.
    const auto key = QCryptographicHash::hash(paths.databasePath().toUtf8(), QCryptographicHash::Sha256).toHex();
    return paths.cacheDir() + "/recall-stats-" + QString::fromLatin1(key.left(12)) + ".jsonl";
}

bool RecallStats::enqueue(const Paths &paths, const RecallEvent &event)
{
    if (event.agent.isEmpty() || !paths.ensureCacheDir())
        return false;
    const auto queue = queuePath(paths);
    QLockFile lock(queue + ".lock");
    lock.setStaleLockTime(2000);
    // A hook can't wait for a slow ingest. Losing one count is better than a late prompt.
    if (!lock.tryLock(25))
        return false;
    QFile file(queue);
    if (file.size() > kQueueLimit)
        return false;
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
        return false;
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const QJsonArray line{event.at, event.agent, toText(event.trigger),
                          QJsonArray::fromStringList(event.ids.mid(0, kIdsPerEvent)), event.bytes};
    const auto bytes = QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
    return file.write(bytes) == bytes.size();
}

Result<int> RecallStats::ingest()
{
    const auto queue = queuePath(m_paths);
    const auto pending = queue + ".ingesting";
    // The window and `brain stats` can both ingest. The batch stays in one file until it is committed,
    // so whoever comes second must wait or it would count the same events again. Hooks never take
    // this lock.
    if (!m_paths.ensureCacheDir())
        return Outcome::error(QStringLiteral("cannot open the cache folder"));
    QLockFile reading(pending + ".lock");
    reading.setStaleLockTime(0);
    if (!reading.tryLock(2000))
        return Outcome::busy(QStringLiteral("recall statistics are being read"));
    if (!enabled(m_db)) {
        discard(queue);
        return 0;
    }
    {
        // Writers append under the same lock, so nothing lands in a file after we take it.
        QLockFile lock(queue + ".lock");
        lock.setStaleLockTime(2000);
        if (!lock.tryLock(2000))
            return Outcome::busy(QStringLiteral("recall statistics are being written"));
        if (QFile::exists(queue)) {
            if (!QFile::exists(pending)) {
                if (!QFile::rename(queue, pending))
                    return Outcome::error(QStringLiteral("cannot read the recall statistics queue"));
            } else {
                // A previous ingest failed. Keep its events and add the new ones.
                QFile from(queue), to(pending);
                if (!from.open(QIODevice::ReadOnly) || !to.open(QIODevice::WriteOnly | QIODevice::Append) ||
                    to.write(from.readAll()) < 0)
                    return Outcome::error(QStringLiteral("cannot read the recall statistics queue"));
                from.close();
                from.remove();
            }
        }
    }
    QFile file(pending);
    if (!file.exists())
        return 0;
    if (!file.open(QIODevice::ReadOnly))
        return Outcome::error(QStringLiteral("cannot read the recall statistics queue"));
    const auto lines = file.readAll().split('\n');
    file.close();

    static const QRegularExpression agentName(QStringLiteral("^[a-z0-9][a-z0-9_-]{0,31}$"));
    const qint64 latest = m_clock.now().toSecsSinceEpoch() + 86400;
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    // Switched off since the first look: its counts were just deleted and must not come back.
    if (!enabled(m_db)) {
        discard(queue);
        return 0;
    }
    auto count = m_db.prepare(
        "INSERT INTO recall_counts(memory_id, agent, trigger, count, first_at, last_at) "
        "SELECT ?1, ?2, ?3, 1, ?4, ?4 WHERE EXISTS (SELECT 1 FROM memories WHERE id = ?1) "
        "ON CONFLICT(memory_id, agent, trigger) DO UPDATE SET count = count + 1, "
        "first_at = min(first_at, excluded.first_at), last_at = max(last_at, excluded.last_at)");
    auto day = m_db.prepare(
        "INSERT INTO recall_days(day, agent, trigger, events, with_hits, hits, bytes) VALUES(?1, ?2, ?3, 1, ?4, ?5, ?6) "
        "ON CONFLICT(day, agent, trigger) DO UPDATE SET events = events + 1, "
        "with_hits = with_hits + excluded.with_hits, hits = hits + excluded.hits, bytes = bytes + excluded.bytes");
    int applied = 0;
    for (const auto &raw : lines) {
        // Anything malformed is skipped. The queue lives in a folder other programs can write to.
        const auto event = QJsonDocument::fromJson(raw).array();
        // Hooks from before sizes were counted wrote four fields. Theirs may still be queued.
        if (event.size() != 4 && event.size() != 5)
            continue;
        const auto bytes = std::clamp(qint64(event.at(4).toDouble()), qint64(0), kBytesPerEvent);
        const auto at = qint64(event.at(0).toDouble());
        const auto agent = event.at(1).toString();
        const auto trigger = parseTrigger(event.at(2).toString());
        if (at <= 0 || at > latest || !agentName.match(agent).hasMatch() || !trigger)
            continue;
        QSet<QString> seen;
        int hits = 0;
        for (const auto &value : event.at(3).toArray()) {
            const auto id = value.toString();
            if (seen.size() >= kIdsPerEvent || !ids::isMemoryId(id) || seen.contains(id))
                continue;
            seen.insert(id);
            count.reset();
            if (!count.bind(1, id).bind(2, agent).bind(3, toText(*trigger)).bind(4, at).run())
                return count.outcome();
            hits += m_db.changes() > 0;
        }
        day.reset();
        if (!day.bind(1, dayOf(at)).bind(2, agent).bind(3, toText(*trigger)).bind(4, hits ? 1 : 0).bind(5, hits)
                 .bind(6, bytes).run())
            return day.outcome();
        ++applied;
    }
    if (auto done = tx.commit(); !done)
        return done;
    // A crash between the commit and this removal counts the batch twice. That is rare, and
    // counts are a guide rather than a ledger.
    QFile::remove(pending);
    return applied;
}

Result<QJsonObject> RecallStats::report(int limit, int days, bool owner)
{
    limit = std::clamp(limit, 1, 200);
    days = std::clamp(days, 1, 365);
    const auto now = m_clock.now();
    const auto nowText = formatTime(now);
    const auto today = now.toLocalTime().date();
    const auto first = today.addDays(1 - days).toString(Qt::ISODate);
    QJsonObject out{{"enabled", enabled(m_db)}, {"days", days}};

    Transaction snapshot(m_db, Database::TransactionMode::Deferred);
    BRAIN_TRY(snapshot.status());

    auto since = m_db.prepare("SELECT min(day) FROM recall_days");
    if (since.next() && !since.isNull(0))
        out["since"] = since.text(0);
    if (since.failed())
        return since.outcome();

    // Totals and daily activity in the window.
    QJsonObject totals;
    for (const auto &name : {"session", "prompt", "explicit"})
        totals[name] = QJsonObject{{"events", 0}, {"with_hits", 0}, {"hits", 0}};
    QMap<QString, QJsonObject> perDay;
    QMap<QString, qint64> addedBytes, agentBytes, dayBytes;
    QJsonObject agents;
    auto activity = m_db.prepare("SELECT day, agent, trigger, events, with_hits, hits, bytes FROM recall_days "
                                 "WHERE day >= ?1 ORDER BY day");
    activity.bind(1, first);
    while (activity.next()) {
        const auto trigger = activity.text(2);
        auto total = totals[trigger].toObject();
        total["events"] = total["events"].toInt() + activity.intValue(3);
        total["with_hits"] = total["with_hits"].toInt() + activity.intValue(4);
        total["hits"] = total["hits"].toInt() + activity.intValue(5);
        totals[trigger] = total;
        auto &entry = perDay[activity.text(0)];
        entry[trigger + "_events"] = entry[trigger + "_events"].toInt() + activity.intValue(3);
        entry[trigger + "_with_hits"] = entry[trigger + "_with_hits"].toInt() + activity.intValue(4);
        entry["hits"] = entry["hits"].toInt() + activity.intValue(5);
        auto agent = agents[activity.text(1)].toObject();
        agent[trigger] = agent[trigger].toInt() + activity.intValue(5);
        agents[activity.text(1)] = agent;
        addedBytes[trigger] += activity.int64Value(6);
        agentBytes[activity.text(1)] += activity.int64Value(6);
        dayBytes[activity.text(0)] += activity.int64Value(6);
    }
    if (activity.failed())
        return activity.outcome();
    out["totals"] = totals;
    out["agents"] = agents;
    QJsonArray timeline;
    for (int i = 0; i < days; ++i) {
        const auto date = today.addDays(i + 1 - days).toString(Qt::ISODate);
        const auto entry = perDay.value(date);
        timeline.append(QJsonObject{{"day", date},
                                    {"prompts", entry["prompt_events"].toInt()},
                                    {"prompts_with_hits", entry["prompt_with_hits"].toInt()},
                                    {"sessions", entry["session_events"].toInt()},
                                    {"lookups", entry["explicit_events"].toInt()},
                                    {"hits", entry["hits"].toInt()},
                                    {"tokens", estimate(dayBytes.value(date))}});
    }
    out["timeline"] = timeline;

    // What Brain cost. Recall is an estimate of the text it added once; agents read that text again
    // from cache on later requests, which only their own transcripts can show.
    QJsonObject added, byAgent;
    qint64 all = 0;
    for (const auto &name : {"session", "prompt", "explicit"}) {
        added[name] = estimate(addedBytes.value(name));
        all += addedBytes.value(name);
    }
    added["total"] = estimate(all);
    for (auto it = agentBytes.cbegin(); it != agentBytes.cend(); ++it)
        byAgent[it.key()] = estimate(it.value());
    QJsonObject tokens{{"added", added}, {"agents", byAgent}};
    auto measured = m_db.prepare("SELECT min(day) FROM recall_days WHERE bytes > 0");
    if (measured.next() && !measured.isNull(0))
        tokens["since"] = measured.text(0);
    if (measured.failed())
        return measured.outcome();
    // The providers report these, so they are counts rather than estimates.
    auto learning = m_db.prepare("SELECT provider, count(*), coalesce(sum(tokens), 0) FROM learning_runs "
                                 "WHERE started >= ?1 GROUP BY provider ORDER BY provider");
    learning.bind(1, QDateTime(today.addDays(1 - days), QTime(0, 0)).toSecsSinceEpoch());
    QJsonObject learned;
    while (learning.next())
        learned[learning.text(0)] = QJsonObject{{"runs", learning.intValue(1)}, {"tokens", learning.int64Value(2)}};
    if (learning.failed())
        return learning.outcome();
    tokens["learning"] = learned;
    out["tokens"] = tokens;

    // Rankings cover everything since statistics began.
    const QString visible = owner ? QStringLiteral("1") : QStringLiteral("m.sensitivity = 'normal'");
    auto ranking = [&](const QString &triggers) -> Result<QJsonArray> {
        auto q = m_db.prepare(QString("SELECT m.id, m.title, m.area, m.sensitivity, sum(c.count), max(c.last_at) "
                                      "FROM recall_counts c JOIN memories m ON m.id = c.memory_id "
                                      "WHERE c.trigger IN (%1) AND m.status = 'active' AND %2 "
                                      "GROUP BY m.id ORDER BY 5 DESC, 6 DESC, m.id LIMIT ?1")
                                  .arg(triggers, visible)
                                  .toUtf8());
        q.bind(1, limit);
        QJsonArray rows;
        while (q.next())
            rows.append(QJsonObject{{"id", q.text(0)},
                                    {"title", q.text(1)},
                                    {"area", q.text(2)},
                                    {"sensitivity", q.text(3)},
                                    {"count", q.intValue(4)},
                                    {"last", isoTime(q.int64Value(5))}});
        if (q.failed())
            return q.outcome();
        return rows;
    };
    for (const auto &[key, triggers] : {std::pair{"prompt", "'prompt'"}, std::pair{"session", "'session'"},
                                        std::pair{"explicit", "'explicit'"}}) {
        auto rows = ranking(triggers);
        if (!rows)
            return rows.outcome();
        out[QString("top_") + key] = *rows;
    }

    // What automatic recall can reach at all: active, Normal, current and without files.
    const QString reachable = "m.status = 'active' AND m.sensitivity = 'normal' "
                              "AND (m.valid_from IS NULL OR m.valid_from <= ?1) "
                              "AND (m.valid_until IS NULL OR m.valid_until >= ?1) "
                              "AND NOT EXISTS (SELECT 1 FROM documents d WHERE d.memory_id = m.id)";
    auto library = m_db.prepare(
        QString("SELECT count(*), sum(m.sensitivity = 'normal'), sum(m.sensitivity = 'private'), "
                "sum(m.sensitivity = 'sealed'), sum(EXISTS (SELECT 1 FROM documents d WHERE d.memory_id = m.id)), "
                "sum(%1) FROM memories m WHERE m.status = 'active'")
            .arg(reachable)
            .toUtf8());
    library.bind(1, nowText);
    if (!library.next())
        return library.failed() ? library.outcome() : Outcome::error(QStringLiteral("cannot count memories"));
    out["library"] = QJsonObject{{"active", library.intValue(0)},   {"normal", library.intValue(1)},
                                 {"private", library.intValue(2)},  {"sealed", library.intValue(3)},
                                 {"with_files", library.intValue(4)}, {"automatic", library.intValue(5)}};

    // Reachable memories that automatic recall never used, oldest first, and those it stopped using.
    const QString automatic = "SELECT max(c.last_at) FROM recall_counts c WHERE c.memory_id = m.id "
                              "AND c.trigger IN ('session', 'prompt')";
    auto never = m_db.prepare(QString("SELECT m.id, m.title, m.area, count(*) OVER () FROM memories m WHERE %1 "
                                      "AND (%2) IS NULL ORDER BY m.created_at, m.id LIMIT ?2")
                                  .arg(reachable, automatic)
                                  .toUtf8());
    never.bind(1, nowText).bind(2, limit);
    QJsonArray unused;
    int unusedCount = 0;
    while (never.next()) {
        unusedCount = never.intValue(3);
        unused.append(QJsonObject{{"id", never.text(0)}, {"title", never.text(1)}, {"area", never.text(2)}});
    }
    if (never.failed())
        return never.outcome();
    out["never"] = QJsonObject{{"count", unusedCount}, {"items", unused}};
    auto dormant = m_db.prepare(QString("SELECT count(*) FROM memories m WHERE %1 AND (%2) < ?2")
                                    .arg(reachable, automatic)
                                    .toUtf8());
    dormant.bind(1, nowText).bind(2, now.toSecsSinceEpoch() - qint64(days) * 86400);
    if (!dormant.next())
        return dormant.outcome();
    out["dormant"] = dormant.intValue(0);

    // Where recalled memories live, since statistics began.
    auto areas = m_db.prepare("SELECT m.area, sum(c.count) FROM recall_counts c JOIN memories m ON m.id = c.memory_id "
                              "GROUP BY m.area ORDER BY 2 DESC, 1 LIMIT ?1");
    areas.bind(1, limit);
    QJsonArray byArea;
    while (areas.next())
        byArea.append(QJsonObject{{"area", areas.text(0)}, {"count", areas.intValue(1)}});
    if (areas.failed())
        return areas.outcome();
    out["areas"] = byArea;
    return out;
}

Outcome RecallStats::setEnabled(bool on)
{
    if (auto saved = Store(m_db).setSetting(kEnabledKey, on ? "on" : "off"); !saved)
        return saved;
    return on ? Outcome() : reset();
}

Outcome RecallStats::reset()
{
    // An ingest under way would put its counts back after they are deleted.
    QLockFile reading(queuePath(m_paths) + ".ingesting.lock");
    reading.setStaleLockTime(0);
    if (m_paths.ensureCacheDir() && !reading.tryLock(2000))
        return Outcome::busy(QStringLiteral("recall statistics are being read"));
    Transaction tx(m_db);
    BRAIN_TRY(tx.status());
    if (auto done = m_db.exec("DELETE FROM recall_counts; DELETE FROM recall_days;"); !done)
        return done;
    if (auto done = tx.commit(); !done)
        return done;
    discard(queuePath(m_paths));
    return {};
}
} // namespace brain

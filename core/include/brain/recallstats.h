#pragma once

#include <QJsonObject>
#include <QStringList>
#include <brain/clock.h>
#include <brain/database.h>
#include <brain/paths.h>
#include <brain/result.h>

namespace brain
{
// What made Brain hand memories to an agent.
enum class RecallTrigger {
    Session,  // memories added when a session starts
    Prompt,   // memories matched to a new prompt
    Explicit, // an agent or the owner ran search or get
};

QString toText(RecallTrigger trigger);

struct RecallEvent {
    qint64 at = 0; // seconds since the epoch
    QString agent;
    RecallTrigger trigger = RecallTrigger::Prompt;
    QStringList ids; // empty when a prompt or session recalled nothing
    qint64 bytes = 0; // text handed to the agent, Brain's own instructions included
};

// Counts of what Brain recalled, per memory and per day. No prompts, excerpts or session ids
// are kept: only memory ids, agent names, triggers, sizes and dates.
//
// Hooks open the database read-only and have a few hundred milliseconds, so they never write
// counts themselves. They append events to a small queue in the cache folder, and a process
// that can write (the window or `brain stats`) folds the queue into the database.
class RecallStats
{
public:
    explicit RecallStats(Database &db, Paths paths = Paths::fromEnvironment(),
                         const Clock &clock = SystemClock::instance());

    // Whether the owner keeps statistics. On by default. Reads only.
    static bool enabled(Database &db);
    // Appends one event to the queue. Never opens the database and never waits long. Returns
    // false when the event was dropped, for example because the queue is full or locked.
    static bool enqueue(const Paths &paths, const RecallEvent &event);
    static QString queuePath(const Paths &paths);

    // Folds queued events into the counters and returns how many it applied.
    Result<int> ingest();
    // Totals, rankings and activity for the last `days` days. Lists hold at most `limit` items.
    // Without `owner`, lists name only Normal memories; others appear only in counts.
    // "tokens" estimates what recall added from its size, next to what learning runs reported.
    Result<QJsonObject> report(int limit = 10, int days = 30, bool owner = false);
    // Turning statistics off also discards the counts and anything still queued.
    Outcome setEnabled(bool on);
    Outcome reset();

private:
    Database &m_db;
    Paths m_paths;
    const Clock &m_clock;
};
} // namespace brain

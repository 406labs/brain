#pragma once

#include <QJsonObject>
#include <QList>
#include <brain/database.h>
#include <brain/result.h>

namespace brain
{
// How much automatic recall may add to an agent's context. Hooks read these on every event, so
// a bad stored value falls back to the default instead of failing the hook.
struct RecallBudget {
    struct Limit {
        const char *key;
        int fallback;
        int minimum;
        int maximum;
    };
    // Session start has no prompt to judge relevance by, so it carries only preferences and
    // stays small. A prompt's recall passed the relevance gate and may use more.
    static constexpr Limit SessionStart{"session_start_bytes", 1200, 300, 4000};
    static constexpr Limit Prompt{"prompt_bytes", 1200, 300, 6000};
    static constexpr Limit PromptMemories{"prompt_memories", 5, 1, 10};
    // Until the next compaction.
    static constexpr Limit Session{"session_bytes", 9000, 1000, 40000};
    static QList<Limit> limits() { return {SessionStart, Prompt, PromptMemories, Session}; }

    int sessionStartBytes = SessionStart.fallback;
    int promptBytes = Prompt.fallback;
    int promptMemories = PromptMemories.fallback;
    int sessionBytes = Session.fallback;

    static RecallBudget load(Database &db);
    // Sets one limit by key. Out-of-range values are rejected, not clamped.
    static Outcome set(Database &db, const QString &key, int value);
    static Outcome reset(Database &db);
    QJsonObject toJson() const;
};
} // namespace brain

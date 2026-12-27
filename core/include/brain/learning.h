#pragma once
#include <QJsonArray>
#include <brain/paths.h>
#include <brain/store.h>
#include <brain/provider.h>
#include <functional>

namespace brain
{
struct Allowance {
    double used = -1;
    qint64 reset = 0;
    bool blocked = false;
};
// What a learning model is asked to do in one metered call.
enum class LearningWork {
    Chat,   // memories, and shown notes that no longer hold, from a conversation
    Import, // memories from imported notes
    Check,  // contradictions between saved notes
};
struct Extractor {
    std::function<Allowance()> quota;
    std::function<QJsonObject(const QJsonArray &)> extract;
    QString agent = defaultAgent;
};

// Each invocation handles at most one session. Only the local worker owns the quota ledger.
class Learning
{
    Database &db;
    Store store;
    const QString agent;
    const Provider *spec;
    QString key(QString name) const { return spec->settingPrefix + name; }
    Outcome finish(qint64 id, double charge, QString state, qint64 retry);
    using OnSuccess = std::function<Outcome(qint64, const QJsonObject &reply)>;
    // Builds what to send. Called once the slow account check is done, so it sees any note made
    // private meanwhile. Nothing is sent when it returns an empty list.
    using Prepare = std::function<Result<QJsonArray>()>;
    Outcome metered(Extractor &, qint64, const Prepare &, LearningWork, OnSuccess);
    QList<Memory> recalledNotes(const QString &session);
    // What learning already suggested for this area and nobody has decided yet.
    Result<QJsonArray> waitingSuggestions(const QString &area);

  public:
    explicit Learning(Database &database, QString provider = defaultAgent)
        : db(database), store(database), agent(provider), spec(providerFor(agent))
    {
    }
    Outcome configure(QString operation);
    static Result<Memory> undoSave(Database &db, const QString &id);
    static Outcome setBrainPaused(Database &db, bool paused);
    static bool brainPaused(Database &db);
    // Per-agent choice. Global pause takes precedence without changing it.
    bool recallConfigured();
    bool enabled();
    // On or paused: this agent still needs the learning scheduler.
    bool scheduled();
    // A positive value enables that limit. Zero switches it off and preserves its last value.
    Outcome setLimits(const QJsonObject &changes);
    static bool internalPrompt(const QString &text);
    // Automated, relayed or quoted text that the user did not write. Never learned or read for intent.
    static bool notFromUser(const QString &text);
    // A tool's report on work already under way (a background task finished, a watched PR changed).
    // It asks for nothing new, so recall stays quiet.
    static bool statusUpdate(const QString &text);
    // A prompt T3 Code sends on a schedule. It carries its own complete brief and repeats unattended,
    // so recall would add the same notes on every run with nobody there to use them.
    static bool scheduledTask(const QString &text);
    // A message that the agent in another T3 thread sent.
    static bool agentMessage(const QString &text);
    // Whether an agent started this T3 thread. The user rarely types there, so its reports reach the
    // library only if turns that agents start count too.
    static bool agentThread(const QString &threadId);
    // What a learned note's source reference says: its project, and whether agents ran the thread.
    // The project is empty for a note that wasn't learned.
    static QString sourceProject(const QString &ref);
    static bool fromAgentThread(const QString &ref);
    // The area that notes about this project go to, for a project as sourceProject() returns it. Not
    // always a valid one, and empty for a conversation outside any project.
    static QString projectArea(const QString &project);
    // Wording that speaks for a person ("I prefer"), or credits the user with a wish ("the user wants").
    // The extractor often calls these facts, but only the user knows whether they hold.
    // A backstop: these can't list every way to say it.
    static bool preferenceWording(const QString &text);
    static bool creditsUser(const QString &text);
    // A prompt that quotes earlier replies: the user's own words (including comments on the
    // quotes) and the quoted reply text, which the user did not write.
    struct Quoted {
        QString own;
        QStringList quotes;
    };
    static Quoted splitQuotes(const QString &prompt);
    // threadId is the T3 thread the hook runs in, if known.
    Outcome capture(const QJsonObject &payload, bool completed, qint64 now, const QString &threadId = {});
    QString turnId(const QJsonObject &payload) const;
    QString recallContext(const QString &session, const QString &turn, qint64 now);
    QJsonObject status(qint64 now);
    Outcome process(Extractor provider, qint64 now);
    // Reads one batch of saved notes for contradictions, when no conversation is waiting.
    Outcome checkNotes(Extractor provider, qint64 now);
    // Where hooks keep which notes, at which revision, a session has been shown.
    static QString recallStatePath(const Paths &paths, const QString &agent, const QString &session);
    Result<QJsonArray> extractImport(Extractor provider, qint64 now, const QJsonArray &input);
};
} // namespace brain

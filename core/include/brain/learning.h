#pragma once
#include <QJsonArray>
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
    using OnSuccess = std::function<Outcome(qint64, const QJsonArray &)>;
    Outcome metered(Extractor &, qint64, const QJsonArray &, bool importing, OnSuccess);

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
    // A prompt that quotes earlier replies: the user's own words (including comments on the
    // quotes) and the quoted reply text, which the user did not write.
    struct Quoted {
        QString own;
        QStringList quotes;
    };
    static Quoted splitQuotes(const QString &prompt);
    Outcome capture(const QJsonObject &payload, bool completed, qint64 now);
    QString turnId(const QJsonObject &payload) const;
    QString recallContext(const QString &session, const QString &turn, qint64 now);
    QJsonObject status(qint64 now);
    Outcome process(Extractor provider, qint64 now);
    Result<QJsonArray> extractImport(Extractor provider, qint64 now, const QJsonArray &input);
};
} // namespace brain

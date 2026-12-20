#include <brain/recallbudget.h>
#include "internal_p.h"
#include <brain/store.h>

namespace brain
{
namespace
{
QString settingKey(const char *key) { return QStringLiteral("recall_budget/") + QLatin1String(key); }

int read(Store &store, const RecallBudget::Limit &limit)
{
    const auto stored = store.setting(settingKey(limit.key));
    bool ok = false;
    const int value = stored ? stored->toInt(&ok) : 0;
    return ok && value >= limit.minimum && value <= limit.maximum ? value : limit.fallback;
}
} // namespace

RecallBudget RecallBudget::load(Database &db)
{
    Store store(db);
    RecallBudget out;
    out.sessionStartBytes = read(store, SessionStart);
    out.promptBytes = read(store, Prompt);
    out.promptMemories = read(store, PromptMemories);
    out.sessionBytes = read(store, Session);
    return out;
}

Outcome RecallBudget::set(Database &db, const QString &key, int value)
{
    for (const auto &limit : limits()) {
        if (key != QLatin1String(limit.key))
            continue;
        if (value < limit.minimum || value > limit.maximum)
            return Outcome::error(QStringLiteral("%1 must be between %2 and %3")
                                      .arg(key)
                                      .arg(limit.minimum)
                                      .arg(limit.maximum));
        return Store(db).setSetting(settingKey(limit.key), QString::number(value));
    }
    return Outcome::error(QStringLiteral("unknown recall budget: %1").arg(key));
}

Outcome RecallBudget::reset(Database &db)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    for (const auto &limit : limits())
        BRAIN_TRY(store.setSetting(settingKey(limit.key), QString()));
    return tx.commit();
}

QJsonObject RecallBudget::toJson() const
{
    QJsonObject out{{SessionStart.key, sessionStartBytes},
                    {Prompt.key, promptBytes},
                    {PromptMemories.key, promptMemories},
                    {Session.key, sessionBytes}};
    QJsonObject ranges;
    for (const auto &limit : limits())
        ranges[limit.key] = QJsonObject{{"default", limit.fallback}, {"min", limit.minimum}, {"max", limit.maximum}};
    out["ranges"] = ranges;
    return out;
}
} // namespace brain

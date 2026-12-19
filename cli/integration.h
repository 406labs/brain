#pragma once
#include <QJsonObject>
#include <brain/result.h>
#include <brain/search.h>
#include <functional>
namespace brain
{
Result<QJsonObject> configureHooks(QString agent, bool install, bool dry, bool learning = false,
                                   const std::function<Outcome()> &finish = {});
QJsonObject hookStatus();
bool canDeliver(Database &db, const QString &cwd, const QList<SearchResult> &results,
                const QString &automaticAgent, bool includePrivate = false);
int hook(QString op, QString agent);
} // namespace brain

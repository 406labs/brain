#pragma once
#include <QJsonObject>
#include <brain/result.h>
#include <functional>
namespace brain
{
Result<QJsonObject> configureHooks(QString agent, bool install, bool dry, bool learning = false,
                                   const std::function<Outcome()> &finish = {});
QJsonObject hookStatus();
int hook(QString op, QString agent);
} // namespace brain

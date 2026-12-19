#pragma once
#include <QJsonObject>
#include <brain/result.h>
namespace brain
{
Result<QJsonObject> configureHooks(QString agent, bool install, bool dry, bool learning = false);
QJsonObject hookStatus();
int hook(QString op, QString agent);
} // namespace brain

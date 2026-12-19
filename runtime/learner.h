#pragma once
#include <brain/learning.h>
namespace brain
{
Allowance weeklyAllowance(const QJsonObject &limits);
Extractor extractorFor(const Provider &provider, bool importing = false);
QJsonObject claudeResult(const QByteArray &output, bool importing = false);
Outcome scheduleLearning(bool enabled, QString agent);
} // namespace brain

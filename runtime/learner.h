#pragma once
#include <brain/learning.h>
namespace brain
{
Allowance weeklyAllowance(const QJsonObject &limits);
Extractor extractorFor(const Provider &provider, bool importing = false);
QJsonObject claudeResult(const QByteArray &output, bool importing = false);
using FinishSetup = std::function<Outcome()>;
Outcome installScheduler(const QString &path, const QByteArray &bytes, bool loaded,
                         const std::function<bool(bool)> &setLoaded, const FinishSetup &finish);
Outcome scheduleLearning(bool enabled, QString agent, const FinishSetup &finish = {});
} // namespace brain

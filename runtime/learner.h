#pragma once
#include <brain/learning.h>
namespace brain
{
Allowance weeklyAllowance(const QJsonObject &limits);
Extractor extractorFor(const Provider &provider, LearningWork work = LearningWork::Chat);
// What the model is asked to do with the turns, imported notes or note pairs that follow.
QByteArray extractionPrompt(LearningWork work);
QJsonObject claudeResult(const QByteArray &output, LearningWork work = LearningWork::Chat);
using FinishSetup = std::function<Outcome()>;
Outcome installScheduler(const QString &path, const QByteArray &bytes, bool loaded,
                         const std::function<bool(bool)> &setLoaded, const FinishSetup &finish);
// The shared launchd job that runs learning for every agent with learning on.
QByteArray schedulerPlist(const QString &cli);
// Disabling keeps the shared job while stillNeeded() reports another agent using it.
Outcome scheduleLearning(bool enabled, QString agent, const FinishSetup &finish = {},
                         const std::function<bool()> &stillNeeded = {});
} // namespace brain

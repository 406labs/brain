#pragma once
#include <QStringList>

namespace brain
{
enum class ImportFormat { TaskSections, ProjectFiles };
enum class UsageMeter { WeeklyPercentage, RunCount };
enum class Protocol { CodexExec, ClaudePrint };

struct Provider {
    QString id, name;
    ImportFormat format;
    UsageMeter meter;
    Protocol protocol;
    QString homeEnv, configFile, sessionEnv, markerEnv, turnField;
    // Where a hook finds the T3 thread it runs in. An agent without a reliable variable leaves it
    // empty, and T3 Code's own records are asked under the name in t3Driver.
    QString threadEnv, t3Driver;
    QString settingPrefix, lockSuffix, setupHint, trustHint;
    bool installStop, checkSubscription, canRefine;
    QString home() const;
    bool percentages() const { return meter == UsageMeter::WeeklyPercentage; }
};

const QList<Provider> &providers();
const Provider *providerFor(const QString &id);
QStringList providerIds();
QString detectedAgent();
bool insideAgent(); // also true when nested harnesses make the agent ambiguous
inline const QString defaultAgent = QStringLiteral("codex");
// One launchd job runs learning for every agent, so Login Items shows one entry.
// It keeps the label the Codex job had; older builds also installed the legacy ones.
inline const QString learningScheduler = QStringLiteral("local.brain.learning");
inline const QStringList legacySchedulers{QStringLiteral("local.brain.learning.claude")};
} // namespace brain

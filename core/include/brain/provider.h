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
    QString settingPrefix, schedulerLabel, lockSuffix, setupHint, trustHint;
    bool installStop, checkSubscription, canRefine;
    QString home() const;
    bool percentages() const { return meter == UsageMeter::WeeklyPercentage; }
};

const QList<Provider> &providers();
const Provider *providerFor(const QString &id);
QStringList providerIds();
QString detectedAgent();
inline const QString defaultAgent = QStringLiteral("codex");
} // namespace brain

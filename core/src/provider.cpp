#include <brain/provider.h>
#include <QDir>
#include <algorithm>

namespace brain
{
const QList<Provider> &providers()
{
    // Preserve deployed settings and locks on upgrades.
    static const QList<Provider> entries{
        {"codex", "Codex", ImportFormat::TaskSections, UsageMeter::WeeklyPercentage, Protocol::CodexExec,
         "CODEX_HOME", "hooks.json", "CODEX_THREAD_ID", "", "turn_id",
         // One long-lived Codex server runs every thread and keeps the first one's T3CODE_THREAD_ID.
         "", "codex",
         "", ".learning.lock", "Review the new Stop hook in Codex with /hooks.",
         "Review and trust Brain's hooks in Codex with /hooks.", true, false, true},
        {"claude", "Claude", ImportFormat::ProjectFiles, UsageMeter::RunCount, Protocol::ClaudePrint,
         "CLAUDE_CONFIG_DIR", "settings.json", "CLAUDE_CODE_SESSION_ID", "CLAUDECODE", "prompt_id", "T3CODE_THREAD_ID", "claudeAgent",
         "claude/", ".learning.claude.lock",
         "Start a fresh Claude Code session to use the new hook.", "", false, true, true}
    };
    return entries;
}

const Provider *providerFor(const QString &id)
{
    for (const auto &p : providers())
        if (p.id == id)
            return &p;
    return nullptr;
}

QStringList providerIds()
{
    QStringList ids;
    for (const auto &p : providers())
        ids << p.id;
    return ids;
}

QString Provider::home() const
{
    return qEnvironmentVariable(homeEnv.toLatin1().constData(), QDir::homePath() + "/." + id);
}

namespace {
bool runsInside(const Provider &p)
{
    return p.markerEnv.isEmpty() ? !qEnvironmentVariableIsEmpty(p.sessionEnv.toLatin1().constData())
                                 : qEnvironmentVariable(p.markerEnv.toLatin1().constData()) == "1";
}
} // namespace

bool insideAgent()
{
    const auto &all = providers();
    return !qEnvironmentVariableIsEmpty("BRAIN_AGENT") || std::any_of(all.begin(), all.end(), runsInside);
}

QString detectedAgent()
{
    QString candidate;
    for (const auto &p : providers()) {
        if (!runsInside(p))
            continue;
        if (!candidate.isEmpty())
            return "cli"; // Ambiguous nested harness. Don't attribute another agent's session.
        candidate = p.id;
    }
    return candidate.isEmpty() ? QString("cli") : candidate;
}
} // namespace brain

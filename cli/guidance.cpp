#include "guidance.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <brain/area.h>
#include <brain/recallbudget.h>

namespace brain::guidance
{
namespace
{
QRegularExpression rx(const QString &pattern)
{
    QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption |
                                       QRegularExpression::UseUnicodePropertiesOption);
    re.optimize();
    return re;
}
bool any(const QList<QRegularExpression> &patterns, const QString &text)
{
    for (const auto &p : patterns)
        if (p.match(text).hasMatch())
            return true;
    return false;
}

// "the brain" as the user's memory, not a repository, app or folder of that name.
const QString brainWord = R"((?:the\s+|my\s+|your\s+|el\s+|mi\s+|tu\s+)?(?:brain|cerebro)\b)"
                          R"((?![-_/.]\w)(?!\s+(?:repo|repository|project|app|code|codebase|window|hooks?|cli|source|tests?|folder)\b))";
const QString sentence = R"((?:^|[.!?;:]\s+|\n)\s*)";
const QString question = R"((?:how|what|when|where|why|which|who|whom|whose|whether|if)\b)";

const QList<QRegularExpression> &savePatterns()
{
    static const QList<QRegularExpression> list{
        // "remember it in the brain", "put this into my brain", "guárdalo en el cerebro"
        rx(R"(\b(?:remember|memori[sz]e|save|store|record|note|add|put|keep|write|log|file|)"
           R"(recu[eé]rd\w*|gu[aá]rd\w*|apunt\w*|an[oó]t\w*|m[eé]t\w*|añad\w*|agr[eé]g\w*|memor[ií]z\w*)\b)"
           R"([^.?!\n]{0,60}?\b(?:in|to|into|on|en|a|al)\s+)" + brainWord),
        rx(R"(\bbrain\s+(?:add|supersede)\b)"),
        // "Remember that releases are cut on Fridays." Not "remember how we…" or a question.
        rx(sentence + R"((?:please\s+|pls\s+|also\s+|and\s+)?(?:remember|memori[sz]e)\b(?!\s+)" + question +
           R"()(?![^.?!\n]*\?))"),
        rx(R"(\b(?:can|could|would|will)\s+you\s+(?:please\s+)?(?:remember|memori[sz]e|save|note)\s+(?:that|this|it)\b)"
           R"((?!\s+(?:time|one|day|bug|thing|issue|error)\b))"),
        rx(sentence + R"((?:por\s+favor\s*,?\s+)?(?:recuerda|recu[eé]rdalo|memoriza(?:lo)?|no\s+olvides)\b)"
                      // Only the accented forms ask a question: "recuerda que…" saves, "recuerda qué…" asks.
                      R"((?!\s+(?:cómo|qué|cuándo|dónde|por\s*qué|cuál|quién)\b))"),
    };
    return list;
}

const QList<QRegularExpression> &recallPatterns()
{
    static const QList<QRegularExpression> list{
        rx(R"(\b(?:do|did|can|could|don'?t|didn'?t)\s+you\s+remember\b)"),
        rx(R"(\bremember\s+)" + question),
        rx(R"(\b(?:search|check|ask|query|consult|grep|look\s+(?:in|at|up|through)|busca\w*|mira\w*|revisa\w*|)"
           R"(consulta\w*|pregunta\w*)\s+(?:in\s+|on\s+|en\s+)?)" + brainWord),
        rx(R"(\b(?:what|anything|something|qu[eé]|algo)\b[^.!\n]{0,40}\b(?:in|from|en|del?)\s+)" + brainWord),
        rx(R"(\b(?:as|like)\s+(?:I|we)\s+(?:said|told\s+you|discussed|agreed|decided)\b)"),
        rx(R"(\bI\s+(?:already\s+)?told\s+you\b|\bwhat\s+did\s+we\s+(?:decide|agree|say|use|settle)\b|\blast\s+time\b)"),
        rx(R"(\brecuerda\s+(?:cómo|qué|cuándo|dónde|por\s*qué|cuál|quién)\b)"),
        rx(R"(\b(?:recuerdas|te\s+acuerdas)\b|\bya\s+te\s+(?:lo\s+)?dije\b|\bla\s+(?:otra|[uú]ltima)\s+vez\b|)"
           R"(\bqu[eé]\s+(?:decidimos|acordamos|dijimos)\b)"),
    };
    return list;
}

const QRegularExpression &writePattern()
{
    // Only filler between the verb and the noun, so "make sure there is no issue" stays out.
    static const auto filler = QStringLiteral(
        R"((?:\s+(?:a|an|the|this|that|these|those|new|another|separate|follow-?up|github|jira|draft|quick|short|)"
        R"(small|up|it|its|my|our|urgent|blocking|bug|feature|p[0-4]|high-priority|low-priority|priority|)"
        R"(un|una|el|la|otro|otra|nuevo|nueva|este|esta|ese|esa|borrador)){0,4})");
    static const auto re = rx(
        R"(\b(?:file|open|create|write|draft|raise|flag|submit|log|make|post|prepare|put\s+up|send|report|update|)"
        R"(edit|rewrite|crea\w*|cre[aá]|abr\w*|escrib\w*|redact\w*|levant\w*|report\w*|sub\w*|haz|prepar\w*|registr\w*)\b)" +
        filler + R"(\s+(issues?|tickets?|incidencias?|bug\s+reports?|PRs?|pull\s+requests?|merge\s+requests?)\b|)"
                 R"(\bgh\s+(issue|pr)\s+create\b)");
    return re;
}

const QString anyArea = QStringLiteral("AREA");
// Leaves room for the closing tag of recalled notes.
bool fits(const QString &text, int bytes) { return text.toUtf8().size() + 10 <= bytes; }
QString firstFitting(const QStringList &texts, int bytes)
{
    for (const auto &text : texts)
        if (fits(text, bytes))
            return text;
    return {};
}
} // namespace

QString command()
{
    const auto self = QCoreApplication::applicationFilePath();
    const auto found = QStandardPaths::findExecutable(QStringLiteral("brain"));
    if (!found.isEmpty() && QFileInfo(found).canonicalFilePath() == QFileInfo(self).canonicalFilePath())
        return QStringLiteral("brain");
    if (self.contains(QRegularExpression(R"([^\w@%+=:,./-])")))
        return "'" + QString(self).replace("'", R"('\'')") + "'";
    return self;
}

QString projectArea(const QString &projectPath)
{
    const auto a = "project/" + projectPath;
    return !projectPath.isEmpty() && area::isValid(a) ? a : QString();
}

QString brief(const QString &command, const QString &area, bool learning, int limit, bool inProject)
{
    // Sized for the smallest budget, not the current one: text that grew with the budget would
    // take space from preferences, and a larger budget could load fewer of them.
    const auto text = [&](const QString &where, const QString &path) {
        return QStringLiteral("Brain is the user's memory, separate from your built-in memory: brain search TOPIC ") +
               (inProject ? QStringLiteral("before issues, PRs, commits or conventions")
                          : QStringLiteral("when the user refers to something from before")) +
               QStringLiteral("; brain add \"TEXT\" --area ") +
               where + QStringLiteral(" --kind KIND --title \"TITLE\".") + path +
               (learning ? QStringLiteral(" Save when asked, don't offer.")
                         : QStringLiteral(" Save lasting preferences and decisions."));
    };
    const auto path = command == QLatin1String("brain") ? QString() : " `brain` is " + command + ".";
    const auto out = firstFitting({text(area.isEmpty() ? anyArea : area, path), text(anyArea, path),
                                   // A path too long to spell out still leaves the agent a way to find it.
                                   text(anyArea, QStringLiteral(" Your hook settings have brain's full path."))},
                                  RecallBudget::SessionStart.minimum);
    return fits(out, limit) ? out : QString();
}

Cue classify(const QString &prompt)
{
    Cue cue;
    if (prompt.trimmed().isEmpty() || prompt.startsWith('/'))
        return cue;
    const auto text = prompt.left(4000);
    if (any(savePatterns(), text)) {
        cue.intent = Intent::Save;
        return cue;
    }
    const auto write = writePattern().match(text);
    if (write.hasMatch()) {
        const auto noun = (write.captured(1) + write.captured(2)).toLower();
        cue.intent = Intent::Write;
        if (noun.startsWith(QLatin1String("pr")) || noun.startsWith(QLatin1String("pull")) ||
            noun.startsWith(QLatin1String("merge"))) {
            cue.noun = QStringLiteral("PR");
            cue.words = QStringList{"pr", "prs", "pull request", "pull requests", "merge request", "merge requests"};
        } else {
            cue.noun = QStringLiteral("issue");
            cue.words = QStringList{"issue", "issues", "ticket", "tickets", "bug report", "bug reports"};
        }
        return cue;
    }
    if (any(recallPatterns(), text))
        cue.intent = Intent::Recall;
    return cue;
}

QString cueText(const Cue &cue, const QString &command, const QString &area)
{
    switch (cue.intent) {
    case Intent::Save: {
        const auto text = [](const QString &run, const QString &where) {
            return "The user means Brain, their memory app, not your built-in memory: " + run + " add \"TEXT\" --area " +
                   where + " --kind KIND --title \"TITLE\", or to replace a note, " + run +
                   " supersede ID \"TEXT\" --title \"TITLE\". It waits in Brain's inbox for their approval.";
        };
        // The session brief explains `brain` when its path is too long to repeat here.
        return firstFitting({text(command, area.isEmpty() ? anyArea : area), text(command, anyArea),
                             text(QStringLiteral("brain"), anyArea)},
                            RecallBudget::Prompt.minimum);
    }
    case Intent::Recall:
        return "The user may mean something stored in Brain, their memory app. Check with " + command +
               " search \"TOPIC\" before answering.";
    case Intent::Write:
        return "Before writing this " + cue.noun + ", check the user's conventions for it: " + command +
               " search \"" + cue.noun + "\".";
    case Intent::None:
        break;
    }
    return {};
}
} // namespace brain::guidance

#include "internal_p.h"
#include "searchterms_p.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QUuid>
#include <brain/area.h>
#include <brain/documents.h>
#include <brain/ids.h>
#include <brain/learning.h>
#include <brain/notechecks.h>
#include <brain/paths.h>
#include <brain/privacy.h>
#include <brain/review.h>
#include <brain/scopes.h>
#include <brain/secretfilter.h>

namespace brain
{
namespace
{
constexpr int idle = 600;
constexpr int retry = 1800;
constexpr double minimum = 0.25;
QJsonObject limitsFrom(const QString &raw)
{
    auto limits = QJsonDocument::fromJson(raw.toUtf8()).object();
    if (limits.isEmpty())
        limits = {{"daily", 3},
                  {"weekly", 3},
                  {"reserve", 5},
                  {"daily_enabled", false},
                  {"weekly_enabled", false},
                  {"reserve_enabled", false}};
    return limits;
}

bool limitNotice(const QString &notice, const Provider &spec)
{
    return notice == "Weekly budget reached" || notice == "Daily limit reached" ||
           notice == "Preserving your remaining allowance" ||
           notice == "Usage uncertain. Waiting for reset." ||
           notice == "Weekly usage unavailable. Check " + spec.name + " sign-in.";
}
const QString unverified = QStringLiteral("Unverified / ");
QString safeProject(QString folder)
{
    if (!QDir::isAbsolutePath(folder))
        return "Personal";
    const auto resolved = Scopes::resolve(folder);
    const auto repo = resolved.projectPath();
    // A temporary checkout can disappear before Stop. Its layout is a hint
    // for filing a private suggestion, never authority to share project notes.
    static const QRegularExpression worktree(
        R"(/\.t3/worktrees/([a-zA-Z0-9._-]+)/([0-9a-f]{8}-[0-9a-f]{16})(?:/|$))");
    const auto match = worktree.match(resolved.original);
    if (match.hasMatch() && !resolved.isWorktree &&
        (!resolved.supportsProjectRecall || repo == match.captured(2))) {
        const auto hint = match.captured(1).toLower();
        if (area::isValid("project/" + hint) && SecretFilter::check(hint))
            return unverified + hint;
        return unverified + "Personal";
    }
    auto name = repo.isEmpty() ? QDir(folder).dirName().trimmed().left(70) : repo;
    if (!SecretFilter::check(name) || name.isEmpty() || name.startsWith('.'))
        return "Personal";
    return name;
}

constexpr int questionLimit = 1500;
constexpr int answerLimit = 2000;
// In an agent's thread, a shorter reply only acknowledges a message or says it is still waiting.
constexpr int agentReplyMinimum = 300;
const QString learnedFrom = QStringLiteral("Learning / ");
const QString learnedFromAgent = QStringLiteral("Learning (agent thread) / ");

bool validLearningNote(const QJsonObject &note)
{
    // The background extractor schema is stricter than the store's general kind parser.
    static const QStringList kinds{"preference", "decision", "fact", "procedure", "reference"};
    // Scope is optional so a run that started under the previous schema still counts.
    const auto scope = note.value("scope");
    const bool scoped = scope.isUndefined() || scope == "project" || scope == "global";
    return note.size() == (scope.isUndefined() ? 7 : 8) && scoped && kinds.contains(note["kind"].toString()) &&
           !note["title"].toString().trimmed().isEmpty() && !note["body"].toString().trimmed().isEmpty() &&
           note["sensitive"].isBool() && note["review"].isBool() && note["change"].isBool() &&
           note["quote"].isString();
}

// Shown notes the model says no longer hold. Older schemas had no such list.
bool validOutdated(const QJsonValue &value)
{
    const auto list = value.toArray();
    return value.isUndefined() ||
           (value.isArray() && list.size() <= 6 && std::all_of(list.cbegin(), list.cend(), [](const QJsonValue &item) {
                const auto o = item.toObject();
                return o.size() == 3 && o["note"].isDouble() && o["quote"].isString() && o["reason"].isString();
            }));
}

bool globalPreference(const QString &body)
{
    static const QRegularExpression global(
        R"(\b(?:globally|everywhere|all projects|all repos(?:itories)?|todos los proyectos|globalmente)\b)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression exception(
        R"(\b(?:not|never|except|only|but|no|salvo|excepto|solo|pero)\b|n['’]t\b)",
        QRegularExpression::CaseInsensitiveOption);
    return global.match(body).hasMatch() && !exception.match(body).hasMatch();
}

// Aggregate counts only. No prompt text, session identifiers or paths.
Outcome countEvents(Database &db, const QString &key, qint64 n)
{
    if (n <= 0)
        return {};
    auto upsert = db.prepare("INSERT INTO settings(key,value) VALUES(?,CAST(? AS TEXT)) "
                             "ON CONFLICT(key) DO UPDATE SET value=CAST(value+excluded.value AS TEXT)");
    upsert.bind(1, key).bind(2, n).run();
    return upsert.outcome();
}

bool trustedId(QString id)
{
    static const QRegularExpression re("^[a-zA-Z0-9_-]{1,160}$");
    return re.match(id).hasMatch();
}
} // namespace
Outcome Learning::configure(QString op)
{
    if (!spec)
        return Outcome::error("Unknown provider");
    if (op == "enable" || op == "resume") {
        if (op == "resume") {
            auto mode = store.setting(key("learning"));
            if (!mode || *mode != "paused")
                return Outcome::error("Learning is not paused.");
        }
        return store.setSetting(key("learning"), "on");
    }
    if (op == "disable" || op == "pause")
        return store.setSetting(key("learning"), op == "disable" ? "off" : "paused");
    if (op == "recall-on" || op == "recall-off")
        return store.setSetting(key("recall"), op == "recall-on" ? "on" : "off");
    if (op == "auto" || op == "routine" || op == "review" || op == "auto-on") {
        // Remember the previous policy across a switch off/on, including after restart.
        Transaction tx(db);
        BRAIN_TRY(tx.status());
        auto previous = store.setting(key("learning_auto_last"), "yes");
        if (!previous)
            return previous.outcome();
        const bool routine = op == "routine" || (op == "auto-on" && *previous == "routine");
        const QString policy = op == "review" ? "no" : routine ? "routine" : "yes";
        auto current = store.setting(key("learning_auto"));
        if (!current)
            return current.outcome();
        if (op == "review" && (*current == "routine" || *current == "yes"))
            BRAIN_TRY(store.setSetting(key("learning_auto_last"), *current));
        if (op == "auto-on" && (*current == "routine" || *current == "yes"))
            return tx.commit();
        BRAIN_TRY(store.setSetting(key("learning_auto"), policy));
        return tx.commit();
    }
    return Outcome::error("Unknown learning setting");
}

Result<Memory> Learning::undoSave(Database &db, const QString &id)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto saved = db.prepare("SELECT 1 FROM proposals WHERE status='accepted' AND action='add' "
                            "AND decided_reason='auto-saved' AND result_memory_id=? LIMIT 1");
    if (!saved.bind(1, id).next()) {
        BRAIN_TRY(saved.outcome());
        return Outcome::conflict("This memory was not automatically saved.");
    }
    saved.reset();
    // A second window may have attached files since Activity was opened.
    const auto files = Documents(db).hasFiles(id);
    if (!files)
        return files.outcome();
    if (*files)
        return Outcome::conflict("This memory now has files. Open it to archive it.");
    auto archived = Store(db).archive(id, 1, Actor::user(), "Undo auto-save");
    if (!archived)
        return archived.outcome();
    BRAIN_TRY(tx.commit());
    return archived;
}

Outcome Learning::setBrainPaused(Database &db, bool paused)
{
    return Store(db).setSetting("brain_paused", paused ? "yes" : "no");
}

bool Learning::brainPaused(Database &db)
{
    const auto value = Store(db).setting("brain_paused", "no");
    return !value || *value != "no";
}

bool Learning::recallConfigured()
{
    if (!spec) return false;
    auto value = store.setting(key("recall"), "on");
    return value && *value == "on";
}

bool Learning::enabled()
{
    if (!spec || brainPaused(db)) return false;
    auto s = store.setting(key("learning"));
    return s && *s == "on";
}

bool Learning::scheduled()
{
    if (!spec) return false;
    auto s = store.setting(key("learning"));
    return s && (*s == "on" || *s == "paused");
}

Outcome Learning::setLimits(const QJsonObject &changes)
{
    if (!spec) return Outcome::error("Unknown provider");
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto raw = store.setting(key("learning_limits"));
    if (!raw)
        return raw.outcome();
    auto limits = limitsFrom(*raw);
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        const auto field = it.key();
        const double value = it.value().toDouble(-1);
        if (!spec->percentages() && field != "daily" && field != "weekly_runs")
            return Outcome::error(spec->name + " supports daily and weekly run limits.");
        if (spec->percentages() && field == "weekly_runs")
            return Outcome::error("Use a weekly percentage for " + spec->name + ".");
        const bool valid = field == "weekly_runs" ? value <= 10080 && it.value().toInt(-1) == value
                           : field == "daily"     ? value <= 1440 && it.value().toInt(-1) == value
                           : field == "weekly"
                               ? value >= 0 && value <= 100 && value * 4 == int(value * 4)
                               : field == "reserve" && value <= 99 && it.value().toInt(-1) == value;
        if (value < 0 || !valid)
            return Outcome::rejected(RejectReason::Validation,
                                     !spec->percentages()
                                         ? "Use 1–1440 daily runs or 1–10080 weekly runs. Use off to disable."
                                         : "Use 1–1440 daily runs, 0.25–100% weekly in 0.25 steps, or 1–99% "
                                           "reserve. Use off to disable.");
        limits[field + "_enabled"] = value > 0;
        if (value > 0)
            limits[field] = value;
    }
    BRAIN_TRY(store.setSetting(key("learning_limits"),
                               QString::fromUtf8(QJsonDocument(limits).toJson(QJsonDocument::Compact))));
    auto notice = store.setting(key("learning_notice"));
    if (!notice)
        return notice.outcome();
    // Recompute budget waits on the next tick. Preserve actual provider failures and retry timers.
    if (limitNotice(*notice, *spec))
        BRAIN_TRY(finish(0, 0, "", 0));
    return tx.commit();
}

// The first line, without a trailing \r, where harnesses put their attribution.
static QString firstLine(QStringView text)
{
    const auto end = text.indexOf(u'\n');
    return text.left(qMin(end < 0 ? text.size() : end, qsizetype(4096))).trimmed().toString();
}

bool Learning::internalPrompt(const QString &text)
{
    // Match harness envelopes only. Discussing a handoff in a real prompt is fine.
    const auto start = QStringView(text).trimmed();
    static const QRegularExpression relayed(R"(^\[T3 Code: .*sent this message, not the user\.\]$)");
    return start.startsWith(u"Predict the human user's next message in their own words, under 20 words.") ||
           (start.startsWith(u"Context handoff (") && start.left(160).contains(u"Provider context handoff.")) ||
           (start.startsWith(u"[T3 Code:") && relayed.match(firstLine(start)).hasMatch());
}

// Where the JSON array starting at `from` ends, matching brackets outside strings only, so a
// quoted reply that mentions the closing tag cannot end the block early. -1 if it never ends or
// a bracket closes the wrong kind.
static qsizetype arrayEnd(const QString &text, qsizetype from)
{
    QString open;
    bool inString = false, escaped = false;
    for (auto i = from; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inString) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '[' || c == '{') {
            open += c;
        } else if (c == ']' || c == '}') {
            if (open.isEmpty() || open.back() != (c == ']' ? '[' : '{'))
                return -1;
            open.chop(1);
            if (open.isEmpty())
                return c == ']' ? i : -1;
        }
    }
    return -1;
}

Learning::Quoted Learning::splitQuotes(const QString &prompt)
{
    static const QString open = QStringLiteral("<assistant_citations>"), close = QStringLiteral("</assistant_citations>");
    static const QRegularExpression marker(R"(\[assistant-quote-\d+\])");
    const bool marked = marker.match(prompt).hasMatch();
    if (!marked && !prompt.contains(open))
        return {prompt, {}};
    Quoted q;
    QString own;
    QStringList comments;
    qsizetype pos = 0;
    while (true) {
        const auto start = prompt.indexOf(open, pos);
        if (start < 0) {
            own += prompt.mid(pos);
            break;
        }
        own += prompt.mid(pos, start - pos);
        // The array is the payload itself, after at most a plain-text preamble. A "[" inside a
        // JSON string or object is not it.
        const auto body = start + open.size();
        const auto from = prompt.indexOf('[', body);
        static const QRegularExpression structural(R"([{}\]"])");
        const bool plainPreamble = from >= 0 && !structural.match(prompt.mid(body, from - body)).hasMatch();
        const auto to = plainPreamble ? arrayEnd(prompt, from) : -1;
        const auto end = to < 0 ? -1 : prompt.indexOf(close, to);
        QJsonParseError error;
        const auto doc = end < 0 ? QJsonDocument() : QJsonDocument::fromJson(prompt.mid(from, to - from + 1).toUtf8(), &error);
        if (end < 0 || !prompt.mid(to + 1, end - to - 1).trimmed().isEmpty() || error.error != QJsonParseError::NoError ||
            !doc.isArray()) {
            // With quote markers, a block that does not parse takes the rest of the prompt with it:
            // passing reply text on as the user's words is worse than losing a few of them. Without
            // markers it is just a tag the user typed.
            if (!marked)
                own += prompt.mid(start);
            break;
        }
        for (const auto &item : doc.array()) {
            const auto citation = item.toObject()["citation"].toObject();
            if (const auto text = citation["text"].toString().trimmed(); !text.isEmpty())
                q.quotes << text;
            if (const auto comment = citation["comment"].toString().trimmed(); !comment.isEmpty())
                comments << comment;
        }
        pos = end + close.size();
    }
    own = own.remove(marker).trimmed();
    if (!comments.isEmpty())
        own = (own.isEmpty() ? QString() : own + '\n') + comments.join('\n');
    q.own = own;
    return q;
}

// A quoted earlier reply rides along with the user's words. Only the user's words are theirs.
static QString ownWords(const QString &text)
{
    return Learning::splitQuotes(text).own;
}

bool Learning::statusUpdate(const QString &text)
{
    const auto s = QStringView(text).trimmed();
    return s.startsWith(u"<task-notification>") ||
           (s.startsWith(u"Delegated task \"") && firstLine(s).contains(u" in child thread ")) ||
           s.startsWith(u"Continue where you left off. Your last turn was cut short") ||
           (s.startsWith(u"Update on pull request #") && s.left(400).contains(u"which T3 Code is watching for you"));
}

bool Learning::scheduledTask(const QString &text)
{
    // The task's name can hold anything, so match T3's own wording around it, on the first line only.
    static const QRegularExpression sent(R"(^\[T3 Code: scheduled task ".*" sent this (?:message|prompt), not the user)");
    const auto s = QStringView(text).trimmed();
    return s.startsWith(u"[T3 Code: scheduled task \"scheduled-task:") || sent.match(firstLine(s)).hasMatch();
}

bool Learning::agentMessage(const QString &text)
{
    static const QRegularExpression sent(R"(^\[T3 Code: the agent in T3 thread .* sent this message, not the user\.?\]$)");
    return sent.match(firstLine(QStringView(text).trimmed())).hasMatch();
}

bool Learning::agentThread(const QString &threadId)
{
    // T3 names a thread after what created it. The user's own threads have a bare UUID.
    return threadId.startsWith("mcp:launch:") || threadId.startsWith("thread:delegated-task:");
}

QString Learning::sourceProject(const QString &ref)
{
    for (const auto &prefix : {learnedFrom, learnedFromAgent})
        if (ref.startsWith(prefix))
            return ref.mid(prefix.size());
    return {};
}

bool Learning::fromAgentThread(const QString &ref)
{
    return ref.startsWith(learnedFromAgent);
}

QString Learning::projectArea(const QString &project)
{
    const auto name = project.startsWith(unverified) ? project.mid(unverified.size()) : project;
    if (name.isEmpty() || name == "Personal")
        return {};
    return "project/" + name.toLower().replace(QRegularExpression("[^a-z0-9._/-]+"), "-");
}

bool Learning::preferenceWording(const QString &text)
{
    static const QRegularExpression wording(
        R"(\b(?:I(?:['’]d| would| do not| don['’]t)? (?:prefer|like|rather)|my preference is|)"
        R"(prefiero|preferir[ií]a|me gusta(?:r[ií]a)?n?|mi preferencia es)\b)",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return wording.match(text.simplified()).hasMatch();
}

bool Learning::creditsUser(const QString &text)
{
    static const QRegularExpression wish(
        R"(\b(?:user|owner|usuari[oa]|dueñ[oa]) (?:(?:has|had|also|always|explicitly|specifically) ){0,2})"
        R"((?:prefer(?:s|red)?|wants?|wanted|likes?|asked|requested|decided|prefiere|quiere|pidió|decidió)\b)",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return wish.match(text.simplified()).hasMatch();
}

bool Learning::notFromUser(const QString &text)
{
    // Relayed requests can still use recalled context, but they are not user statements.
    if (internalPrompt(text) || statusUpdate(text) || scheduledTask(text))
        return true;
    const auto s = QStringView(text).trimmed();
    // T3 states in the first line when a message came from a tool, thread or schedule, in its own
    // words. A task name may contain brackets, so the whole line counts.
    const auto first = firstLine(s);
    static const QRegularExpression attribution(
        R"(^\[T3 Code: .*(?:sent this (?:message|prompt), not the user|not (?:from )?the user typing in this chat)\.?\]$)");
    return attribution.match(first).hasMatch() ||
           s.startsWith(u"## Memory Writing Agent:") ||
           (s.startsWith(u"[assistant-quote-") && ownWords(text).isEmpty());
}

QString Learning::turnId(const QJsonObject &payload) const
{
    if (!spec || !trustedId(payload["session_id"].toString()))
        return {};
    const auto turn = payload[spec->turnField].toString();
    return trustedId(turn) ? turn : QString();
}

QString Learning::recallContext(const QString &session, const QString &turn, qint64 now)
{
    if (!trustedId(session) || !trustedId(turn) || !enabled())
        return {};
    auto q = db.prepare("SELECT question,answer FROM learning_turns WHERE provider=? AND session=? "
                        "AND turn=? AND touched BETWEEN ? AND ? AND answer IS NOT NULL");
    if (!q.bind(1, agent).bind(2, session).bind(3, turn).bind(4, now - idle).bind(5, now).next())
        return {};
    const auto context = q.text(0).left(300) + " " + q.text(1).left(300);
    return SecretFilter::check(context) ? context : QString();
}

Outcome Learning::capture(const QJsonObject &p, bool completed, qint64 now, const QString &threadId)
{
    if (!spec) return Outcome::error("Unknown provider");
    const auto session = p["session_id"].toString(), turn = turnId(p);
    if (!enabled())
        return {};
    auto text = p[completed ? "last_assistant_message" : "prompt"].toString().trimmed();
    bool byAgent = false, report = false;
    if (!completed && notFromUser(text)) {
        byAgent = agentThread(threadId) && (agentMessage(text) || statusUpdate(text));
        if (!byAgent)
            return {};
        // Only the reply to a status report matters. The report itself is never stored or sent.
        report = !agentMessage(text);
        text = report ? QString() : text.section('\n', 1).trimmed();
    } else if (!completed)
        text = ownWords(text);
    if (turn.isEmpty())
        return countEvents(db, key("capture/missing_id"), 1);
    const auto project = safeProject(p["cwd"].toString());
    // What agents tell each other is only kept as project knowledge. A plain folder or a broken
    // checkout names no project.
    if (byAgent && (project == "Personal" || project == unverified + "Personal" ||
                    (!project.startsWith(unverified) && !Scopes::resolve(p["cwd"].toString()).supportsProjectRecall)))
        return {};
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    // Never inspect the transcript, tool output, or hidden context. Drop risky pairs in full.
    if (!enabled())
        return {};
    if ((text.isEmpty() && !report) || !SecretFilter::check(text) || text.contains("<environment_context>") ||
        text.contains("Context handoff (") || text.contains("<brain>")) {
        auto drop = db.prepare(
            "DELETE FROM learning_turns WHERE session=? AND turn=? AND answer IS NULL AND provider=?");
        if (!drop.bind(1, session).bind(2, turn).bind(3, agent).run())
            return drop.outcome();
        BRAIN_TRY(countEvents(db, key("capture/filtered"), 1));
        return tx.commit();
    }
    if (!completed) {
        auto q =
            db.prepare("INSERT OR IGNORE INTO learning_turns(session,turn,project,question,touched,provider,source) "
                       "VALUES(?,?,?,?,?,?,?)");
        if (!q.bind(1, session)
                 .bind(2, turn)
                 .bind(3, project)
                 .bind(4, text.left(questionLimit))
                 .bind(5, now)
                 .bind(6, agent)
                 .bind(7, byAgent ? "agent" : "user")
                 .run())
            return q.outcome();
    } else {
        auto q = db.prepare("UPDATE learning_turns SET answer=?, touched=? WHERE session=? AND turn=? AND "
                            "answer IS NULL AND provider=? AND (project=? OR ?='' OR project=?)");
        const auto folder = p["cwd"].toString();
        const auto former = project.startsWith(unverified) && !QDir(folder).exists()
                                ? project.mid(unverified.size()) : QString();
        if (!q.bind(1, text.left(answerLimit)).bind(2, now).bind(3, session).bind(4, turn).bind(5, agent)
                 .bind(6, project).bind(7, folder.isEmpty() ? QStringLiteral("") : folder)
                 .bind(8, former).run())
            return q.outcome();
    }
    const auto changed = db.changes();
    if (changed || completed) {
        const auto metric = !completed ? "capture/prompts" : changed ? "capture/paired" : "capture/unmatched";
        BRAIN_TRY(countEvents(db, key(metric), 1));
    }
    return tx.commit();
}

QJsonObject Learning::status(qint64 now)
{
    if (!spec) return {};
    auto raw = store.setting(key("learning_limits"));
    auto limits = limitsFrom(raw ? *raw : QString());
    if (!spec->percentages()) {
        if (!limits.contains("weekly_runs")) {
            limits["weekly_runs"] = 21;
            limits["weekly_runs_enabled"] = false;
        }
        for (auto k : {"weekly", "reserve", "weekly_enabled", "reserve_enabled"})
            limits.remove(k);
    }
    QJsonObject out{{"enabled", enabled()}, {"limits", limits}, {"brain_paused", brainPaused(db)},
                    {"recall", recallConfigured()}};
    out["agent"] = agent;
    auto state = store.setting(key("learning"), "off");
    out["mode"] = state ? *state : QString("off");
    auto policy = store.setting(key("learning_auto"));
    const QString mode = policy && *policy == "routine" ? "routine"
                         : policy && *policy == "yes"   ? "auto"
                                                        : "review";
    out["save_policy"] = mode;
    out["automatic"] = mode != "review";
    auto wait = store.setting(key("learning_after"));
    auto info = store.setting(key("learning_notice"));
    out["after"] = wait ? wait->toLongLong() : 0;
    out["notice"] = info ? *info : "";
    // A pre-upgrade installation may still have a wait from the old mandatory limits.
    if (out["after"].toInteger() <= now || (raw && raw->isEmpty() && info && limitNotice(*info, *spec))) {
        out["after"] = 0;
        out["notice"] = "";
    }
    auto q = db.prepare("SELECT COUNT(*),MIN(due) FROM (SELECT MAX(touched)+600 due FROM learning_turns "
                        "WHERE provider=? GROUP BY session,project,source HAVING count(answer)>0)");
    if (q.bind(1, agent).next()) {
        out["queued"] = q.intValue(0);
        out["due"] = q.int64Value(1);
    }
    auto usage = db.prepare("SELECT COUNT(*),SUM(charge),SUM(saved),SUM(pending),SUM(duplicates),MAX(resets),"
                            "(SELECT count(*) FROM learning_runs WHERE provider=?1 AND started > ?2),"
                            "SUM(before_pct<0 OR state IN ('Completed. Usage unavailable.', 'Usage "
                            "uncertain. Waiting for reset.', 'Interrupted')) "
                            ",SUM(tokens) FROM learning_runs WHERE provider=?1 AND resets > ?3");
    usage.bind(1, agent).bind(2, now - 86400).bind(3, now);
    if (usage.next()) {
        out["runs"] = usage.intValue(0);
        out["estimate"] = usage.doubleValue(1);
        out["saved"] = usage.intValue(2);
        out["pending"] = usage.intValue(3);
        out["duplicates"] = usage.intValue(4);
        out["reset"] = usage.int64Value(5);
        out["today"] = usage.intValue(6);
        out["partial"] = usage.intValue(7) > 0;
        out["tokens"] = usage.int64Value(8);
    }
    QJsonArray history;
    auto recent = db.prepare("SELECT started,state,saved,pending,duplicates,batch,charge,id FROM "
                             "learning_runs WHERE provider=? ORDER BY id DESC LIMIT 8");
    recent.bind(1, agent);
    while (recent.next()) {
        auto usage = store.setting("usage/" + QString::number(recent.int64Value(7)));
        auto entry = usage ? QJsonDocument::fromJson(usage->toUtf8()).object() : QJsonObject{};
        entry["time"] = recent.int64Value(0);
        entry["state"] = recent.text(1);
        entry["saved"] = recent.intValue(2);
        entry["pending"] = recent.intValue(3);
        entry["duplicates"] = recent.intValue(4);
        entry["batch"] = recent.text(5);
        entry["charge"] = recent.doubleValue(6);
        history.append(entry);
    }
    out["history"] = history;
    QJsonObject capture;
    for (QString metric : {"prompts", "paired", "filtered", "unmatched", "expired", "brief", "repeated",
                           "missing_id", "internal"}) {
        auto value = store.setting(key("capture/" + metric));
        if (value)
            capture[metric] = value->toLongLong();
    }
    auto waiting = db.prepare("SELECT count(*),count(CASE WHEN touched<=? THEN 1 END) "
                              "FROM learning_turns WHERE provider=? AND answer IS NULL");
    if (waiting.bind(1, now - 3600).bind(2, agent).next()) {
        capture["waiting"] = waiting.intValue(0);
        capture["older_than_hour"] = waiting.intValue(1);
    }
    out["capture"] = capture;
    return out;
}

Outcome Learning::finish(qint64 id, double charge, QString state, qint64 next)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    if (id) {
        auto q = db.prepare("UPDATE learning_runs SET state=?, charge=? WHERE id=?");
        if (!q.bind(1, state).bind(2, charge).bind(3, id).run())
            return q.outcome();
    }
    BRAIN_TRY(store.setSetting(key("learning_after"), QString::number(next)));
    BRAIN_TRY(store.setSetting(key("learning_notice"), next ? state : ""));
    return tx.commit();
}

Result<QJsonArray> Learning::extractImport(Extractor provider, qint64 now, const QJsonArray &input)
{
    if (!spec || !spec->canRefine || provider.agent != agent) return Outcome::error("Provider mismatch.");
    QLockFile lock(db.path() + spec->lockSuffix);
    lock.setStaleLockTime(0);
    if (!lock.tryLock())
        return Outcome::busy("Learning is busy. Try again shortly.");
    if (!enabled())
        return Outcome::error(spec->name + " learning must be enabled for provider extraction.");
    QJsonArray notes;
    BRAIN_TRY(metered(provider, now, [&] { return Result<QJsonArray>(input); }, LearningWork::Import, [&](qint64, const QJsonObject &reply) {
        notes = reply["memories"].toArray();
        return Outcome::success();
    }));
    if (notes.isEmpty()) {
        const auto notice = status(now)["notice"].toString();
        return Outcome::error(notice.isEmpty() ? QString("No memories extracted. Originals unchanged.")
                                               : notice);
    }
    return notes;
}

Outcome Learning::metered(Extractor &provider, qint64 now, const Prepare &prepare, LearningWork work,
                          OnSuccess save)
{
    const bool importing = work == LearningWork::Import, checking = work == LearningWork::Check;
    if (!spec || provider.agent != agent || (importing && !spec->canRefine))
        return Outcome::error("Provider mismatch.");
    auto s = status(now);
    if (s["after"].toInteger() > now || !enabled())
        return {};
    const auto limits = s["limits"].toObject();
    const int daily = limits["daily_enabled"].toBool() ? limits["daily"].toInt() : 0;
    const double weekly = limits["weekly_enabled"].toBool() ? limits["weekly"].toDouble() : 0;
    const int reservePct = limits["reserve_enabled"].toBool() ? limits["reserve"].toInt() : 0;
    const auto spent = s["estimate"].toDouble();
    if (weekly && spent + minimum > weekly)
        return finish(0, 0, "Weekly budget reached", s["reset"].toInteger());
    const int weeklyRuns = limits["weekly_runs_enabled"].toBool() ? limits["weekly_runs"].toInt() : 0;
    const bool weekFull = weeklyRuns && s["runs"].toInt() >= weeklyRuns;
    if (weekFull || (daily && s["today"].toInt() >= daily)) {
        auto oldest = db.prepare(
            "SELECT started FROM learning_runs WHERE provider=? ORDER BY started DESC LIMIT 1 OFFSET ?");
        if (!oldest.bind(1, agent).bind(2, (weekFull ? weeklyRuns : daily) - 1).next())
            return oldest.outcome();
        const auto next = oldest.int64Value(0) + (weekFull ? 7 : 1) * 86400;
        oldest.reset();
        return finish(0, 0, weekFull ? "Weekly budget reached" : "Daily limit reached", next);
    }

    const bool runBased = !spec->percentages();
    const auto before = provider.quota();
    // The owner may have changed the policy during the account check.
    if (!enabled() || status(now)["limits"].toObject() != limits)
        return {};
    if (before.blocked || before.used >= 100)
        return finish(0, 0,
                      runBased ? spec->name + " sign-in unavailable. Check your subscription."
                             : spec->name + " allowance unavailable. Retrying later.",
                      now + retry);
    const bool known =
        before.reset > now && before.reset <= now + 8 * 86400 && before.used >= 0 && before.used <= 100;
    if (!known && (weekly || reservePct))
        return finish(0, 0, "Weekly usage unavailable. Check " + spec->name + " sign-in.", now + retry);
    if (reservePct && before.used >= 100 - reservePct)
        return finish(0, 0, "Preserving your remaining allowance", before.reset);
    // Without a provider window, keep provisional estimates for at most seven days.
    const auto reset = runBased  ? now + 7 * 86400
                       : known ? before.reset
                               : (s["reset"].toInteger() > now ? s["reset"].toInteger() : now + 7 * 86400);
    const double hold = runBased ? 0 : weekly ? weekly - spent : minimum;
    // The last look at what may be sent happens under the write lock. Otherwise a note being made
    // private in another process could be read here as it was, and the insert would then wait for it.
    Transaction last(db);
    BRAIN_TRY(last.status());
    if (!enabled() || status(now)["limits"].toObject() != limits)
        return {};
    const auto request = prepare();
    if (!request || request->isEmpty())
        return request ? Outcome() : request.outcome();
    const auto &input = *request;
    auto reserve = db.prepare("INSERT INTO learning_runs(started,resets,before_pct,charge,state,provider) "
                              "VALUES(?,?,?,?,'Running',?) RETURNING id");
    if (!reserve.bind(1, now)
             .bind(2, reset)
             .bind(3, known ? before.used : -1.)
             .bind(4, hold)
             .bind(5, agent)
             .next())
        return reserve.outcome();
    const qint64 run = reserve.int64Value(0);
    reserve.next();
    BRAIN_TRY(reserve.outcome());
    reserve.reset();
    BRAIN_TRY(last.commit());
    auto reply = provider.extract(input);
    const auto after = runBased || !enabled() ? Allowance{} : provider.quota();
    const bool measured =
        known && after.reset == before.reset && after.used >= before.used && after.used <= 100;
    const bool policyUnchanged = measured || status(now)["limits"].toObject() == limits;
    const double charge = runBased            ? 0
                          : measured        ? qMax(minimum, after.used - before.used)
                          : policyUnchanged ? hold
                                            : minimum;
    QJsonObject counts{{"import", importing}};
    if (measured)
        counts["observed_delta"] = after.used - before.used;
    const auto usage = reply.take("_usage");
    const auto tokens = usage.toObject();
    for (auto key : {"input_tokens", "output_tokens", "cached_input_tokens"})
        if (tokens[key].toInteger(-1) >= 0)
            counts[key] = tokens[key].toInteger();
    BRAIN_TRY(store.setSetting("usage/" + QString::number(run),
                               QString::fromUtf8(QJsonDocument(counts).toJson(QJsonDocument::Compact))));
    auto track = db.prepare("UPDATE learning_runs SET tokens=? WHERE id=?");
    if (!track.bind(1, counts["input_tokens"].toInteger() + counts["output_tokens"].toInteger())
             .bind(2, run)
             .run())
        return track.outcome();
    if (!enabled())
        return finish(run, charge, "Paused during extraction", 0);
    const auto memories = reply.value("memories");
    const auto notes = memories.toArray();
    bool malformed = checking ? !NoteChecks::valid(reply, int(input.size()))
                              : !memories.isArray() || notes.size() > (importing ? 32 : 6);
    if (!importing && !usage.isUndefined() && !usage.isObject())
        malformed = true;
    if (work == LearningWork::Chat && !malformed) {
        malformed = reply.size() != (reply.contains("outdated") ? 2 : 1) || !validOutdated(reply.value("outdated"));
        for (auto item : notes) {
            if (!validLearningNote(item.toObject())) {
                malformed = true;
                break;
            }
        }
    }
    if (malformed)
        return finish(run, charge,
                      importing  ? "Import extraction failed"
                      : checking ? "Note check failed. Retrying later."
                                 : "Extraction failed. Retrying later.",
                      // A failed note check sets its own delay. It must not hold up conversations.
                      importing || checking ? 0 : now + retry);

    // One transaction per batch: notifications never see half a batch, or a suggestion that is
    // about to be auto-saved.
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    if (!enabled()) {
        BRAIN_TRY(finish(run, charge, "Paused during extraction", 0));
        return tx.commit();
    }

    BRAIN_TRY(save(run, reply));
    const bool waitForReset =
        !measured && weekly && policyUnchanged && status(now)["limits"].toObject() == limits;
    BRAIN_TRY(finish(run, charge,
                     waitForReset           ? "Usage uncertain. Waiting for reset."
                     : !measured && !runBased ? "Completed. Usage unavailable."
                     : importing            ? "Import extraction"
                     : checking             ? "Checked saved notes"
                                            : "Completed",
                     waitForReset ? reset : 0));
    return tx.commit();
}

Outcome Learning::process(Extractor provider, qint64 now)
{
    if (!spec || provider.agent != agent)
        return Outcome::error("Provider mismatch.");
    if (!enabled())
        return {};
    QLockFile lock(db.path() + spec->lockSuffix);
    lock.setStaleLockTime(0);
    if (!lock.tryLock())
        return {};
    // A terminated worker may have spent its reservation. Keep that charge until reset.
    auto interrupted =
        db.prepare("UPDATE learning_runs SET state='Interrupted' WHERE state='Running' AND provider=?");
    if (!interrupted.bind(1, agent).run())
        return interrupted.outcome();
    Transaction cleanup(db);
    BRAIN_TRY(cleanup.status());
    // Older builds queued synthetic requests. Exclude them before computing idle
    // time and before any excerpts can reach a provider.
    // The whole question: a quote block can push the user's own comment past any prefix.
    auto legacy = db.prepare("SELECT id,question FROM learning_turns WHERE provider=?");
    legacy.bind(1, agent);
    QList<qint64> internal;
    while (legacy.next())
        if (notFromUser(legacy.text(1)))
            internal.append(legacy.int64Value(0));
    BRAIN_TRY(legacy.outcome());
    for (auto id : internal) {
        auto drop = db.prepare("DELETE FROM learning_turns WHERE id=? AND provider=?");
        if (!drop.bind(1, id).bind(2, agent).run())
            return drop.outcome();
    }
    BRAIN_TRY(countEvents(db, key("capture/internal"), internal.size()));
    auto expired = db.prepare("DELETE FROM learning_turns WHERE provider=? AND answer IS NULL AND touched<?");
    if (!expired.bind(1, agent).bind(2, now - 86400).run())
        return expired.outcome();
    BRAIN_TRY(countEvents(db, key("capture/expired"), db.changes()));
    auto brief = db.prepare("DELETE FROM learning_turns WHERE provider=? AND answer IS NOT NULL "
                            "AND ((length(question)<12 AND length(answer)<15) OR (source='agent' AND length(answer)<?))");
    if (!brief.bind(1, agent).bind(2, agentReplyMinimum).run())
        return brief.outcome();
    BRAIN_TRY(countEvents(db, key("capture/brief"), db.changes()));
    BRAIN_TRY(cleanup.commit());
    auto s = status(now);
    if (!s["queued"].toInt() || s["after"].toInteger() > now || s["due"].toInteger() > now)
        return {};

    // Agents' threads can hold many turns, so the user's own conversations go first. The two never
    // share a run, because different words count as evidence.
    auto first = db.prepare("SELECT session,project,source FROM learning_turns WHERE provider=? GROUP BY session,project,source "
                            "HAVING count(answer)>0 AND max(touched)<=? ORDER BY source='agent',min(id) LIMIT 1");
    if (!first.bind(1, agent).bind(2, now - idle).next())
        return first.outcome();
    const auto session = first.text(0), project = first.text(1), source = first.text(2);
    const bool byAgent = source == "agent";
    const bool uncertain = project.startsWith(unverified);
    const auto projectName = uncertain ? project.mid(unverified.size()) : project;
    first.reset();
    // The first batch after a long idle period may itself contain an expired digest.
    auto purge = db.prepare("DELETE FROM learning_seen WHERE processed<?");
    if (!purge.bind(1, now - 30 * 86400).run())
        return purge.outcome();
    auto rows = db.prepare(
        "SELECT id,question,answer FROM learning_turns WHERE session=? AND provider=? AND project=? AND source=? "
        "AND answer IS NOT NULL ORDER BY id LIMIT 12");
    rows.bind(1, session).bind(2, agent).bind(3, project).bind(4, source);
    QJsonArray input;
    QMap<qint64, QString> selected;
    int size = 0;
    while (rows.next()) {
        // Older builds stored quote envelopes whole. The quoted reply is not the user's.
        auto prompt = ownWords(rows.text(1)), reply = rows.text(2);
        if (size + prompt.size() + reply.size() > 14000)
            break;
        // The same words mean more from the user, so an agent's turn must not mark theirs as seen.
        auto digest = QString::fromLatin1(
            QCryptographicHash::hash((byAgent ? QByteArray("agent\0", 6) : QByteArray()) + project.toUtf8() + '\0' +
                                         prompt.toUtf8() + '\0' + reply.toUtf8(), QCryptographicHash::Sha256)
                .toHex());
        digest.prepend(spec->settingPrefix);
        auto known = db.prepare("SELECT 1 FROM learning_seen WHERE digest=?");
        bool skip = (prompt.isEmpty() && !byAgent) || known.bind(1, digest).next() || selected.values().contains(digest) ||
                    !SecretFilter::check(prompt) || !SecretFilter::check(reply);
        BRAIN_TRY(known.outcome());
        selected.insert(rows.int64Value(0), digest);
        if (!skip) {
            input.append(QJsonObject{{"question", prompt}, {"reply", reply}});
            size += prompt.size() + reply.size();
        }
    }
    BRAIN_TRY(rows.outcome());
    rows.reset();
    auto consume = [&]() -> Outcome {
        Transaction tx(db);
        BRAIN_TRY(tx.status());
        BRAIN_TRY(countEvents(db, key("capture/repeated"), selected.size() - input.size()));
        for (auto it = selected.cbegin(); it != selected.cend(); ++it) {
            auto seen = db.prepare("INSERT OR IGNORE INTO learning_seen VALUES(?,?)");
            if (!seen.bind(1, it.value()).bind(2, now).run())
                return seen.outcome();
            auto drop = db.prepare("DELETE FROM learning_turns WHERE session=? AND id=?");
            if (!drop.bind(1, session).bind(2, it.key()).run())
                return drop.outcome();
        }
        return tx.commit();
    };
    if (input.isEmpty())
        return consume();
    // The notes this session was shown are the ones its conversation can prove wrong.
    QList<Memory> shown;
    const auto prepare = [&]() -> Result<QJsonArray> {
        shown = recalledNotes(session);
        auto request = input;
        if (byAgent)
            request.prepend(QJsonObject{{"agent_thread", true}});
        if (!shown.isEmpty()) {
            QJsonArray list;
            for (const auto &m : std::as_const(shown))
                list.append(QJsonObject{{"note", list.size() + 1}, {"title", m.title}, {"text", m.body.left(600)}});
            request.append(QJsonObject{{"saved_notes", list}});
        }
        const auto area = uncertain ? QString() : projectArea(projectName);
        if (!area.isEmpty()) {
            const auto waiting = waitingSuggestions(area);
            if (!waiting)
                return waiting.outcome();
            if (!waiting->isEmpty())
                request.append(QJsonObject{{"waiting", *waiting}});
        }
        return request;
    };
    return metered(provider, now, prepare, LearningWork::Chat, [&](qint64 run, const QJsonObject &extracted) -> Outcome {
        const auto memories = extracted["memories"].toArray();
        const auto areaName = projectArea(projectName);
        for (const auto &item : extracted["outdated"].toArray()) {
            const auto o = item.toObject();
            const auto quote = o["quote"].toString().trimmed();
            const int index = o["note"].toInt() - 1;
            // As with new memories, only words that are really in the conversation count as evidence.
            const bool said = quote.size() >= 15 && std::any_of(input.cbegin(), input.cend(), [&](const QJsonValue &turn) {
                return (!byAgent && turn["question"].toString().contains(quote)) || turn["reply"].toString().contains(quote);
            });
            // The finding shows its quote wherever the note is readable, so an agent's thread only
            // speaks about its own project's notes.
            const bool about = !byAgent || (!uncertain && index >= 0 && index < shown.size() && shown[index].area == areaName);
            if (said && about && index >= 0 && index < shown.size())
                BRAIN_TRY(NoteChecks(db).recordChat(shown[index], quote, o["reason"].toString(), agent, now));
        }
        const auto batch = "learn_" + QUuid::createUuid().toString(QUuid::Id128).left(14);
        const auto policy = status(now)["save_policy"].toString();
        int saved = 0, pending = 0, duplicates = 0;
        for (auto item : memories) {
            auto o = item.toObject();
            auto kind = parseKind(o["kind"].toString());
            QString title = o["title"].toString().trimmed(), body = o["body"].toString().trimmed();
            if (!kind || title.isEmpty() || title.size() > 110 || body.size() < 10 || body.size() > 900 ||
                !o["sensitive"].isBool() || !SecretFilter::check(title) || !SecretFilter::check(body))
                continue;
            ProposalRequest p;
            p.action = ProposalAction::Add;
            p.importBatchId = batch;
            p.fields.title = title;
            p.fields.body = body;
            p.fields.kind = *kind;
            // Outside a project there is nothing narrower to file under.
            const bool global = o["scope"].toString() == "global" || projectName == "Personal";
            if (*kind == Kind::Preference && (global || globalPreference(body)))
                p.fields.area = "prefs";
            else
                p.fields.area = !global && area::isValid(areaName) ? areaName : QString("general");
            const bool sensitive = uncertain || o["sensitive"].toBool(true) ||
                                   classifyPrivacy(p.fields, false) != Sensitivity::Normal;
            if (sensitive)
                p.fields.sensitivity = Sensitivity::Private;
            // Check the evidence locally. The provider cannot authorize a save on its own.
            const auto quote = o["quote"].toString().trimmed();
            // An assistant saying "I prefer" must never become the user's preference.
            const bool preferenceLike = *kind == Kind::Preference || preferenceWording(body);
            bool quoted = false, fromUser = false, sourced = false, replied = false;
            for (auto turn : input) {
                const auto question = turn.toObject()["question"].toString();
                quoted |= question == body;
                if (quote.size() >= 15) {
                    fromUser |= question.contains(quote);
                    replied |= turn.toObject()["reply"].toString().contains(quote);
                }
            }
            sourced = fromUser || replied;
            // Another agent wrote these requests. Only a reply is evidence, nothing here is the user's
            // own word, and nothing is known about other projects.
            if (byAgent) {
                const bool knowledge = *kind == Kind::Fact || *kind == Kind::Decision || *kind == Kind::Procedure;
                if (!knowledge || preferenceLike || !replied || !area::isValid(areaName) ||
                    creditsUser(title + "\n" + body))
                    continue;
                p.fields.area = areaName;
            }
            const bool supported = preferenceLike ? quoted || fromUser : sourced;
            static const QRegularExpression preference("^(I prefer |I like |Prefiero |Me gusta )",
                                                       QRegularExpression::CaseInsensitiveOption);
            const bool direct = quoted && !body.endsWith('?') && preference.match(body).hasMatch() && *kind == Kind::Preference;
            const bool reviewed = o["review"].toBool(true) || o["change"].toBool(true);
            // Most notes: everything with real evidence that is not sensitive. Instruction-like
            // text, overlaps with saved notes and conflicting values stay in Suggestions below.
            const bool routine = policy == "routine" && supported && *kind != Kind::Event;
            // The user never read an agent's thread, and a real quote can still sit under a wrong claim.
            // So its notes always wait for them, whatever the save policy.
            const bool candidate = !byAgent && !sensitive && (routine || (policy == "auto" && direct && !reviewed));
            // An auto-saved title reaches recall without a human checking it.
            // Keep a subject from the note, never an independent provider claim.
            if (candidate && !detail::containsWord(body.simplified().toCaseFolded(),
                                                   title.simplified().toCaseFolded()))
                p.fields.title.reset();
            if (uncertain)
                p.reason = "Could not verify the original Git project";
            else if (sensitive)
                p.reason = "Sensitive information";
            else if (byAgent)
                p.reason = "From a thread that an agent ran";
            else if (policy == "routine" && !routine)
                p.reason = "Check the source before saving";
            else if (reviewed && policy != "routine")
                p.reason = "Possible change or uncertain information";
            auto result = store.propose(p, Actor::forAgent(agent, session, (byAgent ? learnedFromAgent : learnedFrom) + project));
            if (!result) {
                if (result.rejectReason() == RejectReason::Duplicate)
                    ++duplicates;
                else if (!result.outcome().isRejected())
                    return result.outcome();
                continue;
            }
            // Learned notes keep a stricter bar than authorized imports: a "similar:" flag (a saved
            // note already covers it) also leaves the note in Suggestions.
            bool ready = candidate && result->action == ProposalAction::Add && result->flags.isEmpty() &&
                         result->fields.sensitivity == Sensitivity::Normal;
            if (ready) {
                auto reasons = reviewReasons(db, *result);
                if (!reasons)
                    return reasons.outcome();
                ready = reasons->isEmpty();
            }
            if (ready) {
                auto accepted = store.accept(result->id, Actor::user());
                if (!accepted && accepted.outcome().isConflict()) {
                    ++pending;
                    continue;
                }
                if (!accepted)
                    return accepted.outcome();
                auto mark = db.prepare(
                    "UPDATE proposals SET decided_reason='auto-saved' WHERE id=? AND status='accepted'");
                if (!mark.bind(1, result->id).run())
                    return mark.outcome();
                ++saved;
            } else
                ++pending;
        }
        const int skipped = memories.size() - pending - saved - duplicates;
        if (skipped) {
            const auto key = "usage/" + QString::number(run);
            auto data = store.setting(key);
            if (!data)
                return data.outcome();
            auto counts = QJsonDocument::fromJson(data->toUtf8()).object();
            counts["skipped"] = skipped;
            BRAIN_TRY(store.setSetting(key, QString::fromUtf8(QJsonDocument(counts).toJson(QJsonDocument::Compact))));
        }
        if (pending + saved) {
            auto b = db.prepare("INSERT INTO import_batches(id,source,created_at,count) VALUES(?,?,?,?)");
            if (!b.bind(1, batch)
                     .bind(2, agent)
                     .bind(3, formatTime(QDateTime::currentDateTimeUtc()))
                     .bind(4, pending + saved)
                     .run())
                return b.outcome();
        }
        auto stats = db.prepare("UPDATE learning_runs SET saved=?,pending=?,duplicates=?,batch=? WHERE id=?");
        if (!stats.bind(1, saved)
                 .bind(2, pending)
                 .bind(3, duplicates)
                 .bind(4, pending + saved ? batch : "")
                 .bind(5, run)
                 .run())
            return stats.outcome();
        return consume();
    });
}

QString Learning::recallStatePath(const Paths &paths, const QString &agent, const QString &session)
{
    return paths.cacheDir() + "/" +
           QCryptographicHash::hash((agent + session + paths.databasePath()).toUtf8(), QCryptographicHash::Sha256).toHex() +
           ".json";
}

// The same work is often reported in several chats. Preferences are left out: a user who repeats one means it,
// and Codex's extractor skips whatever is listed here, even in the user's own words.
Result<QJsonArray> Learning::waitingSuggestions(const QString &area)
{
    ProposalFilter filter;
    filter.areaPrefix = area;
    const auto pending = store.proposals(filter);
    if (!pending)
        return pending.outcome();
    QList<Proposal> newest;
    for (const auto &p : *pending)
        if (p.action == ProposalAction::Add && p.effectiveArea == area && !sourceProject(p.sourceRef.value_or("")).isEmpty() &&
            p.fields.kind != Kind::Preference && p.fields.sensitivity.value_or(Sensitivity::Private) == Sensitivity::Normal)
            newest << p;
    std::stable_sort(newest.begin(), newest.end(), [](const Proposal &a, const Proposal &b) { return a.createdAt > b.createdAt; });
    QJsonArray list;
    qsizetype size = 0;
    for (const auto &p : std::as_const(newest)) {
        const auto title = p.fields.title.value_or(""), body = p.fields.body.value_or("").left(600);
        if (!SecretFilter::check(title) || !SecretFilter::check(body))
            continue;
        size += title.size() + body.size();
        if (list.size() == 30 || size > 5000)
            break;
        list.append(QJsonObject{{"title", title}, {"text", body}});
    }
    return list;
}

QList<Memory> Learning::recalledNotes(const QString &session)
{
    QList<Memory> notes;
    if (!NoteChecks::enabled(db))
        return notes;
    QFile file(recallStatePath(Paths::fromEnvironment(), agent, session));
    if (!file.open(QIODevice::ReadOnly))
        return notes;
    const auto state = QJsonDocument::fromJson(file.readAll()).object();
    int size = 0;
    for (auto it = state.constBegin(); it != state.constEnd() && notes.size() < 12; ++it) {
        if (!ids::isMemoryId(it.key()))
            continue;
        // Revoked, private, edited or given a file since: what the session saw is no longer what is saved.
        const auto m = store.getForAgent(it.key(), false);
        if (!m || m->rev != it.value().toInt() || !NoteChecks::unchanged(db, *m))
            continue;
        size += m->title.size() + qMin(m->body.size(), qsizetype(600));
        if (size > 5000)
            break;
        notes.append(*m);
    }
    return notes;
}

Outcome Learning::checkNotes(Extractor provider, qint64 now)
{
    if (!spec || provider.agent != agent)
        return Outcome::error("Provider mismatch.");
    if (!enabled() || !NoteChecks::enabled(db))
        return {};
    const auto due = store.setting("checks/after");
    if (!due)
        return due.outcome();
    const auto s = status(now);
    // Conversations come first: their text is kept for a day, while saved notes can wait.
    if (due->toLongLong() > now || s["after"].toInteger() > now || (s["queued"].toInt() && s["due"].toInteger() <= now))
        return {};
    // Claude's model flagged about twice as many real conflicts as Codex's in the same pairs, so it
    // reads them whenever its learning is on. A limit or a failed sign-in does not hand the notes to
    // the other provider: Settings promises that only switching Claude learning off does.
    const auto chosen = [&] {
        return spec->protocol == Protocol::ClaudePrint ||
               std::none_of(providers().cbegin(), providers().cend(), [&](const Provider &other) {
                   return other.protocol == Protocol::ClaudePrint && Learning(db, other.id).enabled();
               });
    };
    const auto limited = [](const QJsonObject &s) {
        const auto limits = s["limits"].toObject();
        return limits["daily_enabled"].toBool() || limits["weekly_enabled"].toBool() ||
               limits["weekly_runs_enabled"].toBool() || limits["reserve_enabled"].toBool();
    };
    // Under a limit, a check must leave a run for the next conversation, including one that is still
    // waiting for its idle time.
    const auto spare = [&](const QJsonObject &s) {
        const auto limits = s["limits"].toObject();
        return !limited(s) ||
               !(s["queued"].toInt() ||
                 (limits["daily_enabled"].toBool() && s["today"].toInt() + 2 > limits["daily"].toInt()) ||
                 (limits["weekly_runs_enabled"].toBool() && s["runs"].toInt() + 2 > limits["weekly_runs"].toInt()) ||
                 (limits["weekly_enabled"].toBool() && s["estimate"].toDouble() + 2 * minimum > limits["weekly"].toDouble()));
    };
    if (!chosen() || !spare(s))
        return {};
    // Both agents' workers run at once. One reads the notes; the other would only repeat it.
    QLockFile checks(db.path() + ".checks.lock"), lock(db.path() + spec->lockSuffix);
    checks.setStaleLockTime(0);
    lock.setStaleLockTime(0);
    if (!checks.tryLock() || !lock.tryLock())
        return {};
    // The other worker may have finished between the first look and the lock.
    if (const auto again = store.setting("checks/after"); !again || again->toLongLong() > now)
        return again.outcome();
    NoteChecks library(db);
    auto pairs = library.waiting(16, nullptr, now);
    if (!pairs)
        return pairs.outcome();
    int size = 0, count = 0;
    for (; count < pairs->size(); ++count) {
        const auto &pair = pairs->at(count);
        size += pair.a.title.size() + pair.b.title.size() + qMin(pair.a.body.size(), qsizetype(900)) +
                qMin(pair.b.body.size(), qsizetype(900));
        if (count && size > 14000)
            break;
    }
    auto batch = pairs->mid(0, count);
    bool sent = false, read = false;
    Outcome result;
    if (!batch.isEmpty())
        result = metered(provider, now, [&]() -> Result<QJsonArray> {
            // Any of these may have changed since: settings, limits, runs used and conversations queued.
            if (!NoteChecks::enabled(db) || !chosen() || !spare(status(now)))
                return QJsonArray();
            batch.removeIf([&](const NotePair &p) { return !NoteChecks::unchanged(db, p.a) || !NoteChecks::unchanged(db, p.b); });
            sent = !batch.isEmpty();
            return NoteChecks::input(batch);
        }, LearningWork::Check, [&](qint64, const QJsonObject &reply) {
            read = true;
            return library.record(batch, reply, agent, now);
        });
    // The first pass over a library takes many batches. With a limit set, they must not use up what
    // conversations need, so one a day is enough.
    const auto wait = sent && limited(status(now)) ? 86400 : batch.isEmpty() || read ? idle : 2 * retry;
    BRAIN_TRY(store.setSetting("checks/after", QString::number(now + wait)));
    // Otherwise the same pairs would come first again next time, and every time after that.
    if (sent && (!read || !result) && enabled())
        BRAIN_TRY(library.missed(batch, agent, now));
    return result;
}
} // namespace brain

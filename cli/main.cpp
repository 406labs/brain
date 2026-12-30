#include "integration.h"
#include "learner.h"
#include "models.h"
#include "notifier.h"
#include "recall.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTextStream>
#include <memory>
#include <optional>
#include <vector>
#include <brain/audit.h>
#include <brain/backup.h>
#include <brain/database.h>
#include <brain/documents.h>
#include <brain/batches.h>
#include <brain/exporter.h>
#include <brain/imports.h>
#include <brain/notechecks.h>
#include <brain/notifications.h>
#include <brain/privacy.h>
#include <brain/recallbudget.h>
#include <brain/recallstats.h>
#include <brain/reconcile.h>
#include <brain/review.h>
#include <brain/search.h>
#include <brain/store.h>
#include <brain/t3threads.h>
#include <brain/version.h>

using namespace brain;
namespace
{
using Object = QJsonObject;
using Array = QJsonArray;
const auto choices = providerIds().join('|');
const QMap<QString, QString> usage{
    {"search", "QUERY... [--area AREA] [--limit N] [--private] [--cwd DIR]"},
    {"get", "ID [--cwd DIR]"},
    {"add", "TEXT... --area AREA [--title T] [--kind K] [--private] [--keywords LIST] [--batch NAME]"},
    {"update",
     "ID [--rev N] [--text TEXT] [--title T] [--area AREA] [--kind K] [--keywords LIST] [--reason R]"},
    {"supersede", "ID TEXT... [--title T] [--rev N] [--reason R]"},
    {"forget", "ID [--reason R] [--rev N]"},
    {"user",
     "add|update|supersede|archive|restore|history [ID] [fields] [--sensitivity normal|private|sealed]"},
    {"inbox", "list [--area A] [--agent NAME] [--batch KEY] | show ID | accept ID... | accept --all|--batch KEY "
              "[--area A] [--agent NAME] — accept takes [--reviewed] [--on-behalf WHY] | reject ID... [--reason R] | "
              "undo BATCH"},
    {"files", "list [ID] | add ID PATH... [--folder FOLDER] [--create] | move ID FILE... --folder FOLDER [--create] "
              "(documents attached to a note, and their folders; list alone shows the collections. FILE is a number or name "
              "from the list, FOLDER / is no folder, and --create makes a new one. Adding seals the note. "
              "Agents pass --on-behalf WHY, only once the user has asked)"},
    {"scope", "list | add PATTERN --allow LIST [--deny LIST] [--allow-private] | remove ID | test DIR | share-pair DIR | unshare-pair DIR"},
    {"checks", "[status|on|off] [--cwd DIR|--all] | recommend CHECK --keep ID|both|none --why TEXT [--agent NAME] [--cwd DIR] (findings, and suggestions that resemble or change a saved note; advice for the user, who decides in Activity)"},
    {"audit", "[--auto|--suggestions] (prints the prompt for a strong agent) | overview [--private] | suggestions | history | notes [--area AREA] [--private] | "
              "apply FILE|- --model NAME --approved WHY|--auto [--private] [--dry-run]"},
    {"stats", "[--limit N] [--days N] | on | off | reset"},
    {"budget", "[--session-start-bytes N] [--prompt-bytes N] [--prompt-memories N] [--session-bytes N] | reset"},
    {"backup", ""},
    {"reconcile", "[--dry-run]"},
    {"privacy", "classify|undo [--dry-run]"},
    {"doctor", ""},
    {"reindex", ""},
    {"export", "--markdown DIR [--force] (includes sealed notes)"},
    {"import", "--source " + choices + "|file [--file PATH] [--dry-run] [--limit N] | rollback BATCH | refine "
               "BATCH (--dry-run | --preview ID)"},
    {"install", "--agent " + choices + " [--dry-run]"},
    {"uninstall", "--agent " + choices + " [--dry-run]"},
    {"learning", "[--agent " + choices + "] status|enable|pause|resume|disable|run [--all]|check|auto|routine|review|auto-on|recall-on|recall-off "
                 "[--dry-run] | limits [--weekly-runs N|off] [--daily "
                 "N|off] [--weekly PERCENT|off] [--reserve PERCENT|off]"},
    {"notifications", "status|on|off|previews-on|previews-off (previews show suggestion text)"},
    {"hook", "session-start|prompt|compact|stop --agent " + choices}};
struct Usage {};
void require(bool valid)
{
    if (!valid)
        throw Usage{};
}
void check(const Outcome &o)
{
    if (!o)
        throw o;
}
template <class T> T take(Result<T> r)
{
    check(r.outcome());
    return r.take();
}

struct Args {
    QStringList words;
    QMap<QString, QString> options;
    bool json = false;
    explicit Args(QStringList rest)
    {
        const QStringList flags{"private", "allow-private", "all", "force", "dry-run", "json", "reviewed", "auto",
                                "suggestions", "create"};
        while (!rest.isEmpty()) {
            QString w = rest.takeFirst();
            if (w == "--") {
                words += rest;
                break;
            }
            if (!w.startsWith("--")) {
                words << w;
                continue;
            }
            auto k = w.mid(2);
            require(!options.contains(k));
            if (flags.contains(k))
                options[k] = "true";
            else {
                require(!rest.isEmpty() && !rest.first().startsWith("--"));
                options[k] = rest.takeFirst();
            }
        }
        json = options.remove("json");
    }
    void allow(QStringList names = {}) const
    {
        for (auto it = options.begin(); it != options.end(); ++it)
            require(names.contains(it.key()));
    }
    QString opt(QString k, QString fallback = {}) const { return options.value(k, fallback); }
    bool has(QString k) const { return options.contains(k); }
    int number(QString k, int fallback) const
    {
        if (!has(k))
            return fallback;
        bool ok;
        int n = opt(k).toInt(&ok);
        require(ok && n > 0);
        return n;
    }
    QString pop()
    {
        require(!words.isEmpty());
        return words.takeFirst();
    }
    QString one()
    {
        require(words.size() == 1);
        return pop();
    }
    QString text()
    {
        require(!words.isEmpty());
        auto s = words.join(' ');
        words.clear();
        return input(s);
    }
    static QString input(QString s)
    {
        if (s != "-")
            return s;
        QFile f;
        require(f.open(stdin, QIODevice::ReadOnly));
        return QString::fromUtf8(f.readAll()).trimmed();
    }
};
Object ruleJson(const ScopeRule &r)
{
    return {{"id", r.id},
            {"pattern", r.pattern},
            {"allow", Array::fromStringList(r.areasAllowed)},
            {"deny", Array::fromStringList(r.areasDenied)},
            {"allow_private", r.allowPrivate},
            {"priority", r.priority}};
}
QJsonValue scopeCommand(Args &a, Scopes &s)
{
    auto op = a.pop();
    if (op == "add") {
        a.allow({"allow", "deny", "allow-private", "priority"});
        require(a.has("allow") || a.has("deny"));
        ScopeRule r;
        r.pattern = a.one();
        r.areasAllowed = a.opt("allow").split(',', Qt::SkipEmptyParts);
        r.areasDenied = a.opt("deny").split(',', Qt::SkipEmptyParts);
        r.allowPrivate = a.has("allow-private");
        r.priority = a.number("priority", 0);
        return ruleJson(take(s.addRule(r, Actor::user())));
    }
    a.allow();
    if (op == "list") {
        require(a.words.isEmpty());
        Array list;
        for (auto &r : take(s.rules()))
            list.append(ruleJson(r));
        return list;
    }
    if (op == "remove") {
        auto id = a.one().toLongLong();
        require(id > 0);
        check(s.removeRule(id, Actor::user()));
        return Object{{"removed", id}};
    }
    if (op == "share-pair" || op == "unshare-pair") {
        const auto parent = a.one();
        check(s.setPairSharing(parent, op == "share-pair", Actor::user()));
        return Object{{"parent", parent}, {"sharing", op == "share-pair"}};
    }
    require(op == "test");
    auto d = take(s.decide(a.one()));
    return Object{{"folder", d.folder.path},
                  {"allow", Array::fromStringList(d.allowedAreas)},
                  {"deny", Array::fromStringList(d.deniedAreas)},
                  {"allow_private", d.allowPrivate}};
}
QJsonValue inbox(Args &a, Store &store, Database &db)
{
    auto op = a.pop();
    if (op == "show") {
        a.allow();
        return take(store.proposal(a.one())).toJson();
    }
    Array results;
    if (op == "undo") {
        a.allow();
        const auto key = a.one();
        require(!key.trimmed().isEmpty());
        return take(undoBatch(db, key));
    }
    const QStringList acceptOptions{"reviewed", "on-behalf"};
    if (op == "list" || (op == "accept" && (a.has("all") || a.has("batch")))) {
        a.allow(op == "list" ? QStringList{"area", "agent", "batch"}
                             : QStringList{"all", "area", "agent", "batch"} + acceptOptions);
        require(a.words.isEmpty());
        // A blank key would match every suggestion that has no batch at all.
        require(!a.has("batch") || !a.opt("batch").trimmed().isEmpty());
        ProposalFilter f;
        f.agent = a.opt("agent");
        f.areaPrefix = a.opt("area");
        require((!a.has("agent") || !f.agent.trimmed().isEmpty()) &&
                (!a.has("area") || !f.areaPrefix.trimmed().isEmpty()));
        for (auto &p : take(store.proposals(f))) {
            const auto key = batchKey(p);
            if (a.has("batch") && key != a.opt("batch"))
                continue;
            if (op == "list") {
                auto row = p.toJson();
                row["needs_review"] = Array::fromStringList(take(reviewReasons(db, p)));
                row["batch"] = key;
                row["batch_label"] = batchLabel(store, key);
                results.append(row);
            } else
                a.words << p.id;
        }
        if (op == "list")
            return results;
    } else {
        require((op == "accept" || op == "reject") && !a.words.isEmpty());
        a.allow(op == "reject" ? QStringList{"reason"} : acceptOptions);
    }
    if (op == "accept" && a.has("on-behalf"))
        check(checkOnBehalf(a.opt("on-behalf")));
    // An agent saving for the user says so, and why; receipts show it and the batch can be undone.
    const QString decision = a.has("on-behalf") ? onBehalfReason(a.opt("on-behalf")) : QString();
    QStringList skipped, misfiled;
    for (auto &id : a.words) {
        if (op != "accept") {
            results.append(take(store.reject(id, Actor::user(), a.opt("reason"))).toJson());
            continue;
        }
        // Checked in the same transaction as the save, so it can't go stale in between.
        Transaction one(db);
        check(one.status());
        // Suggestions that need the user's own decision are skipped unless they say they reviewed them.
        // Reviewing can't make an area usable, and trying to save it would stop the batch halfway.
        const auto reasons = take(reviewReasons(db, take(store.proposal(id))));
        if (reasons.contains(review::unusableArea()))
            misfiled << id;
        if (a.has("reviewed") ? reasons.contains(review::unusableArea()) : !reasons.isEmpty()) {
            skipped << id + " (" + reasons.join(", ") + ")";
            continue;
        }
        auto accepted = store.accept(id, Actor::user(), {}, decision);
        // Commit even a refusal: a stale proposal is marked as in conflict.
        check(one.commit());
        results.append(take(std::move(accepted)).memory.toJson());
    }
    const QString fixArea = misfiled.isEmpty() ? QString()
                                               : " Correct the area in Activity before saving " + misfiled.join(", ") + ".";
    if (op == "accept" && results.isEmpty() && !skipped.isEmpty())
        throw Outcome::conflict("Needs review: " + skipped.join("; ") + "." +
                                (misfiled.size() == skipped.size()
                                     ? QString() : " Decide in Activity, or pass --reviewed once the user has read it.") + fixArea);
    if (!skipped.isEmpty())
        QTextStream(stderr) << "Skipped, needs review: " << skipped.join("; ") << "." << fixArea << '\n';
    return results;
}

QString plural(int n, const QString &noun) { return QString("%1 %2%3").arg(n).arg(noun, n == 1 ? "" : "s"); }
Array fileRows(const QList<Document> &files, const QMap<qint64, QString> &before = {})
{
    Array rows;
    for (const auto &file : files)
        if (before.value(file.id) != file.name)
            rows.append(Object{{"file", file.id}, {"name", file.name}, {"size", file.size}, {"searchable", file.searchable}});
    return rows;
}
// PDFs and images are read with system frameworks that only the app links.
void attachWithApp(const Object &request)
{
    // `brain` on PATH is a link into the bundle, which NSBundle does not follow.
    const auto tools = QFileInfo(QCoreApplication::applicationFilePath()).canonicalPath();
    const auto app = tools + "/Brain";
    if (!tools.endsWith(".app/Contents/MacOS") || !QFileInfo(app).isExecutable())
        throw Outcome::error("Adding files needs the brain command inside the Brain app. You can also attach them in the window.");
    QProcess reader;
    reader.start(app, {"--attach-files"});
    if (!reader.waitForStarted(5000))
        throw Outcome::error("Could not start Brain to read the files.");
    reader.write(QJsonDocument(request).toJson(QJsonDocument::Compact));
    reader.closeWriteChannel();
    // Text recognition on a long scan is slow. Nothing is saved until every file is read.
    if (!reader.waitForFinished(20 * 60 * 1000)) {
        reader.kill();
        reader.waitForFinished();
        throw Outcome::error("Reading the files took too long. Nothing was added.");
    }
    const auto reply = QJsonDocument::fromJson(reader.readAllStandardOutput()).object();
    if (reader.exitStatus() != QProcess::NormalExit || reader.exitCode() || reply.isEmpty())
        throw Outcome::error(reply["error"].toString("Brain could not read the files. Nothing was added."));
    if (const auto notice = reply["notice"].toString(); !notice.isEmpty())
        QTextStream(stderr) << notice << '\n';
}
QJsonValue filesCommand(Args &a, Database &db, Store &s)
{
    const auto op = a.pop();
    require(op == "list" || op == "add" || op == "move");
    a.allow(op == "list" ? QStringList{"on-behalf"} : QStringList{"on-behalf", "folder", "create"});
    require((op != "move" && !a.has("create")) || a.has("folder"));
    // File names can say as much as a sealed note, so an agent only sees them on request.
    if (a.has("on-behalf"))
        check(checkOnBehalf(a.opt("on-behalf")));
    else if (insideAgent())
        throw Outcome::rejected(RejectReason::Validation,
                                "File names are kept from agents. If the user asked you to manage their files, "
                                "pass --on-behalf \"what they asked for\".");
    Documents documents(db);
    if (op == "list" && a.words.isEmpty()) {
        const auto collections = take(documents.collections());
        Array rows;
        for (auto it = collections.begin(); it != collections.end(); ++it) {
            const auto m = take(s.get(it.key()));
            if (m.status == MemoryStatus::Active)
                rows.append(Object{{"collection", m.id}, {"name", m.activityTitle()}, {"files", it->count},
                                   {"sensitivity", toText(m.sensitivity)}});
        }
        return rows;
    }
    const auto id = a.pop();
    const auto memory = take(s.get(id));
    const auto files = take(documents.list(id));
    if (op == "list") {
        require(a.words.isEmpty());
        return fileRows(files);
    }
    require(!a.words.isEmpty());
    if (memory.status != MemoryStatus::Active)
        throw Outcome::rejected(RejectReason::InvalidState, "Restore this note before changing its files.");
    QMap<qint64, QString> before;
    for (const auto &file : files)
        before.insert(file.id, file.name);
    QString folder;
    if (a.has("folder")) {
        const auto found = folders::resolve(before.values(), a.opt("folder"), a.has("create"));
        if (!found && found.code() == ResultCode::NotFound)
            throw Outcome::notFound(found.message() + " Add --create to make it.");
        folder = take(found);
    }
    if (op == "move") {
        QList<qint64> ids;
        for (const auto &word : a.words) {
            QList<qint64> matches;
            for (const auto &file : files) {
                if (QString::number(file.id) == word || file.name == word) {
                    matches = {file.id};
                    break;
                }
                if (file.name.section('/', -1) == word)
                    matches << file.id;
            }
            if (matches.isEmpty())
                throw Outcome::notFound("No file " + word + " in this note.");
            if (matches.size() > 1)
                throw Outcome::conflict("Several files are named " + word + ". Use the number from brain files list " + id + ".");
            if (!ids.contains(matches.first()))
                ids << matches.first();
        }
        check(documents.move(id, ids, folder));
    } else {
        Array paths;
        for (const auto &word : a.words) {
            if (!QFileInfo::exists(word))
                throw Outcome::notFound("Can't find " + word + ". Nothing was added.");
            paths.append(QFileInfo(word).absoluteFilePath());
        }
        Object request{{"memory", id}, {"paths", paths}};
        if (a.has("folder"))
            request["folder"] = folder;
        attachWithApp(request);
    }
    return fileRows(take(documents.list(id)), before);
}

Memory visible(Store &s, const ScopeDecision &scope, const QString &id)
{
    auto m = s.getForAgent(id, scope.allowPrivate);
    if (!m && m.code() != ResultCode::NotFound)
        throw m.outcome();
    if (!m || !scope.allows(m->area))
        throw Outcome::notFound("memory not found");
    return m.take();
}
QJsonValue change(QString op, Args &a, Store &s, Scopes &scopes)
{
    const bool user = op == "user";
    if (user)
        op = a.pop();
    const auto who = Actor::user();
    QString id;
    if (op != "add")
        id = a.pop();
    if (user && op == "history") {
        a.allow();
        require(a.words.isEmpty());
        Array rows;
        for (const auto &r : take(s.history(id)))
            rows.append(Object{{"snapshot", r.snapshot.toJson()},
                               {"rev", r.rev},
                               {"reason", r.reason},
                               {"changed_by", r.changedBy},
                               {"at", r.at}});
        return rows;
    }
    QStringList opts{"reason"};
    if (!user)
        opts << "session" << "agent" << "batch";
    if (op != "add")
        opts << "rev";
    if (op == "add" || op == "update" || op == "supersede") {
        opts << "title" << "keywords" << "area" << "kind" << "private" << "valid-from" << "valid-until";
        if (user)
            opts << "sensitivity";
        if (op == "update")
            opts << "text";
    }
    a.allow(opts);
    Object fields;
    for (const auto &key : {"title", "area", "kind", "keywords", "sensitivity", "valid-from", "valid-until"})
        if (a.has(key))
            fields[QString(key).replace('-', '_')] = a.opt(key);
    if (a.has("private")) {
        require(!a.has("sensitivity"));
        fields["sensitivity"] = "private";
    }
    if (op == "add" || op == "supersede")
        fields["body"] = a.text();
    if (a.has("text"))
        fields["body"] = Args::input(a.opt("text"));
    require(a.words.isEmpty());
    auto draft = take(MemoryFields::fromJson(fields));
    QString reason = a.opt("reason");
    int rev = a.number("rev", 0);
    if (user) {
        if (op == "add")
            return take(s.create(draft, who, reason)).toJson();
        if (!rev)
            rev = take(s.get(id)).rev;
        if (op == "update")
            return take(s.update(id, rev, draft, who, reason)).toJson();
        if (op == "archive")
            return take(s.archive(id, rev, who, reason)).toJson();
        if (op == "restore")
            return take(s.restore(id, who, rev, reason)).toJson();
        require(op == "supersede");
        return take(s.supersede(id, rev, draft, who, reason)).current.toJson();
    }
    auto scope = take(scopes.decide(QDir::currentPath()));
    ProposalRequest p;
    p.fields = draft;
    p.targetId = id;
    p.action = take(parseProposalAction(op));
    p.reason = reason;
    if (!id.isEmpty()) {
        auto target = visible(s, scope, id);
        p.targetRev = rev ? rev : target.rev;
    }
    auto env = [](const char *k) { return qEnvironmentVariable(k); };
    QString agent = a.opt("agent", env("BRAIN_AGENT"));
    if (agent.isEmpty())
        agent = detectedAgent();
    QString session = env("BRAIN_SESSION");
    if (const auto spec = providerFor(agent); session.isEmpty() && spec)
        session = env(spec->sessionEnv.toLatin1().constData());
    const auto actor = Actor::forAgent(agent, a.opt("session", session));
    // Check before proposing, so a failed name never leaves a suggestion behind.
    if (a.has("batch")) {
        check(checkBatchLabel(a.opt("batch")));
        if (actor.session.isEmpty())
            throw Outcome::rejected(RejectReason::Validation,
                                    "--batch needs an agent session (set --session or run inside Claude Code or Codex).");
    }
    auto added = s.propose(p, actor);
    if (added.rejectReason() == RejectReason::Duplicate) {
        auto match = s.getForAgent(added.relatedId(), scope.allowPrivate);
        if (!match || !scope.allows(match->area))
            throw Outcome::rejected(RejectReason::Duplicate, "duplicate content");
    }
    auto proposal = take(std::move(added));
    if (a.has("batch"))
        check(setBatchLabel(s, batchKey(proposal), a.opt("batch")));
    Array flags;
    for (const auto &flag : proposal.flags) {
        if (flag.startsWith("similar:")) {
            auto m = s.getForAgent(flag.mid(8), scope.allowPrivate);
            if (!m || !scope.allows(m->area))
                continue;
        }
        flags.append(flag);
    }
    return Object{{"id", proposal.id},
                  {"batch", batchKey(proposal)},
                  {"flags", flags},
                  {"status", "pending"},
                  // Agents relay this. They must not report the note as saved.
                  {"message", "waiting for approval in the inbox. Not saved yet: the user accepts it in Brain's "
                              "Activity."}};
}

QJsonValue run(QString cmd, Args &a)
{
    if (cmd == "install" || cmd == "uninstall") {
        a.allow({"agent", "dry-run"});
        require(a.words.isEmpty() && a.has("agent"));
        return take(configureHooks(a.opt("agent"), cmd == "install", a.has("dry-run")));
    }
    const auto part = cmd == "audit" ? a.words.value(0) : QString();
    if (cmd == "audit" && part.isEmpty()) {
        a.allow({"auto", "suggestions"});
        require(!a.has("auto") || !a.has("suggestions"));
        const auto cli = "'" + QCoreApplication::applicationFilePath().replace("'", "'\\''") + "'";
        // Before the agent reads anything, and so before any note is sent to its provider.
        Database db;
        const auto library = Paths::fromEnvironment().databasePath();
        if ((a.has("auto") || a.has("suggestions")) && QFileInfo::exists(library)) {
            check(db.open(library, {Database::Mode::ReadOnly, 3000}));
            if (Learning::brainPaused(db))
                throw Outcome::rejected(RejectReason::InvalidState, "Brain is paused, so automatic audits are too. Stop here.");
        }
        return Object{{"prompt", a.has("suggestions") ? suggestionsPrompt(cli) : auditPrompt(cli, a.has("auto"))}};
    }
    const auto paths = Paths::fromEnvironment();
    Database db;
    bool read = (cmd == "files" && a.words.value(0) == "list") || cmd == "search" || cmd == "get" || part == "overview" || part == "notes" || part == "suggestions" || part == "history" ||
                ((cmd == "reconcile" || cmd == "privacy") && a.has("dry-run"));
    check(db.open(paths.databasePath(), {read ? Database::Mode::ReadOnly : Database::Mode::ReadWrite, 3000}));
    Store s(db);
    Scopes scopes(db);
    if (cmd == "files")
        return filesCommand(a, db, s);
    if (cmd == "audit") {
        a.pop();
        if (part == "overview" || part == "notes") {
            a.allow(part == "notes" ? QStringList{"private", "area"} : QStringList{"private"});
            require(a.words.isEmpty());
            if (part == "overview")
                return take(auditOverview(db, a.has("private")));
            return take(auditNotes(db, a.opt("area"), a.has("private")));
        }
        if (part == "suggestions") {
            a.allow({});
            require(a.words.isEmpty());
            return take(auditSuggestions(db));
        }
        if (part == "history") {
            a.allow({});
            require(a.words.isEmpty());
            Array rows;
            for (const auto &run : take(decisionRuns(db)).mid(0, 20)) {
                Object row{{"at", run.at}, {"model", run.model}, {"saved", run.saved}, {"dismissed", run.dismissed},
                           {"kept_both", run.keptBoth}, {"left", run.left.size()}, {"undone", run.undone}};
                if (!run.undone && !run.ids.isEmpty())
                    row["undo"] = "brain inbox undo " + run.key;
                rows.append(row);
            }
            return rows;
        }
        require(part == "apply");
        a.allow({"model", "approved", "auto", "private", "dry-run"});
        AuditRun audit;
        audit.agent = qEnvironmentVariable("BRAIN_AGENT", detectedAgent());
        if (audit.agent.isEmpty())
            audit.agent = "cli";
        audit.model = a.opt("model");
        audit.why = a.opt("approved");
        audit.automatic = a.has("auto");
        audit.allowPrivate = a.has("private");
        require(a.has("model") && !(audit.automatic && (a.has("approved") || audit.allowPrivate)) &&
                (audit.automatic || a.has("approved") || a.has("dry-run")));
        const auto name = a.one();
        QFile file(name);
        if (name == "-" ? !file.open(stdin, QIODevice::ReadOnly) : !file.open(QIODevice::ReadOnly))
            throw Outcome::notFound("Can't read " + name + ".");
        const auto plan = take(parseAuditPlan(file.readAll()));
        if (plan.contains("suggestions") || plan.contains("checks")) {
            // No backup: undo reverses every decision, and frequent runs would push out older backups.
            require(!audit.allowPrivate);
            audit.dryRun = a.has("dry-run");
            auto report = take(decideSuggestions(db, plan, audit));
            if (report.contains("batch"))
                report["undo"] = "brain inbox undo " + report["batch"].toString();
            return report;
        }
        // Rehearsed first: old backups make room for new ones, so a run with nothing to do makes none.
        audit.dryRun = true;
        auto report = take(applyAudit(db, plan, audit));
        if (a.has("dry-run"))
            return report;
        if (report["saved"].toInt() + report["waiting"].toInt() == 0) {
            report["dry_run"] = false;
            return report;
        }
        const auto backup = take(Backup(db, paths).create()).path;
        audit.dryRun = false;
        report = take(applyAudit(db, plan, audit));
        report["backup"] = backup;
        if (report.contains("batch"))
            report["undo"] = "brain inbox undo " + report["batch"].toString();
        announceSuggestions(db);
        return report;
    }
    if (cmd == "privacy") {
        a.allow({"dry-run"});
        const auto action = a.one();
        require(action == "classify" || action == "undo");
        return take(classifyImports(db, a.has("dry-run"), action == "undo"));
    }
    if (cmd == "reconcile") {
        a.allow({"dry-run"});
        require(a.words.isEmpty());
        return take(reconcileLibrary(db, a.has("dry-run")));
    }
    if (cmd == "learning") {
        auto op = a.one();
        auto agent = a.opt("agent", defaultAgent);
        const auto spec = providerFor(agent);
        require(spec != nullptr);
        a.allow(op == "limits"   ? QStringList{"agent", "daily", "weekly", "reserve", "weekly-runs"}
                : op == "enable" ? QStringList{"dry-run", "agent"}
                : op == "run"    ? QStringList{"all", "agent"}
                                 : QStringList{"agent"});
        require(!a.has("all") || !a.has("agent"));
        Learning learning(db, agent);
        if (op == "limits") {
            Object changes;
            for (auto key : {"daily", "weekly", "reserve", "weekly-runs"}) {
                if (!a.has(key))
                    continue;
                const auto value = a.opt(key);
                bool valid = false;
                const double n = value.toDouble(&valid);
                require(value == "off" || (valid && n > 0 && n <= 10080));
                changes[QString(key).replace("-", "_")] = value == "off" ? 0 : n;
            }
            if (!changes.isEmpty())
                check(learning.setLimits(changes));
            return learning.status(QDateTime::currentSecsSinceEpoch())["limits"];
        } else if (op == "enable") {
            auto plan = take(configureHooks(agent, true, true, true));
            if (a.has("dry-run")) {
                plan["scheduler"] = learningScheduler + " runs every minute at login for each agent with learning on";
                plan["notice"] = "After 10 idle minutes, send short prompt and reply excerpts to " +
                                 spec->name + " using your allowance. This includes T3 Code threads that agents start.";
                return plan;
            }
            if (spec->checkSubscription && extractorFor(*spec).quota().blocked)
                throw Outcome::error("Sign in with a " + spec->name + " subscription first.");
            check(scheduleLearning(true, agent, [&] {
                auto install = configureHooks(agent, true, false, true, [&] { return learning.configure("enable"); });
                return install.outcome();
            }));
        } else if (QStringList{"pause", "resume", "disable", "routine", "auto", "review",
                               "auto-on", "recall-on", "recall-off"}.contains(op)) {
            check(learning.configure(op));
            if (op == "disable")
                check(scheduleLearning(false, agent, {}, [&] {
                    for (const auto &p : providers())
                        if (Learning(db, p.id).scheduled())
                            return true;
                    return false;
                }));
        } else if (op == "check") {
            auto quota = extractorFor(*spec).quota();
            if (!spec->percentages())
                return Object{{"signed_in", !quota.blocked}};
            return Object{
                {"weekly_available", quota.used >= 0 && quota.reset > QDateTime::currentSecsSinceEpoch()}};
        } else if (op == "run" && a.has("all")) {
            // One child per agent, so a slow provider call doesn't delay the others.
            std::vector<std::unique_ptr<QProcess>> runs;
            for (const auto &p : providers()) {
                if (!Learning(db, p.id).enabled())
                    continue;
                auto &run = runs.emplace_back(std::make_unique<QProcess>());
                run->setProcessChannelMode(QProcess::ForwardedChannels);
                run->setObjectName(p.id);
                run->start(QCoreApplication::applicationFilePath(), {"learning", "run", "--agent", p.id});
            }
            QStringList failed;
            for (auto &run : runs) {
                if (!run->waitForFinished(10 * 60 * 1000)) {
                    run->kill();
                    run->waitForFinished(2000);
                }
                if (run->exitStatus() != QProcess::NormalExit || run->exitCode() != 0)
                    failed << run->objectName();
            }
            if (!failed.isEmpty())
                throw Outcome::error("Learning failed for " + failed.join(", "));
            return Object{};
        } else if (op == "run") {
            auto now = QDateTime::currentSecsSinceEpoch();
            const auto saved = learning.status(now)["saved"].toInt();
            check(learning.process(extractorFor(*spec), now));
            announceSuggestions(db);
            check(learning.checkNotes(extractorFor(*spec, LearningWork::Check), now));
            if (learning.enabled())
                (void)maintainLibrary(db);
            if (learning.status(now)["saved"].toInt() > saved)
                (void)indexNotes(db, activeModel(db));
            return Object{};
        } else
            require(op == "status");
        auto result = learning.status(QDateTime::currentSecsSinceEpoch());
        return result;
    }
    if (cmd == "scope")
        return scopeCommand(a, scopes);
    if (cmd == "inbox")
        return inbox(a, s, db);
    if (cmd == "notifications") {
        a.allow();
        const auto op = a.words.isEmpty() ? QString("status") : a.one();
        Notifications n(db);
        if (op == "on" || op == "off")
            check(n.setEnabled(op == "on"));
        else if (op == "previews-on" || op == "previews-off")
            check(n.setPreviews(op == "previews-on"));
        else
            require(op == "status");
        return Object{{"enabled", n.enabled()}, {"previews", n.previews()}};
    }
    if (cmd == "get") {
        a.allow({"cwd"});
        Transaction snapshot(db, Database::TransactionMode::Deferred);
        check(snapshot.status());
        auto note = visible(s, take(scopes.decide(a.opt("cwd", QDir::currentPath()))), a.one());
        check(snapshot.commit());
        return note.toJson();
    }
    if (cmd == "search") {
        a.allow({"cwd", "area", "private", "limit"});
        SearchRequest r;
        const auto cwd = a.opt("cwd", QDir::currentPath());
        r.scope = take(scopes.decide(cwd));
        r.query = a.text();
        r.areaFilter = a.opt("area");
        r.limit = a.number("limit", 10);
        require(r.limit <= 200);
        r.includePrivate = a.has("private");
        Array rows;
        const auto hits = take(hybrid(db, r));
        if (!hits.isEmpty() && !canDeliver(db, cwd, hits, {}, r.includePrivate))
            throw Outcome::conflict("Memory or access changed during search. Try again.");
        for (const auto &m : hits) {
            Object evidence{{"exact", m.evidence.exact}};
            if (m.evidence.cosine)
                evidence["cosine"] = *m.evidence.cosine;
            if (m.evidence.bm25)
                evidence["bm25"] = *m.evidence.bm25;
            rows.append(Object{{"id", m.id},
                               {"title", m.title},
                               {"snippet", m.snippet},
                               {"area", m.area},
                               {"kind", toText(m.kind)},
                               {"sensitivity", toText(m.sensitivity)},
                               {"rev", m.rev},
                               {"provenance", toText(m.provenance)},
                               {"updated_at", m.updatedAt},
                               {"evidence", evidence}});
        }
        return rows;
    }
    if (cmd == "import") {
        if (a.words.value(0) == "refine") {
            a.pop();
            a.allow({"dry-run", "preview"});
            require(a.has("dry-run") != a.has("preview"));
            require(a.has("dry-run") || !a.opt("preview").trimmed().isEmpty());
            const auto batch = a.one();
            const auto owner = take(importProvider(db, batch));
            return take(refineImport(db, batch, extractorFor(*providerFor(owner), LearningWork::Import), a.opt("preview")));
        }
        if (!a.words.isEmpty()) {
            a.allow();
            require(a.pop() == "rollback");
            return take(undoImport(db, a.one()));
        }
        a.allow({"source", "file", "limit", "dry-run"});
        require(a.has("source"));
        return take(importNotes(db, a.opt("source"), a.opt("file"), a.number("limit", 0), a.has("dry-run")));
    }
    if (cmd == "export") {
        a.allow({"markdown", "force"});
        require(a.words.isEmpty() && !a.opt("markdown").isEmpty());
        auto x = take(Exporter(db).toMarkdown(a.opt("markdown"), a.has("force")));
        return Object{{"path", x.directory}, {"files", x.files}};
    }
    if (cmd == "budget") {
        QStringList names;
        for (const auto &limit : RecallBudget::limits())
            names << QString(limit.key).replace('_', '-');
        a.allow(names);
        if (!a.words.isEmpty()) {
            require(a.one() == "reset");
            check(RecallBudget::reset(db));
        }
        for (const auto &name : names)
            if (a.has(name))
                check(RecallBudget::set(db, QString(name).replace('-', '_'), a.number(name, 0)));
        return RecallBudget::load(db).toJson();
    }
    if (cmd == "stats") {
        a.allow({"limit", "days"});
        RecallStats stats(db, paths);
        const auto op = a.words.isEmpty() ? QString() : a.one();
        if (op == "on" || op == "off") {
            check(stats.setEnabled(op == "on"));
            return Object{{"enabled", op == "on"}};
        }
        if (op == "reset") {
            check(stats.reset());
            return Object{{"reset", true}};
        }
        require(op.isEmpty());
        take(stats.ingest());
        return take(stats.report(a.number("limit", 10), a.number("days", 30)));
    }
    if (cmd == "checks") {
        NoteChecks checks(db);
        // A finding quotes its notes, so a folder sees only those it could read with `brain get`.
        const auto folder = a.opt("cwd", QDir::currentPath());
        // Suggestions waiting beside a similar saved note, or to change one, need the same kind of decision.
        const auto listed = [&](const std::function<bool(const QString &)> &allows, bool allowPrivate) {
            auto result = take(checks.status(allows));
            int outside = 0;
            Array rows;
            for (const auto &c : take(similarCards(db, allows ? allows : [](const QString &) { return true; }, allowPrivate, &outside))) {
                Object row{{"check", c.check}, {"action", toText(c.proposal.action)}, {"id", c.proposal.id},
                           {"title", c.proposal.fields.title.value_or(QString())}, {"area", c.proposal.effectiveArea},
                           {"proposed", c.proposal.fields.toJson()},
                           {"other_id", c.note.id}, {"other_title", c.note.title}, {"other_area", c.noteArea}};
                if (c.proposal.targetId)
                    row["target_id"] = *c.proposal.targetId;
                if (c.advice)
                    row["recommendation"] = Object{{"keep", c.advice->choice == "both"      ? QString("both")
                                                            : c.advice->choice == "replace" ? c.proposal.id
                                                                                            : c.note.id},
                                                   {"why", c.advice->why}, {"agent", c.advice->agent}};
                rows.append(row);
            }
            result["suggestions"] = rows;
            result["outside"] = result["outside"].toInt() + outside;
            return result;
        };
        if (a.words.value(0) == "recommend") {
            a.pop();
            a.allow({"keep", "why", "agent", "cwd"});
            const auto key = a.one();
            const auto id = key.toLongLong();
            const bool suggestion = key.contains('/');
            const auto keep = a.opt("keep");
            require((id > 0 || suggestion) && !keep.isEmpty() && a.has("why"));
            // Standard input can take a while, and the owner may change the folder's access meanwhile.
            const auto why = Args::input(a.opt("why"));
            Transaction tx(db);
            check(tx.status());
            const auto scope = take(scopes.decide(folder));
            const auto allows = [&](const QString &area) { return scope.allows(area); };
            const auto agent = a.opt("agent", qEnvironmentVariable("BRAIN_AGENT", detectedAgent()));
            if (suggestion) {
                const auto cards = take(similarCards(db, allows, scope.allowPrivate));
                const auto c = std::find_if(cards.cbegin(), cards.cend(), [&](const auto &x) { return x.check == key; });
                if (c == cards.cend())
                    throw Outcome::notFound("No open suggestion has that check here. Run brain checks again: it may be "
                                            "settled, changed or in another project.");
                check(adviseSimilar(db, key, keep == "both"           ? QString("both")
                                             : keep == c->proposal.id ? QString("replace")
                                             : keep == c->note.id     ? QString("dismiss")
                                                                      : QString(), why, agent));
                const auto result = listed(allows, scope.allowPrivate);
                check(tx.commit());
                return result;
            }
            const auto open = take(checks.open());
            const auto f = std::find_if(open.cbegin(), open.cend(), [&](const auto &x) {
                return x.id == id && allows(x.note.area) && (!x.other || allows(x.other->area));
            });
            if (f == open.cend())
                throw Outcome::notFound("No open finding has that number here. Run brain checks again: it may be "
                                        "settled, changed or in another project.");
            // The user reads what stays, while settling names what goes.
            const QString choice = f->other ? keep == "both"            ? QString("keep")
                                              : keep == f->note.id      ? f->other->id
                                              : keep == f->other->id    ? f->note.id
                                                                        : QString()
                                   : keep == f->note.id ? QString("keep")
                                   : keep == "none"     ? f->note.id
                                                        : QString();
            check(checks.advise(id, choice, why, agent));
            const auto result = listed(allows, scope.allowPrivate);
            check(tx.commit());
            return result;
        }
        a.allow({"cwd", "all"});
        require(!a.has("cwd") || !a.has("all"));
        const auto op = a.words.isEmpty() ? QString("status") : a.one();
        if (op == "on" || op == "off")
            check(checks.setEnabled(op == "on"));
        else
            require(op == "status");
        // Access and findings from the same moment.
        Transaction snapshot(db, Database::TransactionMode::Deferred);
        check(snapshot.status());
        const auto scope = take(scopes.decide(folder));
        const auto result = a.has("all") ? listed({}, false)
                                         : listed([&](const QString &area) { return scope.allows(area); }, scope.allowPrivate);
        check(snapshot.commit());
        return result;
    }
    if (cmd == "backup" || cmd == "reindex" || cmd == "doctor") {
        a.allow();
        require(a.words.isEmpty());
        if (cmd == "backup")
            return Object{{"path", take(Backup(db, paths).create()).path}};
        if (cmd == "reindex") {
            check(s.rebuildSearchIndex());
            return Object{{"fts", "rebuilt"}, {"embedded", take(indexNotes(db, activeModel(db)))}};
        }
        check(db.integrityCheck());
        check(s.checkSearchIndex());
        return Object{{"database", db.path()},
                      {"cache", paths.cacheDir()},
                      {"schema", take(db.schemaVersion())},
                      {"integrity", "ok"},
                      {"fts5", true},
                      {"memories", take(s.list()).size()},
                      {"pending", take(s.proposals()).size()},
                      {"model", activeModel(db)},
                      {"t3_threads", t3::status()},
                      {"hooks", hookStatus()}};
    }
    auto result = change(cmd, a, s, scopes);
    if (cmd != "user")
        announceSuggestions(db);
    return result;
}
QString line(const Object &o)
{
    if (o.contains("prompt"))
        return o["prompt"].toString().trimmed();
    if (o.contains("collection"))
        return o["collection"].toString() + "  " + o["name"].toString() + "  (" + plural(o["files"].toInt(), "file") + ")";
    if (o.contains("file"))
        return QString::number(o["file"].toInteger()) + "  " + o["name"].toString();
    if (o.contains("message")) {
        const auto flags = o["flags"].toVariant().toStringList();
        return o["id"].toString() + " " + o["message"].toString() +
               (flags.isEmpty() ? QString() : " Flags for review: " + flags.join(", ") + ".");
    }
    if (o.contains("title"))
        return o["id"].toString() + "  " + o["area"].toString() + "  " + o["title"].toString() + "\n" +
               o.value(o.contains("snippet") ? "snippet" : "body").toString();
    if (o.contains("fields"))
        return o["id"].toString() + " " + o["action"].toString() + " " + o["area"].toString() + " " +
               o["fields"].toObject()["body"].toString() + " " +
               o["flags"].toVariant().toStringList().join(", ");
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)).trimmed();
}
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName("Brain");
    auto args = app.arguments().mid(1);
    QTextStream out(stdout), err(stderr);
    QString cmd = args.isEmpty() ? "--help" : args.takeFirst();
    if (cmd == "--version") {
        out << "brain " << version() << '\n';
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || (usage.contains(cmd) && args.value(0) == "--help")) {
        out << "Brain " << version() << "  |  --json for structured output, - for stdin\n";
        for (auto it = usage.begin(); it != usage.end(); ++it)
            if (cmd.startsWith('-') || cmd == it.key())
                out << "  brain " << it.key() << " " << it.value() << '\n';
        out << "AREA: prefs (the user's habits everywhere), general, or project/NAME (one project).\n"
               "K: fact|preference|decision|procedure|person|event|reference.\n"
               "Agent changes await inbox approval. inbox accept skips suggestions that need the user's decision\n"
               "(instruction-like, sensitive, changes a user's note, conflicts with another note); --reviewed\n"
               "accepts them once the user has read them. An area that folders don't recall must be corrected first.\n"
               " --on-behalf WHY records that the user asked an agent to\n"
               "save them; inbox undo BATCH reverses a whole batch. Claude Code and Codex sessions are attributed automatically;\n"
               "otherwise use --agent NAME and --session ID.\n";
        return 0;
    }
    try {
        require(usage.contains(cmd));
        Args a(args);
        if (cmd == "hook") {
            a.allow({"agent"});
            return hook(a.one(), a.opt("agent"));
        }
        auto result = run(cmd, a);
        QString text;
        QTextStream shown(&text);
        if (a.json)
            shown << (result.isArray() ? QJsonDocument(result.toArray()) : QJsonDocument(result.toObject()))
                         .toJson(QJsonDocument::Compact)
                  << '\n';
        else if (result.isArray()) {
            for (auto item : result.toArray())
                shown << line(item.toObject()) << '\n';
        } else
            shown << line(result.toObject()) << '\n';
        shown.flush();
        if (cmd == "search" || cmd == "get") {
            QStringList hits;
            if (cmd == "get")
                hits << result.toObject()["id"].toString();
            else
                for (const auto &hit : result.toArray())
                    hits << hit.toObject()["id"].toString();
            const auto agent = qEnvironmentVariable("BRAIN_AGENT", detectedAgent());
            publishRecall(agent, hits);
            // Counts only. The owner can turn statistics off, so check before touching the queue.
            const auto paths = Paths::fromEnvironment();
            Database db;
            if (!hits.isEmpty() && db.open(paths.databasePath(), {Database::Mode::ReadOnly, 50}) &&
                RecallStats::enabled(db))
                RecallStats::enqueue(paths, {QDateTime::currentSecsSinceEpoch(),
                                             providerFor(agent) ? agent : QString("cli"), RecallTrigger::Explicit, hits,
                                             text.toUtf8().size()});
        }
        if ((cmd == "user" && args.value(0) != "history") || (cmd == "files" && args.value(0) == "add") || (cmd == "inbox" && (args.value(0) == "accept" || args.value(0) == "undo")) ||
            (cmd == "audit" && args.value(0) == "apply" && !args.contains("--dry-run"))) {
            Database db;
            if (db.open(Paths::fromEnvironment().databasePath())) {
                auto indexed = indexNotes(db, activeModel(db));
                if (!indexed)
                    err << "Saved. Indexing deferred. " << indexed.message() << '\n';
            }
        }
        out << text;
        return 0;
    } catch (const Usage &) {
        if (cmd == "hook")
            return 0;
        err << "Usage: brain " << (usage.contains(cmd) ? cmd + " " + usage[cmd] : "--help") << '\n';
        return 2;
    } catch (const Outcome &o) {
        if (cmd == "hook")
            return 0;
        err << o.message() << '\n';
        return o.isConflict() ? 4 : o.isRejected() ? 3 : 1;
    }
}

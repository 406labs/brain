#include "brain/batches.h"
#include "internal_p.h"

#include "brain/database.h"
#include "brain/documents.h"
#include "brain/imports.h"
#include "brain/notechecks.h"
#include "brain/secretfilter.h"
#include "brain/store.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace brain {

namespace {
const QString undoneReason = QStringLiteral("Batch undone");
const QString decidedPrefix = QStringLiteral("audit-decided/");
const QString onBehalfPrefix = QStringLiteral("on behalf of the user: ");

bool importBatch(Database &db, const QString &key)
{
    auto q = db.prepare("SELECT 1 FROM import_batches WHERE id=?");
    q.bind(1, key);
    return q.next();
}

// Session ids may be long, and setting keys are limited to 100 characters.
QString settingKey(const QString &prefix, const QString &key)
{
    return prefix + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex());
}

Outcome noSecret(const QString &text, const QString &what)
{
    const auto check = SecretFilter::check(text);
    if (check)
        return Outcome::success();
    return Outcome::rejected(RejectReason::Secret, what + " " + check.reason());
}
} // namespace

QString batchKey(const Proposal &p)
{
    if (p.importBatchId && !p.importBatchId->isEmpty())
        return *p.importBatchId;
    if (p.sourceSession && !p.sourceSession->isEmpty())
        return "session:" + p.sourceAgent.value_or("agent") + "/" + *p.sourceSession;
    return {};
}

QString batchLabel(Store &store, const QString &key)
{
    if (key.isEmpty())
        return {};
    auto label = store.setting(settingKey("batch-label/", key));
    return label ? *label : QString();
}

Outcome checkBatchLabel(const QString &label)
{
    if (label.simplified().isEmpty())
        return Outcome::rejected(RejectReason::Validation, "A batch name can't be empty.");
    return noSecret(label, "The batch name");
}

Outcome setBatchLabel(Store &store, const QString &key, const QString &label)
{
    if (key.isEmpty())
        return Outcome::rejected(RejectReason::Validation, "A batch name needs an agent session or an import.");
    BRAIN_TRY(checkBatchLabel(label));
    return store.setSetting(settingKey("batch-label/", key), label.simplified().left(80));
}

bool batchUndone(Store &store, const QString &key)
{
    auto at = store.setting(settingKey("batch-undone/", key));
    return at && !at->isEmpty();
}

QString onBehalfWhy(Store &store, const Proposal &p)
{
    const auto reason = p.decidedReason.value_or("");
    if (reason.startsWith(onBehalfPrefix))
        return reason.mid(onBehalfPrefix.size()).section("; ", 0, 0);
    // Kept apart when the decided reason had to stay the area-privacy marker.
    auto kept = store.setting("on-behalf/" + p.id);
    return kept && kept->startsWith(onBehalfPrefix) ? kept->mid(onBehalfPrefix.size()) : QString();
}

QString acceptedBy(Store &store, const Proposal &p)
{
    if (p.decidedReason.value_or("") == "auto-saved")
        return "auto";
    if (!onBehalfWhy(store, p).isEmpty())
        return "agent";
    return "user";
}

QString onBehalfReason(const QString &why)
{
    return onBehalfPrefix + why.simplified().left(200);
}

Outcome checkOnBehalf(const QString &why)
{
    if (why.simplified().isEmpty())
        return Outcome::rejected(RejectReason::Validation, "Say why the user asked for this save.");
    return noSecret(why, "The reason");
}

namespace {
// The revision a proposal produced on a memory, found by the reason its accept recorded. Zero
// when the accept changed nothing, or when the revision was not written by that proposal.
Result<int> producedBy(Store &store, const QString &memoryId, const QString &prefix)
{
    auto revisions = store.history(memoryId);
    if (!revisions)
        return revisions.outcome();
    for (const auto &r : *revisions)
        if (r.reason == prefix || r.reason.startsWith(prefix + ": "))
            return r.rev;
    return 0;
}

struct Step {
    Proposal proposal;
    QString memoryId;
    int produced = 0;     // the revision the accept wrote on memoryId
    QString oldId;        // supersede: the replaced memory
    int oldProduced = 0;  // the revision that superseded oldId
    QString linkId;       // "Replace old" on a conflict card: the note archived with this save
    int linkProduced = 0; // the revision that archived linkId
};

// A rejected step (another version now active, a revision moved) is skipped, not fatal.
bool skippable(const Outcome &o)
{
    return o.isConflict() || o.isRejected();
}
} // namespace

Result<QStringList> conflictReplaced(Store &store, const QString &proposalId)
{
    auto link = store.setting("conflict-replaced/" + proposalId);
    if (!link)
        return link.outcome();
    if (link->isEmpty())
        return QStringList{};
    return QStringList{link->section(':', 0, 0), link->section(':', 1, 1)};
}

namespace {
DecisionRun decisionRun(const QString &stored)
{
    const auto o = QJsonDocument::fromJson(stored.toUtf8()).object();
    return {o["batch"].toString(), o["at"].toString(), o["model"].toString(), o["saved"].toInt(), o["dismissed"].toInt(), o["kept_both"].toInt(),
            o["ids"].toVariant().toStringList(), o["left"].toVariant().toStringList()};
}
} // namespace

Outcome recordDecisions(Store &store, const DecisionRun &run)
{
    const QJsonObject o{{"batch", run.key}, {"at", run.at}, {"model", run.model}, {"saved", run.saved},
                        {"dismissed", run.dismissed}, {"kept_both", run.keptBoth}, {"ids", QJsonArray::fromStringList(run.ids)},
                        {"left", QJsonArray::fromStringList(run.left)}};
    return store.setSetting(settingKey(decidedPrefix, run.key), QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

Result<QList<DecisionRun>> decisionRuns(Database &db)
{
    QList<DecisionRun> runs;
    auto q = db.prepare("SELECT d.value, u.key IS NOT NULL FROM settings d "
                        "LEFT JOIN settings u ON u.key='batch-undone/'||substr(d.key,?1) WHERE d.key GLOB ?2 "
                        // Runs within one second tie, and rowid keeps the order they were saved in.
                        "ORDER BY json_extract(d.value,'$.at') DESC, d.rowid DESC");
    q.bind(1, int(decidedPrefix.size()) + 1).bind(2, decidedPrefix + "*");
    while (q.next()) {
        auto run = decisionRun(q.text(0));
        run.undone = q.int64Value(1);
        runs << run;
    }
    if (q.failed())
        return q.outcome();
    return runs;
}

namespace {
Result<QJsonObject> undoDecisions(Database &db, const QString &key, const QStringList &ids)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    if (batchUndone(store, key))
        return Outcome::conflict("That was already undone.");
    int archived = 0, reopened = 0;
    QJsonArray skipped;
    for (const auto &id : ids) {
        if (id.startsWith("check/")) {
            const auto open = NoteChecks(db).reopen(id.section('/', 1).toLongLong());
            if (!open)
                return open.outcome();
            if (*open)
                ++reopened;
            else
                skipped.append(id);
            continue;
        }
        const auto p = store.proposal(id);
        if (!p)
            return p.outcome();
        if (p->status == ProposalStatus::Rejected) {
            // Not if the learning run it came from was rolled back since.
            auto reopen = db.prepare("UPDATE proposals SET status='pending',decided_at=NULL,decided_reason=NULL WHERE id=?1 "
                                     "AND EXISTS(SELECT 1 FROM import_batches b WHERE b.id=import_batch_id AND "
                                     "b.rolled_back_at IS NULL)");
            if (!reopen.bind(1, id).run())
                return reopen.outcome();
            if (db.changes())
                ++reopened;
            else
                skipped.append(id);
            continue;
        }
        if (p->status != ProposalStatus::Accepted || !p->resultMemoryId)
            continue;
        const auto m = store.get(*p->resultMemoryId);
        if (!m)
            return m.outcome();
        const auto produced = producedBy(store, m->id, "proposal " + id);
        if (!produced)
            return produced.outcome();
        const auto files = Documents(db).hasFiles(m->id);
        if (!files)
            return files.outcome();
        if (m->status != MemoryStatus::Active || m->rev != *produced || *files) {
            skipped.append(m->id);
            continue;
        }
        const auto done = store.archive(m->id, m->rev, Actor::user(), undoneReason);
        if (!done)
            return done.outcome();
        ++archived;
    }
    BRAIN_TRY(store.setSetting(settingKey("batch-undone/", key), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    BRAIN_TRY(tx.commit());
    return QJsonObject{{"undone", key}, {"reversed", archived}, {"reopened", reopened}, {"skipped", skipped}};
}
} // namespace

Result<QJsonObject> undoBatch(Database &db, const QString &key)
{
    if (key.isEmpty())
        return Outcome::rejected(RejectReason::Validation, "No batch to undo.");
    if (importBatch(db, key))
        return undoImport(db, key);
    Store settings(db);
    const auto decided = settings.setting(settingKey(decidedPrefix, key));
    if (!decided)
        return decided.outcome();
    if (!decided->isEmpty())
        return undoDecisions(db, key, decisionRun(*decided).ids);

    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    ProposalFilter all;
    all.status.reset();
    auto list = store.proposals(all);
    if (!list)
        return list.outcome();
    QList<Proposal> batch;
    for (const auto &p : *list)
        if (batchKey(p) == key)
            batch << p;
    if (batch.isEmpty())
        return Outcome::notFound("No batch with that key");

    int dismissed = 0, reversed = 0;
    QList<Step> steps;
    for (const auto &p : std::as_const(batch)) {
        if (p.status == ProposalStatus::Pending) {
            auto rejected = store.reject(p.id, Actor::user(), undoneReason);
            if (!rejected)
                return rejected.outcome();
            ++dismissed;
            continue;
        }
        if (p.status != ProposalStatus::Accepted || !p.resultMemoryId)
            continue;
        Step step{p, *p.resultMemoryId};
        auto produced = producedBy(store, step.memoryId, "proposal " + p.id);
        if (!produced)
            return produced.outcome();
        // An accept that changed nothing has nothing to undo.
        if (!*produced)
            continue;
        step.produced = *produced;
        if (p.action == ProposalAction::Supersede && p.targetId) {
            step.oldId = *p.targetId;
            auto old = producedBy(store, step.oldId, "superseded by " + step.memoryId);
            if (!old)
                return old.outcome();
            step.oldProduced = *old;
        }
        auto link = conflictReplaced(store, p.id);
        if (!link)
            return link.outcome();
        if (!link->isEmpty()) {
            step.linkId = link->at(0);
            step.linkProduced = link->at(1).toInt();
        }
        steps << step;
    }
    // Newest first; later passes pick up changes that were waiting on another to be undone.
    std::stable_sort(steps.begin(), steps.end(), [](const Step &a, const Step &b) {
        const auto x = a.proposal.decidedAt.value_or(""), y = b.proposal.decidedAt.value_or("");
        return x != y ? x > y : a.produced > b.produced;
    });

    // What undo itself wrote: memory -> {its revision now, the revision whose state it restored}.
    QHash<QString, QPair<int, int>> undone;
    auto effective = [&](const Memory &m) {
        const auto it = undone.constFind(m.id);
        return it != undone.cend() && it->first == m.rev ? it->second : m.rev;
    };
    auto untouched = [&](const Memory &m, int rev) -> Result<bool> {
        if (effective(m) != rev)
            return false;
        // File-only edits leave the text revision unchanged.
        auto files = Documents(db).hasFiles(m.id);
        if (!files)
            return files.outcome();
        return !*files;
    };
    // Loads a memory that must be in `status` at the revision this batch left it, or nothing.
    auto expect = [&](const QString &id, MemoryStatus status, int rev) -> Result<std::optional<Memory>> {
        auto m = store.get(id);
        if (!m)
            return m.outcome();
        if (m->status != status || effective(*m) != rev)
            return std::optional<Memory>();
        return std::optional<Memory>(*m);
    };

    bool progress = true;
    while (progress && !steps.isEmpty()) {
        progress = false;
        for (int i = 0; i < steps.size(); ++i) {
            const Step &s = steps[i];
            auto current = store.get(s.memoryId);
            if (!current)
                return current.outcome();
            const Memory m = *current;
            bool ready = false;
            if (s.proposal.action == ProposalAction::Forget) {
                ready = m.status == MemoryStatus::Archived && effective(m) == s.produced;
            } else {
                auto same = untouched(m, s.produced);
                if (!same)
                    return same.outcome();
                ready = *same && m.status == MemoryStatus::Active;
            }
            std::optional<Memory> old, linked;
            if (ready && !s.oldId.isEmpty()) {
                auto o = expect(s.oldId, MemoryStatus::Superseded, s.oldProduced);
                if (!o)
                    return o.outcome();
                old = *o;
                ready = old.has_value();
            }
            if (ready && !s.linkId.isEmpty()) {
                auto l = expect(s.linkId, MemoryStatus::Archived, s.linkProduced);
                if (!l)
                    return l.outcome();
                linked = *l;
                ready = linked.has_value();
            }
            if (!ready)
                continue;

            // Each step is all or nothing, and a blocked one never undoes the rest of the batch.
            Transaction step(db);
            BRAIN_TRY(step.status());
            Outcome done = Outcome::success();
            std::optional<QPair<QString, QPair<int, int>>> mark, oldMark, linkMark;
            switch (s.proposal.action) {
            case ProposalAction::Add:
            case ProposalAction::Supersede: {
                done = store.archive(m.id, m.rev, Actor::user(), undoneReason).outcome();
                if (done && old) {
                    auto restored = store.restore(old->id, Actor::user(), old->rev, undoneReason);
                    done = restored.outcome();
                    if (restored)
                        oldMark = {old->id, {restored->rev, s.oldProduced - 1}};
                }
                break;
            }
            case ProposalAction::Update: {
                auto reverted = store.revertTo(m.id, m.rev, s.produced - 1, Actor::user(), undoneReason);
                done = reverted.outcome();
                if (reverted)
                    mark = {m.id, {reverted->rev, s.produced - 1}};
                break;
            }
            case ProposalAction::Forget: {
                auto restored = store.restore(m.id, Actor::user(), m.rev, undoneReason);
                done = restored.outcome();
                if (restored)
                    mark = {m.id, {restored->rev, s.produced - 1}};
                break;
            }
            }
            if (done && linked) {
                auto restored = store.restore(linked->id, Actor::user(), linked->rev, undoneReason);
                done = restored.outcome();
                if (restored)
                    linkMark = {linked->id, {restored->rev, s.linkProduced - 1}};
            }
            if (!done) {
                step.rollback();
                if (!skippable(done))
                    return done;
                continue;
            }
            BRAIN_TRY(step.commit());
            for (const auto &x : {mark, oldMark, linkMark})
                if (x)
                    undone[x->first] = x->second;
            ++reversed;
            progress = true;
            steps.removeAt(i--);
        }
    }
    QJsonArray skipped;
    for (const auto &s : std::as_const(steps))
        skipped.append(s.memoryId);
    BRAIN_TRY(store.setSetting(settingKey("batch-undone/", key),
                               QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    BRAIN_TRY(tx.commit());
    return QJsonObject{{"undone", key}, {"reversed", reversed}, {"dismissed", dismissed}, {"skipped", skipped}};
}

} // namespace brain

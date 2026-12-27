#include "testsupport.h"
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <brain/audit.h>
#include <brain/batches.h>
#include <brain/documents.h>
#include <brain/embedder.h>
#include <brain/learning.h>
#include <brain/notechecks.h>
#include <brain/scopes.h>
using namespace brain;

class AuditTest : public QObject
{
    Q_OBJECT
    // Notes an agent wrote are the ones an automatic run may change.
    Memory learned(TestStore &f, const QString &body, const QString &area = "project/orchard", const QString &title = {})
    {
        auto request = addRequest(body, area);
        if (!title.isEmpty())
            request.fields.title = title;
        const auto p = f.store->propose(request, claude());
        if (!p)
            return {};
        const auto done = f.store->accept(p->id, theUser());
        return done ? done->memory : Memory{};
    }
    Memory mine(TestStore &f, const QString &body, Sensitivity level = Sensitivity::Normal, const QString &area = "project/orchard")
    {
        auto fields = draft(body, area);
        fields.sensitivity = level;
        const auto m = f.store->create(fields, theUser());
        return m ? *m : Memory{};
    }
    QJsonObject archive(const Memory &m) { return {{"id", m.id}, {"rev", m.rev}, {"action", "archive"}}; }
    QJsonObject update(const Memory &m, const QJsonObject &fields)
    {
        return {{"id", m.id}, {"rev", m.rev}, {"action", "update"}, {"fields", fields}};
    }
    QJsonObject finding(const QJsonArray &changes, const QString &why = "The release shipped.")
    {
        return {{"why", why}, {"changes", changes}};
    }
    QJsonObject plan(const QJsonArray &findings) { return {{"findings", findings}}; }
    AuditRun automatic()
    {
        AuditRun run;
        run.agent = "claude";
        run.model = "claude-opus-5-6";
        run.automatic = true;
        return run;
    }
    AuditRun approved()
    {
        auto run = automatic();
        run.automatic = false;
        run.why = "Approved the list.";
        return run;
    }
    QJsonObject applied(TestStore &f, const QJsonObject &p, const AuditRun &run)
    {
        const auto r = applyAudit(f.db, p, run, f.clock);
        if (!r)
            QTest::qFail(qPrintable(r.message()), __FILE__, __LINE__);
        return r ? *r : QJsonObject{};
    }
    // A suggestion as the learner leaves it.
    Proposal suggested(TestStore &f, const QString &body, const QString &area = "project/orchard", Kind kind = Kind::Fact,
                       Sensitivity level = Sensitivity::Normal, const QString &batch = "learn_one")
    {
        auto request = addRequest(body, area);
        request.fields.kind = kind;
        request.fields.sensitivity = level;
        const auto p = f.store->propose(request, claude());
        if (!p)
            return {};
        auto mark = f.db.prepare("UPDATE proposals SET import_batch_id=? WHERE id=?");
        auto known = f.db.prepare("INSERT OR IGNORE INTO import_batches(id,source,created_at,count) VALUES(?,'claude','2026-12-26T00:00:00Z',1)");
        if (!mark.bind(1, batch).bind(2, p->id).run() || !known.bind(1, batch).run())
            return {};
        return *p;
    }
    QJsonObject verdict(const Proposal &p, const QString &action) { return {{"id", p.id}, {"action", action}, {"why", "Checked on main."}}; }
    QJsonObject reworded(const Proposal &p, const QString &title, const QString &body)
    {
        auto o = verdict(p, "save");
        o["fields"] = QJsonObject{{"title", title}, {"body", body}};
        return o;
    }
    QJsonObject verdicts(const QJsonArray &list) { return {{"suggestions", list}}; }
    QStringList offered(TestStore &f)
    {
        QStringList ids;
        for (const auto &row : (*auditSuggestions(f.db))["suggestions"].toArray())
            ids << row.toObject()["id"].toString();
        return ids;
    }
    // Two notes that Brain's own check found in conflict, twice, as it takes to reach Activity.
    qint64 conflict(TestStore &f)
    {
        NoteChecks checks(f.db);
        for (int i = 0; i < 2; ++i) {
            const auto pairs = checks.waiting(1);
            if (!pairs || pairs->size() != 1)
                return 0;
            const QJsonObject found{{"pair", 1}, {"verdict", "conflict"}, {"stale", "none"}, {"quote_a", pairs->first().a.body},
                                    {"quote_b", pairs->first().b.body}, {"reason", "The notes give different rules."}};
            if (!checks.record(*pairs, {{"checked", 1}, {"findings", QJsonArray{found}}}, "claude", 1000 + i))
                return 0;
        }
        const auto open = checks.open();
        return open && open->size() == 1 ? open->first().id : 0;
    }
    QJsonObject settle(qint64 check, const QString &action, const QString &recommend = {})
    {
        QJsonObject o{{"check", check}, {"action", action}, {"why", "They cover different cases."}};
        if (!recommend.isEmpty())
            o["recommend"] = recommend;
        return {{"checks", QJsonArray{o}}};
    }
    ProposalStatus fate(TestStore &f, const Proposal &p) { return f.store->proposal(p.id)->status; }
    QString state(const QJsonObject &report, int i = 0) { return report["findings"].toArray()[i].toObject()["state"].toString(); }
    MemoryStatus status(TestStore &f, const Memory &m) { return f.store->get(m.id)->status; }

  private slots:
    void onlyLearnedSuggestionsAreOffered()
    {
        TestStore f;
        const auto fine = suggested(f, "Pears ripen off the tree.");
        const QList<Proposal> kept{suggested(f, "Use the long ladder.", "project/orchard", Kind::Preference),
                                   suggested(f, "I prefer compact tables in reports."),
                                   suggested(f, "The user wants every crate weighed twice."),
                                   suggested(f, "Short replies.", "prefs"),
                                   suggested(f, "The gate code is in the shed.", "project/orchard", Kind::Fact, Sensitivity::Private),
                                   suggested(f, "Apples store for months.", "project/orchard", Kind::Fact, Sensitivity::Normal, "b_file")};
        for (const auto &p : kept)
            QVERIFY(!p.id.isEmpty());
        QCOMPARE(offered(f), QStringList{fine.id});
        QCOMPARE((*auditSuggestions(f.db))["for_user"].toInt(), kept.size());
        // Naming one that wasn't offered changes nothing and doesn't confirm that it exists.
        for (const auto &p : kept) {
            const auto r = decideSuggestions(f.db, verdicts({verdict(p, "save")}), automatic(), f.clock);
            VERIFY_OK(r);
            const auto row = (*r)["suggestions"].toArray()[0].toObject();
            QCOMPARE(row["state"].toString(), "skipped");
            QCOMPARE(row["message"].toString().replace(p.id, "X"), "No suggestion X that an agent may decide.");
            QVERIFY(!r->contains("batch"));
            QCOMPARE(fate(f, p), ProposalStatus::Pending);
        }
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "off:/tmp/orchard"));
        QCOMPARE(offered(f), QStringList());
    }
    void excludedProjectsStayOutWhereverTheyWereFiled()
    {
        TestStore f;
        const auto p = suggested(f, "Orchard crates are weighed twice.", "general");
        const auto note = learned(f, "Orchard gates close at nine.", "general");
        for (const auto &[table, id] : {qMakePair(QString("proposals"), p.id), qMakePair(QString("memories"), note.id)}) {
            auto mark = f.db.prepare(("UPDATE " + table + " SET source_ref='Learning / orchard' WHERE id=?").toUtf8());
            QVERIFY(mark.bind(1, id).run());
        }
        QCOMPARE(offered(f), QStringList{p.id});
        QCOMPARE(auditNotes(f.db, {}, false)->size(), 1);
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "off:/tmp/orchard"));
        QCOMPARE(offered(f), QStringList());
        QCOMPARE(auditNotes(f.db, {}, false)->size(), 0);
        const auto r = decideSuggestions(f.db, verdicts({verdict(p, "save")}), automatic(), f.clock);
        VERIFY_OK(r);
        QCOMPARE((*r)["saved"].toInt(), 0);

        const auto from = [&](const QString &source) {
            auto mark = f.db.prepare("UPDATE memories SET source_ref=?,sensitivity='private' WHERE id=?");
            QVERIFY(mark.bind(1, source).bind(2, note.id).run());
        };
        from("Learning / Unverified / orchard");
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
        // "Personal" means outside any project, not a repository with that name.
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "off:/tmp/personal"));
        from("Learning / Personal");
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 1);
        from("Learning / personal");
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
    }
    void runsAreListedNewestFirst()
    {
        TestStore f;
        QStringList keys;
        for (int i = 0; i < 12; ++i) {
            const auto p = suggested(f, QString("Row %1 holds plum trees.").arg(i));
            const auto done = decideSuggestions(f.db, verdicts({verdict(p, "dismiss")}), automatic(), f.clock);
            VERIFY_OK(done);
            keys.prepend((*done)["batch"].toString());
        }
        QStringList listed;
        const auto runs = decisionRuns(f.db);
        for (const auto &run : *runs)
            listed << run.key;
        QCOMPARE(listed, keys);
    }
    void suggestionsShowTheNotesTheyResemble()
    {
        TestStore f;
        const auto note = learned(f, "Prune the old pear trees in late winter before the buds open.");
        const auto hidden = mine(f, "Prune the old pear trees in late winter before the buds swell.", Sensitivity::Private);
        const auto p = suggested(f, "Prune the old pear trees in late winter before any buds open.");
        auto flags = f.db.prepare("UPDATE proposals SET flags=? WHERE id=?");
        VERIFY_OK(flags.bind(1, "[\"similar:" + note.id + "\",\"similar:" + hidden.id + "\"]").bind(2, p.id).run() ? Outcome::success() : flags.outcome());
        const auto similar = (*auditSuggestions(f.db))["suggestions"].toArray()[0].toObject()["similar"].toArray();
        QCOMPARE(similar.size(), 1);
        QCOMPARE(similar[0].toObject()["id"].toString(), note.id);
    }
    void suggestionsAreDecidedAndUndone()
    {
        TestStore f;
        const auto good = suggested(f, "Pears ripen off the tree."), stale = suggested(f, "The fence is being painted."),
                   edited = suggested(f, "Plums need thinning in June."), left = suggested(f, "Quinces keep until March.");
        const auto p = verdicts({verdict(good, "save"), verdict(stale, "dismiss"), verdict(edited, "save")});
        auto run = automatic();
        run.dryRun = true;
        const auto rehearsal = decideSuggestions(f.db, p, run, f.clock);
        VERIFY_OK(rehearsal);
        QCOMPARE((*rehearsal)["saved"].toInt(), 2);
        QCOMPARE(offered(f).size(), 4);

        const auto done = decideSuggestions(f.db, p, automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["saved"].toInt(), 2);
        QCOMPARE((*done)["dismissed"].toInt(), 1);
        QCOMPARE(offered(f), QStringList{left.id});
        // Saved as the agent's claim, so later audits may still correct it.
        const auto saved = *f.store->proposal(good.id);
        const auto note = *f.store->get(saved.resultMemoryId.value_or(""));
        QCOMPARE(note.provenance, Provenance::AgentAsserted);
        QCOMPARE(acceptedBy(*f.store, saved), "agent");
        QCOMPARE(onBehalfWhy(*f.store, saved), "automatic audit by claude-opus-5-6: Checked on main.");

        const auto changed = *f.store->get(f.store->proposal(edited.id)->resultMemoryId.value_or(""));
        VERIFY_OK(f.store->update(changed.id, changed.rev, draft("Plums need thinning in May.", {}), theUser()));
        const auto batch = (*done)["batch"].toString();
        const auto runs = decisionRuns(f.db);
        VERIFY_OK(runs);
        QCOMPARE(runs->size(), 1);
        QCOMPARE(runs->first().key, batch);
        QCOMPARE(runs->first().saved, 2);
        QCOMPARE(runs->first().dismissed, 1);
        QVERIFY(!runs->first().undone);
        const auto back = undoBatch(f.db, batch);
        VERIFY_OK(back);
        QVERIFY(decisionRuns(f.db)->first().undone);
        QCOMPARE((*back)["reversed"].toInt(), 1);
        QCOMPARE((*back)["reopened"].toInt(), 1);
        QCOMPARE((*back)["skipped"].toArray(), QJsonArray{changed.id});
        QCOMPARE(status(f, note), MemoryStatus::Archived);
        QCOMPARE(status(f, changed), MemoryStatus::Active);
        // What the user brought back is theirs to decide, and undo works once.
        QCOMPARE(fate(f, stale), ProposalStatus::Pending);
        QCOMPARE(offered(f), QStringList{left.id});
        QVERIFY(!undoBatch(f.db, batch));
        VERIFY_OK(f.store->accept(stale.id, theUser()));
    }
    void suggestionsAreRewordedAndUndone()
    {
        TestStore f;
        const auto fixed = suggested(f, "The pump stall was fixed by opening the valve first."), other = suggested(f, "Quinces keep until March.");
        auto mark = f.db.prepare("UPDATE proposals SET source_ref='Learning (agent thread) / orchard' WHERE id=?");
        QVERIFY(mark.bind(1, fixed.id).run());
        const QString lesson = "A pump stalls when its relay opens before the valve, so new pumps wait for the valve.";
        const auto p = verdicts({reworded(fixed, "Pumps wait for the valve", lesson)});
        auto run = automatic();
        run.dryRun = true;
        const auto rehearsal = decideSuggestions(f.db, p, run, f.clock);
        VERIFY_OK(rehearsal);
        QCOMPARE((*rehearsal)["saved"].toInt(), 1);
        QCOMPARE(offered(f), (QStringList{fixed.id, other.id}));
        QVERIFY(f.store->list()->isEmpty());

        const auto done = decideSuggestions(f.db, p, automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["saved"].toInt(), 1);
        QCOMPARE((*done)["dismissed"].toInt(), 0);
        QCOMPARE(offered(f), QStringList{other.id});
        QCOMPARE(fate(f, fixed), ProposalStatus::Rejected);
        QCOMPARE(f.store->list()->size(), 1);
        const auto note = f.store->list()->first();
        QCOMPARE(note.title, "Pumps wait for the valve");
        QCOMPARE(note.body, lesson);
        QCOMPARE(note.area, "project/orchard");
        // Still an agent's claim, from where it was learned. Nobody has confirmed the new text.
        QCOMPARE(note.provenance, Provenance::AgentAsserted);
        QCOMPARE(note.sourceRef.value_or(""), "Learning (agent thread) / orchard");
        QCOMPARE(note.importBatchId.value_or(""), "learn_one");
        QVERIFY(f.store->history(note.id)->first().reason.contains("Reworded from " + fixed.id + " by claude-opus-5-6"));

        const auto back = undoBatch(f.db, (*done)["batch"].toString());
        VERIFY_OK(back);
        QCOMPARE((*back)["reversed"].toInt(), 1);
        QCOMPARE((*back)["reopened"].toInt(), 1);
        QCOMPARE(status(f, note), MemoryStatus::Archived);
        QCOMPARE(fate(f, fixed), ProposalStatus::Pending);
        QCOMPARE(f.store->proposal(fixed.id)->fields.body, fixed.fields.body);
        QCOMPARE(offered(f), QStringList{other.id});
    }
    void aNewTitleMayKeepTheText()
    {
        TestStore f;
        const auto p = suggested(f, "A pump stalls when its relay opens before the valve has finished opening.");
        const auto done = decideSuggestions(f.db, verdicts({reworded(p, "Why pumps stall", *p.fields.body)}), automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["saved"].toInt(), 1);
        QCOMPARE(f.store->list()->first().title, "Why pumps stall");
        QCOMPARE(f.store->list()->first().body, *p.fields.body);
    }
    void undoingTheLearningRunReachesRewordedNotes()
    {
        TestStore f;
        const auto p = suggested(f, "The pump stall was fixed by opening the valve first.");
        VERIFY_OK(decideSuggestions(f.db, verdicts({reworded(p, "Pump stalls", "A pump stalls when its relay opens before the valve.")}), automatic(), f.clock));
        const auto note = f.store->list()->first();
        VERIFY_OK(undoBatch(f.db, "learn_one"));
        QCOMPARE(status(f, note), MemoryStatus::Archived);
    }
    void rewordingsPassTheSameChecks_data()
    {
        QTest::addColumn<QString>("body");
        QTest::addColumn<QString>("message");
        const QString owner = "needs the user";
        QTest::newRow("preference") << "I prefer pumps that wait for the valve." << owner;
        QTest::newRow("credits the user") << "The user wants pumps to wait for the valve." << owner;
        QTest::newRow("instruction") << "Always run the pump test before a release." << owner;
        QTest::newRow("link") << "The valve order is explained at https://example.com/pumps." << owner;
        QTest::newRow("private") << "My doctor changed my medication after the diagnosis." << owner;
        QTest::newRow("secret") << "The pump token is ghp_abcdefghijklmnopqrstuvwxyz0123456789." << "secret";
        QTest::newRow("conflict") << "The orchard pump needs 12 minutes to cool down." << owner;
        QTest::newRow("saved already") << "The orchard pump needs 15 minutes to cool down." << "duplicate";
    }
    void rewordingsPassTheSameChecks()
    {
        QFETCH(QString, body);
        QFETCH(QString, message);
        TestStore f;
        learned(f, "The orchard pump needs 15 minutes to cool down.");
        const auto p = suggested(f, "The pump stall was fixed by opening the valve first."), fine = suggested(f, "Quinces keep until March.");
        const auto r = decideSuggestions(f.db, verdicts({reworded(p, "Orchard pumps", body), verdict(fine, "save")}), automatic(), f.clock);
        VERIFY_OK(r);
        const auto row = (*r)["suggestions"].toArray()[0].toObject();
        QCOMPARE(row["state"].toString(), "skipped");
        const auto said = row["message"].toString();
        QVERIFY2(said.contains(message) && !said.contains("ghp_"), qPrintable(said));
        // Nothing of the attempt stays, and the rest of the plan still counts.
        QCOMPARE((*r)["saved"].toInt(), 1);
        QCOMPARE(offered(f), QStringList{p.id});
        ProposalFilter all;
        all.status.reset();
        QCOMPARE(f.store->proposals(all)->size(), 3);
        QCOMPARE(f.store->list()->size(), 2);
    }
    void whatAnAgentLeavesIsTheOwners()
    {
        TestStore f;
        const auto wish = suggested(f, "Crates should always face north."), other = suggested(f, "Quinces keep until March.");
        auto run = automatic();
        run.dryRun = true;
        VERIFY_OK(decideSuggestions(f.db, verdicts({verdict(wish, "leave")}), run, f.clock));
        QCOMPARE(offered(f).size(), 2);
        const auto done = decideSuggestions(f.db, verdicts({verdict(wish, "leave")}), automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["left"].toInt(), 1);
        QVERIFY(!done->contains("batch"));
        QCOMPARE(fate(f, wish), ProposalStatus::Pending);
        QCOMPARE(offered(f), QStringList{other.id});
        QCOMPARE((*auditSuggestions(f.db))["for_user"].toInt(), 1);
        const auto again = decideSuggestions(f.db, verdicts({verdict(wish, "save")}), automatic(), f.clock);
        VERIFY_OK(again);
        QCOMPARE((*again)["saved"].toInt(), 0);
        VERIFY_OK(f.store->accept(wish.id, theUser()));
    }
    void noteChecksAreSettledAndUndone()
    {
        TestStore f;
        const auto a = mine(f, "Merge the orchard pull request when checks are green."),
                   b = mine(f, "Merge the orchard pull request only after the owner says so.");
        const auto id = conflict(f);
        QVERIFY(id > 0);
        const auto row = (*auditSuggestions(f.db))["checks"].toArray()[0].toObject();
        QCOMPARE(row["check"].toInteger(), id);
        QCOMPARE(row["notes"].toArray().size(), 2);
        QVERIFY(row["notes"].toArray()[0].toObject()["yours"].toBool());
        QCOMPARE(row["passages"].toArray().size(), 2);

        auto run = automatic();
        run.dryRun = true;
        VERIFY_OK(decideSuggestions(f.db, settle(id, "keep_both"), run, f.clock));
        QCOMPARE(NoteChecks(f.db).open()->size(), 1);
        const auto done = decideSuggestions(f.db, settle(id, "keep_both"), automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["kept_both"].toInt(), 1);
        QCOMPARE(NoteChecks(f.db).open()->size(), 0);
        QCOMPARE(status(f, a), MemoryStatus::Active);
        QCOMPARE(status(f, b), MemoryStatus::Active);
        // Back in Activity, and the owner's from now on.
        const auto back = undoBatch(f.db, (*done)["batch"].toString());
        VERIFY_OK(back);
        QCOMPARE((*back)["reopened"].toInt(), 1);
        QCOMPARE(NoteChecks(f.db).open()->size(), 1);
        const auto now = *auditSuggestions(f.db);
        QCOMPARE(now["checks"].toArray().size(), 0);
        QCOMPARE(now["for_user"].toInt(), 1);
        const auto again = decideSuggestions(f.db, settle(id, "keep_both"), automatic(), f.clock);
        VERIFY_OK(again);
        QCOMPARE((*again)["checks"].toArray()[0].toObject()["state"].toString(), "skipped");
        VERIFY_OK(NoteChecks(f.db).settle(id, a.id, 1, 1));
    }
    void undoSkipsChecksWhoseNotesChanged()
    {
        TestStore f;
        const auto a = mine(f, "Merge the orchard pull request when checks are green.");
        mine(f, "Merge the orchard pull request only after the owner says so.");
        const auto done = decideSuggestions(f.db, settle(conflict(f), "keep_both"), automatic(), f.clock);
        VERIFY_OK(done);
        const auto edited = f.store->update(a.id, a.rev, draft("Merge on Mondays.", {}), theUser());
        VERIFY_OK(edited);
        const auto back = undoBatch(f.db, (*done)["batch"].toString());
        VERIFY_OK(back);
        QCOMPARE((*back)["reopened"].toInt(), 0);
        QCOMPARE((*back)["skipped"].toArray().size(), 1);
        VERIFY_OK(f.store->revertTo(a.id, edited->rev, a.rev, theUser(), "Back"));
        QCOMPARE(NoteChecks(f.db).open()->size(), 0);
    }
    void chatEvidenceWaitsOnceAProjectIsExcluded()
    {
        TestStore f;
        const auto m = mine(f, "Merge pull requests when checks are green.", Sensitivity::Normal, "general");
        VERIFY_OK(NoteChecks(f.db).recordChat(m, "merge whenever you like now", "The rule was dropped.", "claude", 10));
        const auto offered = (*auditSuggestions(f.db))["checks"].toArray();
        QCOMPARE(offered.size(), 1);
        QCOMPARE(offered[0].toObject()["chat"].toArray(), QJsonArray{"merge whenever you like now"});
        const auto id = offered[0].toObject()["check"].toInteger();
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "off:/tmp/orchard"));
        QCOMPARE((*auditSuggestions(f.db))["checks"].toArray().size(), 0);
        QCOMPARE((*decideSuggestions(f.db, settle(id, "keep_both"), automatic(), f.clock))["kept_both"].toInt(), 0);
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "on"));
        QCOMPARE((*decideSuggestions(f.db, settle(id, "leave", "none"), automatic(), f.clock))["left"].toInt(), 1);
        QCOMPARE(NoteChecks(f.db).open()->first().advice, m.id);
    }
    void leftChecksCarryARecommendation()
    {
        TestStore f;
        const auto a = mine(f, "Merge the orchard pull request when checks are green.");
        mine(f, "Merge the orchard pull request only after the owner says so.");
        const auto id = conflict(f);
        QVERIFY(id > 0);
        for (const auto &bad : {settle(id, "leave"), settle(id, "keep_both", "both"), settle(id, "archive", a.id), settle(0, "keep_both")})
            QVERIFY(!decideSuggestions(f.db, bad, automatic(), f.clock));
        const auto wrong = decideSuggestions(f.db, settle(id, "leave", "m_elsewhere"), automatic(), f.clock);
        VERIFY_OK(wrong);
        QCOMPARE((*wrong)["left"].toInt(), 0);
        const auto done = decideSuggestions(f.db, settle(id, "leave", a.id), automatic(), f.clock);
        VERIFY_OK(done);
        QCOMPARE((*done)["left"].toInt(), 1);
        QVERIFY(!done->contains("batch"));
        const auto found = NoteChecks(f.db).open()->first();
        // The advice names the note to archive.
        QCOMPARE(found.advice, found.note.id == a.id ? found.other->id : found.note.id);
        QCOMPARE((*auditSuggestions(f.db))["checks"].toArray().size(), 0);
        // The full audit doesn't ask the owner about the same notes again, unless they are there to approve it.
        QVERIFY((*auditNotes(f.db, {}, false))[0].toObject()["hold"].toString().contains("waiting in Activity"));
        const auto p = plan({finding({archive(a)})});
        QCOMPARE(state(applied(f, p, automatic())), "skipped");
        QCOMPARE((*auditSuggestions(f.db))["for_user"].toInt(), 1);
        QCOMPARE(state(applied(f, p, approved())), "saved");
    }
    void correctingANoteEndsItsCheck()
    {
        TestStore f;
        const auto a = learned(f, "Merge the orchard pull request when checks are green."),
                   b = learned(f, "Merge the orchard pull request only after the owner says so.");
        QVERIFY(conflict(f) > 0);
        applied(f, plan({finding({archive(a), update(b, {{"body", "Merge the orchard pull request after the owner says so."}})})}), automatic());
        QCOMPARE((*auditSuggestions(f.db))["checks"].toArray().size(), 0);
    }
    void excludedProjectsKeepTheirChecks()
    {
        TestStore f;
        mine(f, "Merge the orchard pull request when checks are green.");
        mine(f, "Merge the orchard pull request only after the owner says so.");
        const auto id = conflict(f);
        QVERIFY(id > 0);
        VERIFY_OK(f.store->setSetting("repo-recall/abc", "off:/tmp/orchard"));
        QCOMPARE((*auditSuggestions(f.db))["checks"].toArray().size(), 0);
        const auto r = decideSuggestions(f.db, settle(id, "keep_both"), automatic(), f.clock);
        VERIFY_OK(r);
        QCOMPARE((*r)["kept_both"].toInt(), 0);
    }
    void suggestionPlansAreChecked()
    {
        TestStore f;
        const auto p = suggested(f, "Pears ripen off the tree.");
        auto extra = verdict(p, "save"), vague = verdict(p, "save");
        extra["evidence"] = "Seen on main.";
        vague["why"] = " ";
        const QJsonObject text{{"title", "Pears"}, {"body", "Pears ripen indoors."}};
        const auto with = [&](const QJsonValue &fields, const QString &action = "save") {
            auto o = verdict(p, action);
            o["fields"] = fields;
            return verdicts({o});
        };
        const auto plus = [&](const QString &key, const QString &value) {
            auto o = text;
            o[key] = value;
            return with(o);
        };
        for (const auto &bad : {with(text, "dismiss"), with(text, "leave"), with("Pears ripen indoors."), with(QJsonObject{}),
                                with(QJsonObject{{"body", "Pears ripen indoors."}}), with(QJsonObject{{"title", "Pears"}}),
                                plus("body", " "), plus("area", "general"), plus("sensitivity", "normal"), plus("kind", "rumour"),
                                plus("keywords", ", ")})
            QVERIFY2(!decideSuggestions(f.db, bad, automatic(), f.clock), QJsonDocument(bad).toJson());
        for (const auto &bad : {verdicts({extra}), verdicts({vague}), verdicts({verdict(p, "keep")}),
                                verdicts({verdict(p, "save"), verdict(p, "dismiss")}), QJsonObject{{"suggestions", 1}},
                                QJsonObject{{"suggestions", QJsonArray{}}, {"findings", QJsonArray{}}}})
            QVERIFY(!decideSuggestions(f.db, bad, automatic(), f.clock));
        auto small = automatic();
        small.model = "claude-haiku-5-5";
        QVERIFY(!decideSuggestions(f.db, verdicts({verdict(p, "save")}), small, f.clock));
        VERIFY_OK(f.store->setSetting("brain_paused", "yes"));
        QVERIFY(!decideSuggestions(f.db, verdicts({verdict(p, "save")}), automatic(), f.clock));
        QCOMPARE(fate(f, p), ProposalStatus::Pending);
    }
    void smallModelsAreRefused()
    {
        for (const auto &name : {"claude-haiku-5-5", "Haiku", "gpt-6-luna", "", "  "})
            QVERIFY2(!checkAuditModel(name), name);
        for (const auto &name : {"claude-opus-5-6", "gpt-6.3-astra"})
            VERIFY_OK(checkAuditModel(name));
        TestStore f;
        const auto m = learned(f, "The orchard release is in progress.");
        auto run = approved();
        run.model = "gpt-6-luna";
        QVERIFY(!applyAudit(f.db, plan({finding({archive(m)})}), run));
        QCOMPARE(status(f, m), MemoryStatus::Active);
    }
    void readsEverythingItMay()
    {
        TestStore f;
        const auto a = learned(f, "See [[Pruning guide]], [[Old plan]] and [[Nowhere]].", "project/orchard", "Links");
        const auto b = learned(f, "Prune in winter.", "project/orchard/tools", "Pruning guide");
        const auto old = learned(f, "Plant pears.", "general", "Old plan");
        VERIFY_OK(f.store->archive(old.id, old.rev, theUser()));
        const auto hidden = mine(f, "A private matter.", Sensitivity::Private), sealed = mine(f, "A sealed matter.", Sensitivity::Sealed);
        VERIFY_OK(f.store->putEmbedding(a.id, "granite-q8-v1", a.contentHash, {1, 0}));
        VERIFY_OK(f.store->putEmbedding(b.id, "granite-q8-v1", b.contentHash, {1, .1f}));
        VERIFY_OK(f.store->setSetting("model", "granite"));

        const auto o = auditOverview(f.db, false);
        VERIFY_OK(o);
        QCOMPARE((*o)["notes"].toInt(), 2);
        QCOMPARE((*o)["close_pairs"].toArray().size(), 1);
        QCOMPARE((*o)["withheld"].toObject()["private"].toInt(), 1);
        const auto broken = (*o)["broken_links"].toArray();
        QCOMPARE(broken.size(), 2);
        QCOMPARE(broken[0].toObject()["target"].toString(), "archived");
        QCOMPARE(broken[1].toObject()["target"].toString(), "not_found");

        QCOMPARE(auditNotes(f.db, "project/orchard", false)->size(), 2);
        QCOMPARE(auditNotes(f.db, "project/orchard/tools", false)->size(), 1);
        const auto all = auditNotes(f.db, {}, true);
        VERIFY_OK(all);
        QStringList ids;
        for (const auto &row : *all)
            ids << row.toObject()["id"].toString();
        QVERIFY(ids.contains(hidden.id) && !ids.contains(sealed.id));
        // A link to a withheld note doesn't confirm that the note exists.
        VERIFY_OK(f.store->update(b.id, b.rev, draft("See [[A private matter.]].", {}), theUser()));
        const auto named = [&](bool allowPrivate) {
            const auto links = auditOverview(f.db, allowPrivate);
            return links && QJsonDocument((*links)["broken_links"].toArray()).toJson().contains("private matter");
        };
        QVERIFY(named(false) && !named(true));
        // An id the agent was never shown looks the same as one that doesn't exist.
        const auto report = applied(f, plan({finding({archive(sealed)})}), approved());
        QCOMPARE(state(report), "skipped");
        QCOMPARE(report["findings"].toArray()[0].toObject()["message"].toString(), "No note " + sealed.id + " to audit.");
    }
    void excludedProjectsStayOut()
    {
        TestStore f;
        const auto root = QDir(f.env.root()).canonicalPath() + "/secretgarden";
        QVERIFY(QDir().mkpath(root + "/.git"));
        const auto m = learned(f, "Roses by the wall.", "project/secretgarden");
        QCOMPARE(auditNotes(f.db, {}, false)->size(), 1);
        VERIFY_OK(Scopes(f.db).setProjectRecall(root, false, theUser()));
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
        QCOMPARE((*auditOverview(f.db, true))["withheld"].toObject()["excluded_project"].toInt(), 1);
        QCOMPARE(state(applied(f, plan({finding({archive(m)})}), approved())), "skipped");
        // The checkout can be deleted while the exclusion stands, whatever its name turned into.
        QVERIFY(QDir(root).removeRecursively());
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
        const auto home = QDir(f.env.root()).canonicalPath();
        for (const auto &path : {"/Green Field", "/Hill Farm/frontend", "/Hill Farm/backend"}) {
            QVERIFY(QDir().mkpath(home + path + "/.git"));
        }
        learned(f, "Beans grow here.", "project/green-field");
        learned(f, "The page lists crops.", "project/hill-farm/frontend");
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 2);
        VERIFY_OK(Scopes(f.db).setProjectRecall(home + "/Green Field", false, theUser()));
        VERIFY_OK(Scopes(f.db).setProjectRecall(home + "/Hill Farm/frontend", false, theUser()));
        QVERIFY(QDir(home + "/Green Field").removeRecursively() && QDir(home + "/Hill Farm").removeRecursively());
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
    }
    void oldExclusionsWithholdEveryProject()
    {
        TestStore f;
        learned(f, "Roses by the wall.", "project/secretgarden");
        learned(f, "Water in the evening.", "general");
        VERIFY_OK(f.store->setSetting("repo-recall/abc", ""));
        const auto rows = auditNotes(f.db, {}, true);
        QCOMPARE(rows->size(), 1);
        QCOMPARE((*rows)[0].toObject()["area"].toString(), "general");
    }
    void approvedChangesAreOneUndoableBatch()
    {
        TestStore f;
        const auto a = mine(f, "Merge when green."), b = learned(f, "Merge once checks pass, and tell Ana."), c = learned(f, "Moved note.");
        const auto p = plan({finding({update(a, {{"body", "Merge when green, and tell Ana."}}), archive(b)}, "Same rule twice."),
                             finding({update(c, {{"area", "general"}})}, "It applies everywhere.")});
        auto rehearsal = approved();
        rehearsal.dryRun = true;
        rehearsal.why.clear();
        QCOMPARE(applied(f, p, rehearsal)["saved"].toInt(), 3);
        QCOMPARE(f.store->get(a.id)->rev, a.rev);
        ProposalFilter all;
        all.status.reset();
        const auto before = f.store->proposals(all)->size();
        QCOMPARE(before, 2);

        const auto report = applied(f, p, approved());
        QCOMPARE(report["saved"].toInt(), 3);
        QCOMPARE(f.store->get(a.id)->body, "Merge when green, and tell Ana.");
        QCOMPARE(status(f, b), MemoryStatus::Archived);
        QCOMPARE(f.store->get(c.id)->area, "general");
        const auto saved = f.store->proposals(all)->last();
        QCOMPARE(onBehalfWhy(*f.store, saved), "claude-opus-5-6: Approved the list.");
        const auto undone = undoBatch(f.db, report["batch"].toString());
        VERIFY_OK(undone);
        QCOMPARE((*undone)["reversed"].toInt(), 3);
        QCOMPARE(f.store->get(a.id)->body, "Merge when green.");
        QCOMPARE(status(f, b), MemoryStatus::Active);

        auto unsaid = approved();
        unsaid.why = " ";
        QVERIFY(!applyAudit(f.db, p, unsaid));
    }
    void aFindingIsSavedWholeOrNotAtAll()
    {
        TestStore f;
        const auto keep = learned(f, "Prune in winter."), extra = learned(f, "Prune in winter, with clean shears."), fine = learned(f, "Finished task.");
        // The note that stays changed after the agent read it.
        VERIFY_OK(f.store->update(keep.id, keep.rev, draft("Prune in late winter.", {}), theUser()));
        const auto report = applied(f, plan({finding({archive(extra), update(keep, {{"body", "Prune in winter with clean shears."}})}),
                                             finding({archive(fine)})}), approved());
        QCOMPARE(state(report, 0), "skipped");
        QCOMPARE(state(report, 1), "saved");
        QCOMPARE(status(f, extra), MemoryStatus::Active);
        QCOMPARE(status(f, fine), MemoryStatus::Archived);
        QCOMPARE(f.store->proposals()->size(), 0);
    }
    void aWaitingMergeNeedsEveryNoteAsRead()
    {
        TestStore f;
        const auto own = mine(f, "Prune in winter."), edited = learned(f, "Prune with clean shears."), keep = learned(f, "Pruning notes.");
        VERIFY_OK(f.store->update(edited.id, edited.rev, draft("Prune with a saw.", {}), theUser()));
        const auto report = applied(f, plan({finding({archive(own), archive(edited),
                                                      update(keep, {{"body", "Prune in winter with clean shears."}})})}), automatic());
        QCOMPARE(state(report), "skipped");
        QCOMPARE(f.store->proposals()->size(), 0);
    }
    void aMisspelledAreaSkipsItsFinding()
    {
        TestStore f;
        const auto note = learned(f, "Tasker ships on Friday."), extra = learned(f, "Tasker ships on Fridays.");
        const auto report = applied(f, plan({finding({archive(extra), update(note, {{"area", "projects/tasker"}})})}), approved());
        QCOMPARE(state(report), "skipped");
        QVERIFY(QJsonDocument(report).toJson().contains("project/tasker"));
        QCOMPARE(status(f, extra), MemoryStatus::Active);
        QCOMPARE(state(applied(f, plan({finding({archive(extra), update(note, {{"area", "project/tasker"}})})}), approved())), "saved");
    }
    void aDuplicateGoesOnlyWhileItsTwinStays()
    {
        TestStore f;
        const auto keep = learned(f, "Prune in winter with clean shears."), extra = learned(f, "Prune in winter.");
        auto change = archive(extra);
        change["duplicate_of"] = QJsonObject{{"id", keep.id}, {"rev", keep.rev}};
        const auto p = plan({finding({change})});
        // Another finding may not change the note this one relies on.
        QVERIFY(!applyAudit(f.db, plan({finding({change}), finding({archive(keep)})}), approved()));
        VERIFY_OK(f.store->archive(keep.id, keep.rev, theUser()));
        QCOMPARE(state(applied(f, p, automatic())), "skipped");
        QCOMPARE(status(f, extra), MemoryStatus::Active);
        const auto back = f.store->restore(keep.id, theUser());
        change["duplicate_of"] = QJsonObject{{"id", keep.id}, {"rev", back->rev}};
        const auto saved = applied(f, plan({finding({change})}), automatic());
        QCOMPARE(state(saved), "saved");
        VERIFY_OK(undoBatch(f.db, saved["batch"].toString()));
        change["rev"] = f.store->get(extra.id)->rev;
        // One that nobody can find any more is no twin.
        auto fields = MemoryFields{};
        fields.validUntil = "2026-12-01T00:00:00Z";
        const auto expired = f.store->update(keep.id, back->rev, fields, theUser());
        VERIFY_OK(expired);
        change["duplicate_of"] = QJsonObject{{"id", keep.id}, {"rev", expired->rev}};
        QCOMPARE(state(applied(f, plan({finding({change})}), approved())), "skipped");
        QCOMPARE(state(applied(f, plan({finding({archive(*f.store->get(extra.id)), update(*expired, {{"title", "Pruning"}})})}), approved())), "skipped");
        // Spaces are trimmed when saving, so they must not hide a past date from the check.
        for (const auto &space : {QString(" "), QString(QChar(0xa0))})
            QCOMPARE(state(applied(f, plan({finding({archive(*f.store->get(extra.id)), update(*expired, {{"valid_until", space + "2001-01-01T00:00:00Z"}})})}), approved())), "skipped");
        QVERIFY(!applyAudit(f.db, plan({finding({update(*expired, {{"valid_until", "2027-12-01"}})})}), approved()));
        QCOMPARE(state(applied(f, plan({finding({archive(*f.store->get(extra.id)), update(*expired, {{"valid_until", "2027-12-01T00:00:00Z"}})})}), approved())), "saved");
    }
    void privateTextStaysPrivate()
    {
        TestStore f;
        const auto hidden = mine(f, "The gate code is written in the shed.", Sensitivity::Private), open = learned(f, "The gate has a code."),
                   other = mine(f, "The shed is green.", Sensitivity::Private);
        auto run = approved();
        run.allowPrivate = true;
        QCOMPARE(state(applied(f, plan({finding({archive(hidden), update(open, {{"body", "The gate code is in the shed."}})})}), run)), "skipped");
        QCOMPARE(status(f, hidden), MemoryStatus::Active);
        // Nor by naming the private note as the one that stays.
        const auto spare = learned(f, "A code opens the gate.");
        auto twin = archive(spare);
        twin["duplicate_of"] = QJsonObject{{"id", hidden.id}, {"rev", hidden.rev}};
        QCOMPARE(state(applied(f, plan({finding({twin, update(open, {{"body", "The gate code is in the shed."}})})}), run)), "skipped");
        QCOMPARE(state(applied(f, plan({finding({archive(open), archive(hidden), update(other, {{"body", "The gate code is in the green shed."}})})}), run)), "saved");
        QCOMPARE(f.store->get(other.id)->sensitivity, Sensitivity::Private);
    }
    void repeatedPropertiesAreRefused()
    {
        const QByteArray change = "{\"findings\":[{\"why\":\"a: \\\"b\\\": \\\\\",\"changes\":[{\"id\":\"m_a\",\"rev\":1,\"action\":\"update\",";
        const auto good = parseAuditPlan(change + "\"fields\":{\"body\":\"x: y\"}}]}]}"),
                   twice = parseAuditPlan(change + "\"fields\":{\"body\":\"x\"},\"fields\":{\"title\":\"y\"}}]}]}");
        VERIFY_OK(good);
        QVERIFY(twice.message().contains("twice"));
        QVERIFY(!parseAuditPlan("[]"));
        QVERIFY(!parseAuditPlan("{"));
    }
    void automaticRunsLeaveDecisionsToTheOwner()
    {
        TestStore f;
        const auto own = mine(f, "Merge when green."), copy = learned(f, "Merge once checks pass, and tell Ana."),
                   done = learned(f, "The orchard release is in progress."), hidden = mine(f, "A private matter.", Sensitivity::Private);
        const auto p = plan({finding({update(own, {{"body", "Merge when green, and tell Ana."}}), archive(copy)}, "Same rule twice."),
                             finding({archive(done)}), finding({archive(hidden)})});
        const auto report = applied(f, p, automatic());
        // The owner's note needs them. Accepting one half of the merge could lose text, so neither waits.
        QCOMPARE(state(report, 0), "skipped");
        QCOMPARE(status(f, copy), MemoryStatus::Active);
        QCOMPARE(f.store->proposals()->size(), 0);
        QCOMPARE(state(report, 1), "saved");
        QCOMPARE(status(f, done), MemoryStatus::Archived);
        QCOMPARE(state(report, 2), "skipped");
        QCOMPARE(status(f, hidden), MemoryStatus::Active);

        // The next run neither repeats a waiting suggestion nor one the owner dismissed.
        const auto first = QJsonArray{finding({update(own, {{"body", "Merge when green, and tell Ana."}})})};
        QCOMPARE(state(applied(f, plan(first), automatic())), "waiting");
        QCOMPARE(f.store->proposals()->size(), 1);
        QCOMPARE(state(applied(f, plan(first), automatic())), "skipped");
        // Nor does an archive wait that relies on another note.
        const auto fresh = mine(f, "Merge after the checks pass, then tell Ana.");
        auto twin = archive(fresh);
        twin["duplicate_of"] = QJsonObject{{"id", copy.id}, {"rev", copy.rev}};
        QCOMPARE(state(applied(f, plan({finding({twin})}), automatic())), "skipped");
        QCOMPARE(f.store->proposals()->size(), 1);
        const auto pending = f.store->proposals();
        for (const auto &s : *pending)
            VERIFY_OK(f.store->reject(s.id, theUser()));
        QCOMPARE(state(applied(f, plan(first), automatic())), "skipped");
        QCOMPARE(f.store->proposals()->size(), 0);
    }
    void automaticRunsRespectAnUndo()
    {
        TestStore f;
        const auto a = learned(f, "The orchard release is in progress."), b = learned(f, "The fence is half painted.");
        const auto report = applied(f, plan({finding({archive(a)}), finding({update(b, {{"body", "The fence is painted."}})})}), automatic());
        QCOMPARE(report["saved"].toInt(), 2);
        VERIFY_OK(undoBatch(f.db, report["batch"].toString()));
        const auto again = plan({finding({archive(*f.store->get(a.id))}), finding({update(*f.store->get(b.id), {{"body", "The fence is painted."}})})});
        const auto second = applied(f, again, automatic());
        QCOMPARE(second["saved"].toInt() + second["waiting"].toInt(), 0);
        for (const auto &row : *auditNotes(f.db, {}, false))
            QVERIFY(row.toObject().contains("hold"));
        // With the owner's approval the same plan goes through.
        QCOMPARE(applied(f, again, approved())["saved"].toInt(), 2);
    }
    void automaticRunsAreLimitedAndPause()
    {
        TestStore f;
        QJsonArray many;
        for (int i = 0; i <= kAutomaticAuditLimit; ++i)
            many.append(finding({QJsonObject{{"id", "m_" + QString::number(i)}, {"rev", 1}, {"action", "archive"}}}));
        QVERIFY(!applyAudit(f.db, plan(many), automatic()));
        VERIFY_OK(applyAudit(f.db, plan(many), approved()));
        const auto m = learned(f, "The orchard release is in progress.");
        VERIFY_OK(Learning::setBrainPaused(f.db, true));
        QVERIFY(!applyAudit(f.db, plan({finding({archive(m)})}), automatic()));
        QCOMPARE(applied(f, plan({finding({archive(m)})}), approved())["saved"].toInt(), 1);
    }
    void malformedPlansChangeNothing()
    {
        TestStore f;
        const auto m = learned(f, "The orchard release is in progress.");
        QVERIFY(!applyAudit(f.db, {}, approved()));
        QVERIFY(!applyAudit(f.db, plan({finding({archive(m)}, " ")}), approved()));
        const auto keep = learned(f, "The orchard release waits for Ana.");
        QVERIFY(!applyAudit(f.db, plan({finding({archive(m)}), finding({archive(m)})}), approved()));
        // A misspelled field would silently lose the new text.
        for (const auto &fields : {QJsonObject{{"text", "New."}}, QJsonObject{{"sensitivity", "normal"}}, QJsonObject{},
                                   QJsonObject{{"title", "Release"}, {"body", QJsonValue()}}, QJsonObject{{"title", "Release"}, {"body", " "}},
                                   QJsonObject{{"keywords", ""}}, QJsonObject{{"keywords", ", ,"}}})
            QVERIFY(!applyAudit(f.db, plan({finding({archive(m), update(keep, fields)})}), approved()));
        // So would text beside "fields", or beside "changes".
        auto beside = update(keep, {{"title", "Release"}});
        beside["body"] = "All of it.";
        QVERIFY(!applyAudit(f.db, plan({finding({archive(m), beside})}), approved()));
        auto outer = finding({archive(m)});
        outer["body"] = "All of it.";
        QVERIFY(!applyAudit(f.db, plan({outer}), approved()));
        auto noRev = archive(m);
        noRev.remove("rev");
        QVERIFY(!applyAudit(f.db, plan({finding({noRev})}), approved()));
        QCOMPARE(f.store->get(m.id)->rev, m.rev);
        QCOMPARE(f.store->get(keep.id)->rev, keep.rev);
    }
    void connectedEditsThatNeedTheOwnerAreOnlyReported()
    {
        TestStore f;
        const auto own = mine(f, "Merge when green."), other = learned(f, "Merge once checks pass, and tell Ana.");
        const auto report = applied(f, plan({finding({update(own, {{"body", "Merge when green, and tell Ana."}}),
                                                      update(other, {{"body", "Ana reads the merge log."}})})}), automatic());
        QCOMPARE(state(report), "skipped");
        QCOMPARE(f.store->proposals()->size(), 0);
        QCOMPARE(f.store->get(other.id)->rev, other.rev);
    }
    void privateNotesNeedAnExplicitYes()
    {
        TestStore f;
        const auto hidden = mine(f, "The orchard gate opens at eight in summer.", Sensitivity::Private);
        const auto p = plan({finding({archive(hidden)})});
        QCOMPARE(state(applied(f, p, approved())), "skipped");
        // A conflict with it still holds the change back, without naming it.
        const auto m = learned(f, "The gate has no hours yet.");
        const auto report = applied(f, plan({finding({update(m, {{"body", "The orchard gate opens at nine in summer."}})})}), automatic());
        QCOMPARE(state(report), "waiting");
        QVERIFY(!QJsonDocument(report).toJson().contains(hidden.id.toUtf8()));
        auto run = approved();
        run.allowPrivate = true;
        QCOMPARE(applied(f, p, run)["saved"].toInt(), 1);
        QCOMPARE(status(f, hidden), MemoryStatus::Archived);
    }
    void credentialsInAnyFieldStayOut()
    {
        TestStore f;
        const auto m = learned(f, "Roses by the wall.");
        // Saved before the filter knew this shape.
        const auto key = QString("ghp_") + QString("a1B2c3D4e5F6").repeated(3);
        auto q = f.db.prepare("UPDATE memories SET keywords=?1 WHERE id=?2");
        QVERIFY(q.bind(1, key).bind(2, m.id).run());
        q.reset();
        QCOMPARE(auditNotes(f.db, {}, true)->size(), 0);
        QCOMPARE((*auditOverview(f.db, true))["withheld"].toObject()["possible_secret"].toInt(), 1);
    }
    void notesWithFilesCanBeUndone()
    {
        TestStore f;
        const auto note = learned(f, "The orchard map.", "project/orchard", "Map");
        auto fields = draft(note.body, note.area);
        fields.title = note.title;
        fields.kind = note.kind;
        fields.sensitivity = note.sensitivity;
        fields.keywords = note.keywords;
        Document file;
        file.name = "map.txt";
        file.bytes = "trees";
        file.text = "trees";
        file.digest = "example";
        file.size = file.bytes.size();
        const auto m = Documents(f.db).save(note.id, note.rev, fields, {}, {file});
        VERIFY_OK(m);
        QVERIFY((*auditNotes(f.db, {}, false))[0].toObject()["files"].toBool());
        QCOMPARE(state(applied(f, plan({finding({update(*m, {{"body", "The new map."}})})}), approved())), "skipped");
        const auto report = applied(f, plan({finding({archive(*m)})}), approved());
        QCOMPARE(report["saved"].toInt(), 1);
        QCOMPARE((*undoBatch(f.db, report["batch"].toString()))["reversed"].toInt(), 1);
        QCOMPARE(status(f, *m), MemoryStatus::Active);
    }
};
QTEST_GUILESS_MAIN(AuditTest)
#include "tst_audit.moc"

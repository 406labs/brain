#include "testsupport.h"
#include <brain/batches.h>
#include <brain/review.h>
#include <brain/documents.h>
#include <QJsonArray>
using namespace brain;

class BatchesTest : public QObject
{
    Q_OBJECT
    Result<Proposal> propose(TestStore &f, ProposalRequest r, const QString &session = "s1")
    {
        return f.store->propose(r, Actor::forAgent("codex", session));
    }
  private slots:
    void keysAndLabels()
    {
        TestStore f;
        auto p = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        VERIFY_OK(p);
        QCOMPARE(batchKey(*p), "session:codex/s1");
        QVERIFY(batchLabel(*f.store, batchKey(*p)).isEmpty());
        VERIFY_OK(setBatchLabel(*f.store, batchKey(*p), "  Slack   import "));
        QCOMPARE(batchLabel(*f.store, batchKey(*p)), "Slack import");
        QVERIFY(!setBatchLabel(*f.store, "", "nothing"));
        auto loose = f.store->propose(addRequest("Mint grows well in partial shade.", "general"), Actor::forAgent("codex"));
        VERIFY_OK(loose);
        QVERIFY(batchKey(*loose).isEmpty());
    }
    void acceptAttribution()
    {
        TestStore f;
        auto a = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        auto b = propose(f, addRequest("Mint grows well in partial shade.", "general"));
        VERIFY_OK(a);
        VERIFY_OK(b);
        VERIFY_OK(f.store->accept(a->id, theUser()));
        VERIFY_OK(f.store->accept(b->id, theUser(), {}, onBehalfReason("Carlos asked to save the import")));
        QCOMPARE(acceptedBy(*f.store, *f.store->proposal(a->id)), "user");
        QCOMPARE(acceptedBy(*f.store, *f.store->proposal(b->id)), "agent");
        QCOMPARE(onBehalfWhy(*f.store, *f.store->proposal(b->id)), "Carlos asked to save the import");
        QVERIFY(f.store->proposal(b->id)->decidedReason->contains("Carlos asked"));
    }
    void undoReversesEachKindOfChange()
    {
        TestStore f;
        auto edited = f.store->create(draft("The demo runs every Tuesday.", "general"), theUser());
        auto replaced = f.store->create(draft("Builds deploy from main.", "general"), theUser());
        auto forgotten = f.store->create(draft("The old wiki lives on the intranet.", "general"), theUser());
        VERIFY_OK(edited);
        VERIFY_OK(replaced);
        VERIFY_OK(forgotten);

        auto added = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        ProposalRequest update;
        update.action = ProposalAction::Update;
        update.targetId = edited->id;
        update.fields.body = "The demo runs every Wednesday.";
        ProposalRequest supersede;
        supersede.action = ProposalAction::Supersede;
        supersede.targetId = replaced->id;
        supersede.fields.body = "Builds deploy from the production branch.";
        ProposalRequest forget;
        forget.action = ProposalAction::Forget;
        forget.targetId = forgotten->id;
        auto u = propose(f, update);
        auto s = propose(f, supersede);
        auto g = propose(f, forget);
        auto waiting = propose(f, addRequest("Mint grows well in partial shade.", "general"));
        for (const auto *p : {&added, &u, &s, &g, &waiting})
            VERIFY_OK(*p);
        QString newId;
        for (const auto *p : {&added, &u, &s, &g}) {
            auto accepted = f.store->accept((*p)->id, theUser(), {}, onBehalfReason("import"));
            VERIFY_OK(accepted);
            if (p == &s)
                newId = accepted->memory.id;
        }

        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 4);
        QCOMPARE(undone->value("dismissed").toInt(), 1);
        QVERIFY(undone->value("skipped").toArray().isEmpty());
        QCOMPARE(f.store->get(*f.store->proposal(added->id)->resultMemoryId)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(edited->id)->body, "The demo runs every Tuesday.");
        QCOMPARE(f.store->get(replaced->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(newId)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(forgotten->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->proposal(waiting->id)->status, ProposalStatus::Rejected);
        QVERIFY(batchUndone(*f.store, "session:codex/s1"));
    }
    void undoSkipsNotesChangedSince()
    {
        TestStore f;
        auto kept = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        auto touched = propose(f, addRequest("Mint grows well in partial shade.", "general"));
        auto other = propose(f, addRequest("Basil needs full sun.", "general"), "s2");
        VERIFY_OK(kept);
        VERIFY_OK(touched);
        VERIFY_OK(other);
        auto a = f.store->accept(kept->id, theUser());
        auto b = f.store->accept(touched->id, theUser());
        auto c = f.store->accept(other->id, theUser());
        VERIFY_OK(a);
        VERIFY_OK(b);
        VERIFY_OK(c);
        // The user edited one note after saving it: undo must leave it alone.
        VERIFY_OK(f.store->update(b->memory.id, 1, draft("Mint grows in shade and spreads fast.", "general"), theUser()));
        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 1);
        QCOMPARE(undone->value("skipped").toArray().size(), 1);
        QCOMPARE(undone->value("skipped").toArray().first().toString(), b->memory.id);
        QCOMPARE(f.store->get(a->memory.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(b->memory.id)->status, MemoryStatus::Active);
        // Another session's batch is untouched.
        QCOMPARE(f.store->get(c->memory.id)->status, MemoryStatus::Active);
        QVERIFY(undoBatch(f.db, "session:codex/none").outcome().isNotFound());
        QVERIFY(!undoBatch(f.db, ""));
    }
    void undoNeverRevertsAnEditItDidNotMake()
    {
        TestStore f;
        auto note = f.store->create(draft("The demo runs every Tuesday.", "general"), theUser());
        VERIFY_OK(note);
        ProposalRequest same;
        same.action = ProposalAction::Update;
        same.targetId = note->id;
        same.fields.body = "The demo runs every Wednesday.";
        auto p = propose(f, same);
        VERIFY_OK(p);
        // Accepted with the text edited back to what it was: nothing changed, no revision.
        MemoryFields edits;
        edits.body = "The demo runs every Tuesday.";
        VERIFY_OK(f.store->accept(p->id, theUser(), edits));
        QCOMPARE(f.store->get(note->id)->rev, 1);
        // The user's own next edit lands on exactly the revision a naive undo would expect.
        VERIFY_OK(f.store->update(note->id, 1, draft("The demo runs every Thursday.", "general"), theUser()));
        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 0);
        QCOMPARE(f.store->get(note->id)->body, "The demo runs every Thursday.");
    }
    void undoReversesSeveralChangesToOneNote()
    {
        TestStore f;
        auto added = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        VERIFY_OK(added);
        auto saved = f.store->accept(added->id, theUser());
        VERIFY_OK(saved);
        ProposalRequest edit;
        edit.action = ProposalAction::Update;
        edit.targetId = saved->memory.id;
        edit.fields.body = "The herb bed sits beside the back door.";
        auto e = propose(f, edit);
        VERIFY_OK(e);
        VERIFY_OK(f.store->accept(e->id, theUser()));
        // A chain of replacements in the same batch: A -> B -> C.
        auto a = f.store->create(draft("Builds deploy from main.", "general"), theUser());
        VERIFY_OK(a);
        ProposalRequest toB;
        toB.action = ProposalAction::Supersede;
        toB.targetId = a->id;
        toB.fields.body = "Builds deploy from the release branch.";
        auto pb = propose(f, toB);
        VERIFY_OK(pb);
        auto b = f.store->accept(pb->id, theUser());
        VERIFY_OK(b);
        ProposalRequest toC;
        toC.action = ProposalAction::Supersede;
        toC.targetId = b->memory.id;
        toC.fields.body = "Builds deploy from the production branch.";
        auto pc = propose(f, toC);
        VERIFY_OK(pc);
        auto c = f.store->accept(pc->id, theUser());
        VERIFY_OK(c);
        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 4);
        QVERIFY(undone->value("skipped").toArray().isEmpty());
        QCOMPARE(f.store->get(saved->memory.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(a->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(b->memory.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(c->memory.id)->status, MemoryStatus::Archived);
    }
    void undoKeepsAgentProvenance()
    {
        TestStore f;
        auto added = f.store->propose(addRequest("The herb bed sits beside the kitchen door.", "general"), Actor::forAgent("codex", "s0"));
        VERIFY_OK(added);
        auto saved = f.store->accept(added->id, theUser());
        VERIFY_OK(saved);
        QCOMPARE(saved->memory.provenance, Provenance::AgentAsserted);
        ProposalRequest edit;
        edit.action = ProposalAction::Update;
        edit.targetId = saved->memory.id;
        edit.fields.body = "The herb bed sits beside the back door.";
        auto e = propose(f, edit);
        VERIFY_OK(e);
        VERIFY_OK(f.store->accept(e->id, theUser()));
        VERIFY_OK(undoBatch(f.db, "session:codex/s1"));
        const auto back = *f.store->get(saved->memory.id);
        QCOMPARE(back.body, "The herb bed sits beside the kitchen door.");
        QCOMPARE(back.provenance, Provenance::AgentAsserted);
    }
    void undoBringsBackANoteReplacedOnAConflictCard()
    {
        TestStore f;
        auto old = f.store->create(draft("Vash has led product since 2026-12-08.", "project/razia"), theUser());
        VERIFY_OK(old);
        auto p = propose(f, addRequest("Vash has led product since 2026-12-10.", "project/razia"));
        VERIFY_OK(p);
        VERIFY_OK(resolveConflict(f.db, p->id, old->id, "replace", 1));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(*f.store->proposal(p->id)->resultMemoryId)->status, MemoryStatus::Archived);
    }
    void undoBringsBackANoteReplacedOnASimilarCard()
    {
        TestStore f;
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        auto p = propose(f, addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.", "project/garden"));
        VERIFY_OK(p);
        VERIFY_OK(resolveConflict(f.db, p->id, old->id, "replace", 1));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        VERIFY_OK(undoBatch(f.db, "session:codex/s1"));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(*f.store->proposal(p->id)->resultMemoryId)->status, MemoryStatus::Archived);
    }
    void restoreKeepsOneActiveVersion()
    {
        TestStore f;
        auto a = f.store->create(draft("One.", "general"), theUser());
        VERIFY_OK(a);
        auto b = f.store->supersede(a->id, 1, draft("Two.", QString()), theUser());
        VERIFY_OK(b);
        auto c = f.store->supersede(b->current.id, 1, draft("Three.", QString()), theUser());
        VERIFY_OK(c);
        // C is still active, so neither earlier version may come back.
        QCOMPARE(f.store->restore(a->id, theUser()).rejectReason(), RejectReason::InvalidState);
        QCOMPARE(f.store->restore(b->current.id, theUser()).rejectReason(), RejectReason::InvalidState);
        VERIFY_OK(f.store->archive(c->current.id, 1, theUser()));
        VERIFY_OK(f.store->restore(b->current.id, theUser()));
        // With B active again, neither A nor the archived C may join it.
        QCOMPARE(f.store->restore(a->id, theUser()).rejectReason(), RejectReason::InvalidState);
        QCOMPARE(f.store->restore(c->current.id, theUser()).rejectReason(), RejectReason::InvalidState);
    }
    void restoreRefusesASiblingBranch()
    {
        TestStore f;
        auto a = f.store->create(draft("One.", "general"), theUser());
        VERIFY_OK(a);
        auto b = f.store->supersede(a->id, 1, draft("Two.", QString()), theUser());
        VERIFY_OK(b);
        VERIFY_OK(f.store->archive(b->current.id, 1, theUser()));
        VERIFY_OK(f.store->restore(a->id, theUser()));
        auto c = f.store->supersede(a->id, 3, draft("Three.", QString()), theUser());
        VERIFY_OK(c);
        // B and C both replaced A: with C active, B must stay archived.
        QCOMPARE(f.store->restore(b->current.id, theUser()).rejectReason(), RejectReason::InvalidState);
    }
    void secretsAndLongSessions()
    {
        TestStore f;
        QVERIFY(checkBatchLabel("ghp_" + QString(36, 'a')).isRejected());
        QVERIFY(checkOnBehalf("ghp_" + QString(36, 'a')).isRejected());
        auto p = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        VERIFY_OK(p);
        auto withSecret = f.store->accept(p->id, theUser(), {}, onBehalfReason("token ghp_" + QString(36, 'a')));
        QCOMPARE(withSecret.rejectReason(), RejectReason::Secret);
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
        // A 100-character session still gets a name and an undo marker.
        const QString session(100, 's');
        auto q = f.store->propose(addRequest("Mint grows well in partial shade.", "general"), Actor::forAgent("codex", session));
        VERIFY_OK(q);
        const auto key = batchKey(*q);
        VERIFY_OK(setBatchLabel(*f.store, key, "Long session"));
        QCOMPARE(batchLabel(*f.store, key), "Long session");
        VERIFY_OK(f.store->accept(q->id, theUser()));
        auto undone = undoBatch(f.db, key);
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 1);
        QVERIFY(batchUndone(*f.store, key));
    }
    void aBlockedRestoreSkipsOnlyItsOwnStep()
    {
        TestStore f;
        auto a = f.store->create(draft("Builds deploy from main.", "general"), theUser());
        VERIFY_OK(a);
        auto b = f.store->supersede(a->id, 1, draft("Builds deploy from the release branch.", QString()), theUser());
        VERIFY_OK(b);
        ProposalRequest forget;
        forget.action = ProposalAction::Forget;
        forget.targetId = b->current.id;
        auto g = propose(f, forget);
        auto added = propose(f, addRequest("The herb bed sits beside the kitchen door.", "general"));
        VERIFY_OK(g);
        VERIFY_OK(added);
        VERIFY_OK(f.store->accept(g->id, theUser()));
        auto saved = f.store->accept(added->id, theUser());
        VERIFY_OK(saved);
        // The user brings the earlier version back by hand, so B can't return.
        VERIFY_OK(f.store->restore(a->id, theUser()));
        auto undone = undoBatch(f.db, "session:codex/s1");
        VERIFY_OK(undone);
        QCOMPARE(undone->value("reversed").toInt(), 1);
        QCOMPARE(undone->value("skipped").toArray().size(), 1);
        QCOMPARE(f.store->get(saved->memory.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(b->current.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(a->id)->status, MemoryStatus::Active);
    }
    void replaceOldLinksAreUndoneForEveryKindOfSave()
    {
        TestStore f;
        // A session edit chosen with "Replace old" on a conflict card.
        auto old = f.store->create(draft("Vash has led product since 2026-12-08.", "project/razia"), theUser());
        auto mine = f.store->propose(addRequest("Product is led by someone.", "project/razia"), Actor::forAgent("codex", "s0"));
        VERIFY_OK(old);
        VERIFY_OK(mine);
        auto note = f.store->accept(mine->id, theUser());
        VERIFY_OK(note);
        ProposalRequest edit;
        edit.action = ProposalAction::Update;
        edit.targetId = note->memory.id;
        edit.fields.body = "Vash has led product since 2026-12-10.";
        auto e = propose(f, edit);
        VERIFY_OK(e);
        VERIFY_OK(resolveConflict(f.db, e->id, old->id, "replace", 1));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        VERIFY_OK(undoBatch(f.db, "session:codex/s1"));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(note->memory.id)->body, "Product is led by someone.");
    }
    void onBehalfSurvivesTheAreaPrivacyMarker()
    {
        TestStore f;
        auto p = propose(f, addRequest("The clinic opens at nine.", "health"));
        VERIFY_OK(p);
        VERIFY_OK(f.store->accept(p->id, theUser(), {}, onBehalfReason("asked to save the health notes")));
        const auto decided = *f.store->proposal(p->id);
        QCOMPARE(acceptedBy(*f.store, decided), "agent");
        QCOMPARE(onBehalfWhy(*f.store, decided), "asked to save the health notes");
    }
    void importUndoBringsBackAReplacedNote()
    {
        TestStore f;
        auto old = f.store->create(draft("Vash has led product since 2026-12-08.", "project/razia"), theUser());
        VERIFY_OK(old);
        auto request = addRequest("Vash has led product since 2026-12-10.", "project/razia");
        request.importBatchId = "b_slack";
        auto p = f.store->propose(request, Actor::forImport("slack", "codex"));
        VERIFY_OK(p);
        auto batch = f.db.prepare("INSERT INTO import_batches(id,source,created_at,count) VALUES('b_slack','codex','2026-12-22T00:00:00Z',1)");
        QVERIFY(batch.run());
        VERIFY_OK(resolveConflict(f.db, p->id, old->id, "replace", 1));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        VERIFY_OK(undoBatch(f.db, "b_slack"));
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
    }
};
QTEST_GUILESS_MAIN(BatchesTest)
#include "tst_batches.moc"

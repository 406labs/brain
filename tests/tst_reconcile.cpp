#include "testsupport.h"
#include <brain/documents.h>
#include <brain/learning.h>
#include <brain/reconcile.h>
#include <brain/proposalflags.h>
#include <brain/review.h>
using namespace brain;

class ReconcileTest : public QObject
{
    Q_OBJECT
    const QString early = "The public garden visitor entrance opens at eight every morning.";
    const QString late = "The public garden visitor entrance opens at nine every morning.";
    Result<Proposal> add(TestStore &f, QString source, QString text, QString title = "Garden hours",
                         QString area = "general")
    {
        auto p = addRequest(text, area);
        p.fields.title = title;
        p.fields.sensitivity = Sensitivity::Private;
        return f.store->propose(p, Actor::forImport("sample", source));
    }
  private slots:
    void maintenanceInvalidation()
    {
        TestStore f;
        auto key = [&] { return *maintenanceKey(f.db, f.clock); };
        auto before = key();
        VERIFY_OK(f.store->setSetting("unrelated", "change"));
        QCOMPARE(key(), before);
        auto note = f.store->create(draft(early, "general"), theUser());
        VERIFY_OK(note);
        QVERIFY(key() != before);
        before = key();
        VERIFY_OK(add(f, "claude", late));
        QVERIFY(key() != before);
        before = key();
        VERIFY_OK(f.store->setSetting("compared/test", "both"));
        QVERIFY(key() != before);
        before = key();
        f.clock.advanceSecs(3600);
        QVERIFY(key() != before);
    }
    void passiveMaintenance()
    {
        TestStore f;
        auto timed = draft("The guest pass expires on Friday.", "general");
        timed.validUntil = formatTime(f.clock.now().addDays(1));
        auto pass = f.store->create(timed, theUser());
        VERIFY_OK(pass);
        auto version = f.store->create(draft("The latest stable release is 2.1.", "general"), theUser());
        VERIFY_OK(version);
        auto sealed = draft("The current build is 123.", "general");
        sealed.sensitivity = Sensitivity::Sealed;
        VERIFY_OK(f.store->create(sealed, theUser()));
        VERIFY_OK(f.store->create(draft("Mint grows in shade.", "general"), theUser()));
        auto p = f.store->propose(addRequest("The editor uses tabs.", "project/01234567-89abcdef12345678"),
                                  Actor::forAgent("codex"));
        VERIFY_OK(p);
        auto saved = f.store->accept(p->id, theUser());
        VERIFY_OK(saved);
        f.clock.advanceSecs(86400);
        auto first = reconcile(f.db, {}, nullptr, f.clock);
        VERIFY_OK(first);
        QCOMPARE(first->hints.size(), 1);
        QVERIFY(first->hints[saved->memory.id].toObject()["project"].toBool());
        f.clock.advanceSecs(29 * 86400);
        auto scan = reconcile(f.db, {}, nullptr, f.clock);
        VERIFY_OK(scan);
        QCOMPARE(scan->hints.size(), 3);
        QVERIFY(scan->hints[pass->id].toObject()["expired"].toBool());
        QVERIFY(scan->hints[version->id].toObject()["aging"].toBool());
        QCOMPARE(scan->counts["possibly_outdated"].toInt(), 1);
        QCOMPARE(scan->counts["expired"].toInt(), 1);
        QCOMPARE(scan->counts["unusual_project"].toInt(), 1);
        QCOMPARE(f.store->get(pass->id)->status, MemoryStatus::Active);
        QVERIFY(f.store->proposals()->isEmpty());
    }
    void privateCrossProvider()
    {
        TestStore f;
        auto a = add(f, "codex", early);
        VERIFY_OK(a);
        auto b = add(f, "claude", early, "Morning visits");
        QCOMPARE(b.rejectReason(), RejectReason::Duplicate);
        auto c = add(f, "claude", late, "Visitor entrance");
        VERIFY_OK(c);
        auto r = reconcile(f.db);
        VERIFY_OK(r);
        QCOMPARE(r->held.size(), 2);
        QCOMPARE(r->counts["cross_provider"].toInt(), 1);
        QCOMPARE(r->counts["possible_conflicts"].toInt(), 1);
        // The pair is advice; the contradiction is what makes the suggestion need review.
        QVERIFY(reviewReasons(f.db, *f.store->proposal(c->id))->contains(review::conflictWith(a->id)));
        auto pair = r->pairs.first().toObject();
        // Both pending sides are saved by "both", with nothing left to accept.
        QStringList savedIds;
        VERIFY_OK(resolvePair(f.db, pair["key"].toString(), "both", &savedIds));
        QCOMPARE(savedIds.size(), 2);
        QCOMPARE(f.store->proposal(a->id)->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->proposal(c->id)->status, ProposalStatus::Accepted);
        QVERIFY(f.store->proposals()->isEmpty());
        QVERIFY(reconcile(f.db)->pairs.isEmpty());
        const auto savedId = *f.store->proposal(a->id)->resultMemoryId;
        QVERIFY(savedIds.contains(savedId));
        auto edit = draft("The public garden visitor entrance opens at ten every morning.", "");
        VERIFY_OK(f.store->update(savedId, 1, edit, theUser()));
        QCOMPARE(reconcile(f.db)->pairs.size(), 1);
        QVERIFY(resolvePair(f.db, pair["key"].toString(), savedId).isConflict());
        auto key = reconcile(f.db)->pairs.first().toObject()["key"].toString();
        VERIFY_OK(resolvePair(f.db, key, savedId));
        QCOMPARE(f.store->get(savedId)->status, MemoryStatus::Archived);
        QVERIFY(reconcile(f.db)->pairs.isEmpty());
    }
    void pendingAgainstActive()
    {
        TestStore f;
        auto first = add(f, "codex", early);
        VERIFY_OK(first);
        auto saved = f.store->accept(first->id, theUser());
        VERIFY_OK(saved);
        auto second = add(f, "claude", late);
        VERIFY_OK(second);
        auto scan = reconcile(f.db);
        VERIFY_OK(scan);
        QCOMPARE(scan->held.size(), 1);
        auto pair = scan->pairs.first().toObject();
        QCOMPARE(scan->hints.size(), 1);
        QCOMPARE(scan->hints[saved->memory.id].toObject()["kind"].toString(), "conflict");
        QCOMPARE(scan->hints[saved->memory.id].toObject()["pair"].toString(), pair["key"].toString());
        QVERIFY(!resolvePair(f.db, pair["key"].toString(), "unexpected"));
        VERIFY_OK(resolvePair(f.db, pair["key"].toString(), second->id));
        QCOMPARE(f.store->proposal(second->id)->status, ProposalStatus::Rejected);
        QVERIFY(reconcile(f.db)->hints.isEmpty());
        QCOMPARE(f.store->get(saved->memory.id)->status, MemoryStatus::Active);
    }
    void pairsNeverBlockSaving()
    {
        TestStore f;
        auto first = add(f, "codex", early);
        VERIFY_OK(first);
        auto saved = f.store->accept(first->id, theUser());
        VERIFY_OK(saved);
        auto second = add(f, "claude", late);
        VERIFY_OK(second);
        auto scan = reconcile(f.db);
        VERIFY_OK(scan);
        QVERIFY(scan->held.contains(second->id));
        QCOMPARE(scan->pairs.first().toObject()["kind"].toString(), "conflict");
        // The pair is shown as advice, but saving stays the user's call.
        auto accepted = f.store->accept(second->id, theUser());
        VERIFY_OK(accepted);
        QCOMPARE(f.store->get(accepted->memory.id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(saved->memory.id)->status, MemoryStatus::Active);
        QVERIFY(f.store->proposals()->isEmpty());
    }
    void reviewReasonsAreNarrow()
    {
        TestStore f;
        auto propose = [&](QString text, QString area, QString title, Actor by = Actor::forAgent("codex", "s")) {
            auto r = addRequest(text, area);
            r.fields.title = title;
            return f.store->propose(r, by);
        };
        auto reasons = [&](const QString &id) { return *reviewReasons(f.db, *f.store->proposal(id)); };
        auto history = propose("Manuel made product calls from July 2026. Ankit took over on 2026-10-12. "
                               "Vash has led product since 2026-12-08.",
                               "project/razia", "Product owner history");
        VERIFY_OK(history);
        VERIFY_OK(f.store->accept(history->id, theUser()));
        // Different dates in different sentences are not a contradiction.
        auto role = propose("Ankit owned product from 2026-10-12 to 2026-12-08 and handed over to Vash.",
                            "project/razia", "Ankit's role");
        VERIFY_OK(role);
        QVERIFY(reasons(role->id).isEmpty());
        // The same sentence with a different value is.
        auto clash = propose("Vash has led product since 2026-12-10.", "project/razia", "Product lead");
        VERIFY_OK(clash);
        QCOMPARE(reasons(clash->id).size(), 1);
        QVERIFY(reasons(clash->id).first().startsWith("conflict:"));
        // Record identifiers are different records, not competing values.
        auto t12 = propose("Ticket 12 shipped to production on Monday.", "project/razia", "Ticket 12");
        auto t13 = propose("Ticket 13 shipped to production on Monday.", "project/razia", "Ticket 13");
        VERIFY_OK(t12);
        VERIFY_OK(t13);
        QVERIFY(reasons(t13->id).isEmpty());
        // Other projects are never compared.
        auto elsewhere = propose("Vash has led product since 2026-11-01.", "project/other", "Product lead");
        VERIFY_OK(elsewhere);
        QVERIFY(reasons(elsewhere->id).isEmpty());
        auto instruction = propose("Always run the deploy script before merging.", "project/razia", "Deploys");
        VERIFY_OK(instruction);
        QVERIFY(reasons(instruction->id).contains(review::instructionLike()));
        auto secret = addRequest("The lodge gate code is kept in the safe.", "project/razia");
        secret.fields.sensitivity = Sensitivity::Private;
        auto hidden = f.store->propose(secret, Actor::forAgent("codex", "s"));
        VERIFY_OK(hidden);
        QVERIFY(reasons(hidden->id).contains(review::sensitive()));
        // Changes to a note the user wrote need the user; a replacement may change its target's values.
        auto mine = f.store->create(draft("The demo runs every Tuesday at 10.", "project/razia"), theUser());
        VERIFY_OK(mine);
        ProposalRequest change;
        change.action = ProposalAction::Supersede;
        change.targetId = mine->id;
        change.fields.body = "The demo runs every Tuesday at 11.";
        auto replace = f.store->propose(change, Actor::forAgent("codex", "s"));
        VERIFY_OK(replace);
        QCOMPARE(reasons(replace->id), QStringList{review::changesYourNote()});
        ProposalRequest agentChange;
        agentChange.action = ProposalAction::Supersede;
        agentChange.targetId = *f.store->proposal(history->id)->resultMemoryId;
        agentChange.fields.body = "Vash has led product since 2026-12-08, after Ankit.";
        auto update = f.store->propose(agentChange, Actor::forAgent("codex", "s"));
        VERIFY_OK(update);
        QVERIFY(reasons(update->id).isEmpty());
    }
    void conflictCardChoices()
    {
        TestStore f;
        auto propose = [&](QString text) {
            auto r = addRequest(text, "project/razia");
            r.fields.title = "Product lead";
            return f.store->propose(r, Actor::forAgent("codex", "s"));
        };
        auto old = f.store->create(draft("Vash has led product since 2026-12-08.", "project/razia"), theUser());
        VERIFY_OK(old);
        auto replace = propose("Context first. Vash has led product since 2026-12-10.");
        VERIFY_OK(replace);
        auto found = conflicts(f.db, *replace);
        VERIFY_OK(found);
        QCOMPARE(found->size(), 1);
        QCOMPARE(found->first().otherId, old->id);
        QVERIFY(!found->first().otherPending);
        QCOMPARE(found->first().mine, "Vash has led product since 2026-12-10.");
        QCOMPARE(found->first().theirs, "Vash has led product since 2026-12-08.");
        QVERIFY(!resolveConflict(f.db, replace->id, old->id, "maybe"));
        // Replace old: the suggestion is saved and the old note goes to Archive.
        QCOMPARE(found->first().otherRev, 1);
        auto saved = resolveConflict(f.db, replace->id, old->id, "replace", 1);
        VERIFY_OK(saved);
        QCOMPARE(saved->size(), 1);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(saved->first())->status, MemoryStatus::Active);
        // Keep both with two suggestions saves both.
        auto a = propose("The demo runs at 10 every Tuesday.");
        auto b = propose("The demo runs at 11 every Tuesday.");
        VERIFY_OK(a);
        VERIFY_OK(b);
        QCOMPARE(conflicts(f.db, *a)->first().otherId, b->id);
        QVERIFY(conflicts(f.db, *a)->first().otherPending);
        auto both = resolveConflict(f.db, a->id, b->id, "both");
        VERIFY_OK(both);
        QCOMPARE(both->size(), 2);
        QVERIFY(f.store->proposals()->isEmpty());
        // Dismiss drops only the suggestion.
        auto c = propose("The demo runs at 12 every Tuesday.");
        VERIFY_OK(c);
        VERIFY_OK(resolveConflict(f.db, c->id, b->id, "dismiss"));
        QCOMPARE(f.store->proposal(c->id)->status, ProposalStatus::Rejected);
    }
    void similarCardChoices()
    {
        TestStore f;
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        auto propose = [&](QString text) {
            return f.store->propose(addRequest(text, "project/garden"), Actor::forAgent("codex", "s"));
        };
        auto p = propose("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.");
        VERIFY_OK(p);
        QVERIFY(p->flags.contains(flags::similarTo(old->id)));
        auto similar = similarNotes(f.db, *p);
        VERIFY_OK(similar);
        QCOMPARE(similar->size(), 1);
        QCOMPARE(similar->first().id, old->id);
        QCOMPARE(similar->first().body, old->body);
        QCOMPARE(similar->first().rev, 1);
        // Discard new drops only the suggestion.
        VERIFY_OK(resolveConflict(f.db, p->id, old->id, "dismiss"));
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Rejected);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        // Keep both saves the suggestion beside the old note.
        auto both = propose("The herb garden beside the kitchen door grows basil, thyme, rosemary and sage.");
        VERIFY_OK(both);
        auto kept = resolveConflict(f.db, both->id, old->id, "both", 1);
        VERIFY_OK(kept);
        QCOMPARE(kept->size(), 1);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        // A note the card no longer matches (edited since it loaded) changes nothing.
        auto stale = propose("The herb garden beside the kitchen door grows basil, thyme, rosemary and dill.");
        VERIFY_OK(stale);
        QVERIFY(stale->flags.contains(flags::similarTo(old->id)));
        MemoryFields retitle;
        retitle.title = "Herb garden";
        VERIFY_OK(f.store->update(old->id, 1, retitle, theUser()));
        QVERIFY(resolveConflict(f.db, stale->id, old->id, "replace", 1).outcome().isConflict());
        QCOMPARE(f.store->proposal(stale->id)->status, ProposalStatus::Pending);
        // Replace old saves the suggestion and archives the note it resembles.
        auto saved = resolveConflict(f.db, stale->id, old->id, "replace", 2);
        VERIFY_OK(saved);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(saved->first())->status, MemoryStatus::Active);
        // An unflagged note can't be archived through this path.
        auto other = f.store->create(draft("The compost bin sits behind the shed.", "project/garden"), theUser());
        VERIFY_OK(other);
        auto unrelated = propose("The rain barrel collects water from the greenhouse roof.");
        VERIFY_OK(unrelated);
        QVERIFY(resolveConflict(f.db, unrelated->id, other->id, "replace", 1).outcome().isConflict());
        QCOMPARE(f.store->get(other->id)->status, MemoryStatus::Active);
    }
    void similarAdviceOnlyAdvises()
    {
        TestStore f;
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        auto p = f.store->propose(addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.", "project/garden"),
                                  Actor::forAgent("codex", "s"));
        VERIFY_OK(p);
        const auto everywhere = [](const QString &) { return true; };
        const auto cards = [&] { return *similarCards(f.db, everywhere, false); };
        QCOMPARE(cards().size(), 1);
        const auto check = cards().first().check;
        QVERIFY(!cards().first().advice);

        VERIFY_OK(adviseSimilar(f.db, check, "replace", "It adds\nthe mint.", "codex"));
        QCOMPARE(cards().first().advice->choice, "replace");
        QCOMPARE(cards().first().advice->why, "It adds the mint.");
        // A second look replaces the first.
        VERIFY_OK(adviseSimilar(f.db, check, "both", "Two beds.", "claude"));
        QCOMPARE(similarAdvice(f.db)->size(), 1);
        QCOMPARE(cards().first().advice->choice, "both");
        QCOMPARE(cards().first().advice->agent, "claude");
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
        QCOMPARE(f.store->get(old->id)->rev, 1);

        QVERIFY(adviseSimilar(f.db, check, "keep", "Fine.", "claude").isRejected());
        QVERIFY(adviseSimilar(f.db, check, "both", " ", "claude").isRejected());
        QVERIFY(adviseSimilar(f.db, check, "both", QString(301, 'x'), "claude").isRejected());
        QVERIFY(adviseSimilar(f.db, check, "both", "The key is ghp_" + QString("a1B2c3D4e5F6").repeated(3), "claude").isRejected());
        QVERIFY(adviseSimilar(f.db, check, "both", "Fine.", "two\nlines").isRejected());
        QVERIFY(adviseSimilar(f.db, p->id + "/m_00000000/1", "both", "Fine.", "claude").isNotFound());
        QCOMPARE(cards().first().advice->why, "Two beds.");

        // Only what the folder may read is listed; the rest is counted.
        int outside = 0;
        QVERIFY(similarCards(f.db, [](const QString &area) { return area == "general"; }, true, &outside)->isEmpty());
        QCOMPARE(outside, 1);

        // An edited note drops the advice, and an answer about the old text can't land on the new one.
        MemoryFields retitle;
        retitle.title = "Herb garden";
        VERIFY_OK(f.store->update(old->id, 1, retitle, theUser()));
        QVERIFY(similarAdvice(f.db)->isEmpty() && !cards().first().advice);
        QVERIFY(adviseSimilar(f.db, check, "both", "Too late.", "claude").isNotFound());
        VERIFY_OK(adviseSimilar(f.db, cards().first().check, "dismiss", "Same herbs.", "claude"));

        // A private note is counted, not listed, unless private notes are allowed here.
        MemoryFields hide;
        hide.sensitivity = Sensitivity::Private;
        VERIFY_OK(f.store->update(old->id, 2, hide, theUser()));
        outside = 0;
        QVERIFY(similarCards(f.db, everywhere, false, &outside)->isEmpty());
        QCOMPARE(outside, 1);
        QCOMPARE(similarCards(f.db, everywhere, true)->size(), 1);
        const auto last = similarCards(f.db, everywhere, true)->first().check;
        VERIFY_OK(adviseSimilar(f.db, last, "dismiss", "Same herbs.", "claude"));

        VERIFY_OK(resolveConflict(f.db, p->id, old->id, "dismiss"));
        QVERIFY(similarAdvice(f.db)->isEmpty() && cards().isEmpty());
        QVERIFY(adviseSimilar(f.db, last, "both", "Already decided.", "claude").isNotFound());

        // A suggestion that would be saved private counts the same way, and a sealed one is never listed.
        auto shed = f.store->create(draft("The tool shed behind the garden holds rakes, spades and hoses.", "project/garden"), theUser());
        VERIFY_OK(shed);
        auto quiet = addRequest("The tool shed behind the garden holds rakes, spades, hoses and shears.", "project/garden");
        quiet.fields.sensitivity = Sensitivity::Private;
        VERIFY_OK(f.store->propose(quiet, Actor::forAgent("codex", "s")));
        outside = 0;
        QVERIFY(similarCards(f.db, everywhere, false, &outside)->isEmpty());
        QCOMPARE(outside, 1);
        QCOMPARE(similarCards(f.db, everywhere, true)->size(), 1);
    }
    void suggestionStampFollowsTheQueue()
    {
        TestStore f;
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        auto target = f.store->create(draft("Sensors report hourly.", "project/garden"), theUser());
        VERIFY_OK(old);
        VERIFY_OK(target);
        QStringList stamps{*suggestionStamp(f.db)};
        const auto moved = [&] {
            const auto next = *suggestionStamp(f.db);
            const bool fresh = !stamps.contains(next) && next == *suggestionStamp(f.db);
            stamps << next;
            return fresh;
        };
        auto r = addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.", "project/garden");
        r.action = ProposalAction::Update;
        r.targetId = target->id;
        auto p = f.store->propose(r, Actor::forAgent("codex", "s"));
        VERIFY_OK(p);
        QVERIFY(moved());
        MemoryFields retitle;
        retitle.title = "Renamed";
        VERIFY_OK(f.store->update(old->id, 1, retitle, theUser()));
        QVERIFY(moved());
        VERIFY_OK(f.store->update(target->id, 1, retitle, theUser()));
        QVERIFY(moved());
        // One decided and one new: the count is the same, the queue is not.
        VERIFY_OK(f.store->reject(p->id, theUser(), {}));
        VERIFY_OK(f.store->propose(addRequest("The rain barrel collects water from the greenhouse roof.", "project/garden"), Actor::forAgent("codex", "s")));
        QVERIFY(moved());
    }
    void similarAdviceFollowsTheEditedNote()
    {
        TestStore f;
        const auto pair = [&](const QString &targetArea) {
            auto target = f.store->create(draft("Sensors report hourly.", targetArea), theUser());
            auto p = addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.", "project/garden");
            p.action = ProposalAction::Update;
            p.targetId = target->id;
            return std::make_pair(target->id, *f.store->propose(p, Actor::forAgent("codex", "s")));
        };
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        const auto garden = [](const QString &area) { return area == "project/garden"; };
        const auto everywhere = [](const QString &) { return true; };

        // The note it edits belongs to a project this folder can't read.
        const auto foreign = pair("project/harbour");
        QVERIFY(foreign.second.flags.contains(flags::similarTo(old->id)));
        int outside = 0;
        QVERIFY(similarCards(f.db, garden, true, &outside)->isEmpty());
        QCOMPARE(outside, 1);
        QCOMPARE(similarCards(f.db, everywhere, false)->size(), 1);
        VERIFY_OK(f.store->reject(foreign.second.id, theUser(), {}));

        const auto own = pair("project/garden");
        const auto check = similarCards(f.db, garden, false)->first().check;
        VERIFY_OK(adviseSimilar(f.db, check, "both", "Both hold.", "claude"));
        QCOMPARE(similarAdvice(f.db)->size(), 1);
        // Sealed, it is hidden even where private notes are allowed, and the edit no longer fits it.
        MemoryFields hide;
        hide.sensitivity = Sensitivity::Sealed;
        VERIFY_OK(f.store->update(own.first, 1, hide, theUser()));
        outside = 0;
        QVERIFY(similarCards(f.db, everywhere, true, &outside)->isEmpty());
        QCOMPARE(outside, 1);
        QVERIFY(similarAdvice(f.db)->isEmpty());
        QVERIFY(adviseSimilar(f.db, check, "both", "Too late.", "claude").isNotFound());
    }
    void changesToASavedNoteTakeAdvice()
    {
        TestStore f;
        const auto garden = [](const QString &area) { return area == "project/garden"; };
        const auto everywhere = [](const QString &) { return true; };
        const auto change = [&](ProposalAction action, const Memory &target, const QString &text) {
            auto r = addRequest(text, "project/garden");
            r.action = action;
            r.targetId = target.id;
            r.targetRev = target.rev;
            if (action == ProposalAction::Forget)
                r.fields = {};
            return f.store->propose(r, Actor::forAgent("claude", "s"));
        };
        for (const auto action : {ProposalAction::Update, ProposalAction::Supersede, ProposalAction::Forget}) {
            auto note = f.store->create(draft("Sensors report hourly.", "project/garden"), theUser());
            VERIFY_OK(note);
            auto p = change(action, *note, "Watering waits for the evening.");
            VERIFY_OK(p);
            const auto cards = similarCards(f.db, garden, false);
            VERIFY_OK(cards);
            QCOMPARE(cards->size(), 1);
            QCOMPARE(cards->first().note.id, note->id);
            const auto check = cards->first().check;
            // The change and the note as it is can't both stay.
            QVERIFY(adviseSimilar(f.db, check, "both", "Both hold.", "codex").isRejected());
            for (const auto &choice : {"replace", "dismiss"}) {
                VERIFY_OK(adviseSimilar(f.db, check, choice, "Read the schedule.", "codex"));
                QCOMPARE(similarCards(f.db, garden, false)->first().advice->choice, choice);
            }
            QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
            QCOMPARE(f.store->get(note->id)->rev, note->rev);
            int outside = 0;
            QVERIFY(similarCards(f.db, [](const QString &area) { return area == "general"; }, true, &outside)->isEmpty());
            QCOMPARE(outside, 1);
            // Once the note moves on, the suggestion can't be saved, so nobody is asked about it.
            MemoryFields retitle;
            retitle.title = "Sensor schedule";
            VERIFY_OK(f.store->update(note->id, note->rev, retitle, theUser()));
            QVERIFY(similarCards(f.db, everywhere, true)->isEmpty() && similarAdvice(f.db)->isEmpty());
            QVERIFY(adviseSimilar(f.db, check, "replace", "Too late.", "codex").isNotFound());
            VERIFY_OK(f.store->reject(p->id, theUser(), {}));
        }

        // Private notes are only counted unless allowed, and sealed ones never come up.
        auto quiet = draft("The spare key hangs by the shed.", "project/garden");
        quiet.sensitivity = Sensitivity::Private;
        auto hidden = f.store->create(quiet, theUser());
        VERIFY_OK(hidden);
        auto p = change(ProposalAction::Update, *hidden, "The spare key moved indoors.");
        VERIFY_OK(p);
        int outside = 0;
        QVERIFY(similarCards(f.db, everywhere, false, &outside)->isEmpty());
        QCOMPARE(outside, 1);
        QCOMPARE(similarCards(f.db, everywhere, true)->size(), 1);
        VERIFY_OK(f.store->reject(p->id, theUser(), {}));

        // A contradiction with another note is settled on its own card.
        auto hours = f.store->create(draft("The garden gate opens at eight every morning.", "project/garden"), theUser());
        auto paint = f.store->create(draft("Fences get painted in spring.", "project/garden"), theUser());
        VERIFY_OK(hours);
        VERIFY_OK(paint);
        VERIFY_OK(change(ProposalAction::Supersede, *paint, "The garden gate opens at nine every morning."));
        QVERIFY(similarCards(f.db, everywhere, true)->isEmpty());
    }
    void staleConflictCardChangesNothing()
    {
        TestStore f;
        auto old = f.store->create(draft("Vash has led product since 2026-12-08.", "project/razia"), theUser());
        VERIFY_OK(old);
        auto r = addRequest("Vash has led product since 2026-12-10.", "project/razia");
        auto p = f.store->propose(r, Actor::forAgent("codex", "s"));
        VERIFY_OK(p);
        // Only the old note's title changes after the card loaded: the contradiction still holds,
        // so the revision guard alone must stop the archive.
        MemoryFields retitle;
        retitle.title = "Product lead";
        VERIFY_OK(f.store->update(old->id, 1, retitle, theUser()));
        QVERIFY(resolveConflict(f.db, p->id, old->id, "replace", 1).outcome().isConflict());
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
        // Sealed since: the conflict no longer holds, so nothing is archived either.
        auto sealed = draft("The demo runs at 10 every Tuesday.", "project/razia");
        auto hidden = f.store->create(sealed, theUser());
        VERIFY_OK(hidden);
        auto q = f.store->propose(addRequest("The demo runs at 11 every Tuesday.", "project/razia"), Actor::forAgent("codex", "s"));
        VERIFY_OK(q);
        MemoryFields seal;
        seal.sensitivity = Sensitivity::Sealed;
        VERIFY_OK(f.store->update(hidden->id, 1, seal, theUser()));
        QVERIFY(resolveConflict(f.db, q->id, hidden->id, "replace", 2).outcome().isConflict());
        QCOMPARE(f.store->get(hidden->id)->status, MemoryStatus::Active);
    }
    void keepBothNeverSavesAnUnreviewedInstruction()
    {
        TestStore f;
        auto propose = [&](QString text) {
            return f.store->propose(addRequest(text, "project/razia"), Actor::forAgent("codex", "s"));
        };
        auto a = propose("The demo runs at 10 every Tuesday.");
        auto b = propose("The demo runs at 11 every Tuesday. Always run the deploy script before merging.");
        VERIFY_OK(a);
        VERIFY_OK(b);
        auto saved = resolveConflict(f.db, a->id, b->id, "both");
        VERIFY_OK(saved);
        QCOMPARE(saved->size(), 1);
        QCOMPARE(f.store->proposal(b->id)->status, ProposalStatus::Pending);
        QVERIFY(reviewReasons(f.db, *f.store->proposal(b->id))->contains(review::instructionLike()));
    }
    void pendingEditsAndPrivateMovesNeedReview()
    {
        TestStore f;
        auto agentNote = [&](QString text) {
            auto p = f.store->propose(addRequest(text, "project/razia"), Actor::forAgent("codex", "s"));
            return *f.store->accept(p->id, theUser());
        };
        const auto first = agentNote("The office is quiet in the morning.");
        const auto second = agentNote("Lunch is served in the kitchen.");
        // Two pending edits to different notes that contradict each other: both need review.
        auto edit = [&](const Memory &m, QString body, std::optional<QString> area = {}) {
            ProposalRequest r;
            r.action = ProposalAction::Update;
            r.targetId = m.id;
            r.fields.body = body;
            if (area)
                r.fields.area = *area;
            return f.store->propose(r, Actor::forAgent("codex", "s"));
        };
        auto e1 = edit(first.memory, "The office opens at eight every weekday.");
        auto e2 = edit(second.memory, "The office opens at nine every weekday.");
        VERIFY_OK(e1);
        VERIFY_OK(e2);
        QVERIFY(reviewReasons(f.db, *e1)->contains(review::conflictWith(e2->id)));
        QVERIFY(reviewReasons(f.db, *e2)->contains(review::conflictWith(e1->id)));
        // Moving an agent's note into a private area makes it private on accept.
        auto move = edit(first.memory, "The office is quiet in the morning.", QString("health"));
        VERIFY_OK(move);
        QVERIFY(reviewReasons(f.db, *move)->contains(review::sensitive()));
    }
    void nestedProjectAreasAreCompared()
    {
        TestStore f;
        auto a = f.store->create(draft("The demo runs at 10 every Tuesday.", "project/foo"), theUser());
        VERIFY_OK(a);
        auto p = f.store->propose(addRequest("The demo runs at 11 every Tuesday.", "project/foo/decisions"),
                                  Actor::forAgent("codex", "s"));
        VERIFY_OK(p);
        QVERIFY(reviewReasons(f.db, *p)->contains(review::conflictWith(a->id)));
        auto sibling = f.store->propose(addRequest("The demo runs at 12 every Tuesday.", "project/foobar"),
                                        Actor::forAgent("codex", "s"));
        VERIFY_OK(sibling);
        QVERIFY(!reviewReasons(f.db, *sibling)->contains(review::conflictWith(a->id)));
    }
    void libraryHintPointsOnlyAtSavedNotes()
    {
        TestStore f;
        auto first = add(f, "codex", early);
        VERIFY_OK(first);
        auto saved = f.store->accept(first->id, theUser());
        VERIFY_OK(saved);
        VERIFY_OK(add(f, "claude", late));
        auto scan = reconcile(f.db);
        VERIFY_OK(scan);
        // The pair exists, but its other side is a pending suggestion, not a note to open.
        QVERIFY(scan->hints[saved->memory.id].toObject().contains("pair"));
        QVERIFY(!scan->hints[saved->memory.id].toObject().contains("other"));
    }
    void scopeAndSealed()
    {
        TestStore f;
        auto fields = draft(early, "general");
        fields.sensitivity = Sensitivity::Sealed;
        fields.title = "Garden hours";
        VERIFY_OK(f.store->create(fields, theUser()));
        VERIFY_OK(add(f, "claude", late, "Garden hours", "project/alpha"));
        VERIFY_OK(add(f, "codex", "The garden opens at noon.", "Garden hours", "project/beta"));
        auto scan = reconcile(f.db);
        VERIFY_OK(scan);
        QCOMPARE(scan->counts["active"].toInt(), 0);
        QVERIFY(scan->pairs.isEmpty());
    }
    void automaticArchive()
    {
        TestStore f;
        auto p = addRequest(early, "project/garden");
        p.fields.title = "Garden hours";
        auto duplicate = f.store->propose(p, Actor::forAgent("claude"));
        VERIFY_OK(duplicate);
        auto saved = f.store->accept(duplicate->id, theUser());
        VERIFY_OK(saved);
        auto keep = f.store->create(p.fields, theUser());
        VERIFY_OK(keep);
        auto conflict = f.store->create(draft(late, "project/garden"), theUser());
        VERIFY_OK(conflict);
        auto temp = addRequest("The train leaves the station on Tuesday.", "general");
        temp.fields.validUntil = formatTime(f.clock.now().addDays(1));
        auto expiring = f.store->propose(temp, Actor::forAgent("codex"));
        VERIFY_OK(expiring);
        auto past = f.store->accept(expiring->id, theUser());
        VERIFY_OK(past);
        temp.fields.body = "The pool is closed on Wednesday.";
        auto manual = f.store->create(temp.fields, theUser());
        VERIFY_OK(manual);
        temp.fields.body = "The garden opens again next weekend.";
        auto reopening = f.store->propose(temp, Actor::forAgent("codex"));
        VERIFY_OK(reopening);
        auto pending = f.store->accept(reopening->id, theUser());
        VERIFY_OK(pending);
        ProposalRequest edit;
        edit.action = ProposalAction::Update;
        edit.targetId = pending->memory.id;
        edit.fields.body = "The garden reopens in two weeks.";
        VERIFY_OK(f.store->propose(edit, Actor::forAgent("claude")));
        temp.fields.body = "The school opens on Friday.";
        temp.fields.sensitivity = Sensitivity::Private;
        auto privateProposal = f.store->propose(temp, Actor::forAgent("claude"));
        VERIFY_OK(privateProposal);
        auto priv = f.store->accept(privateProposal->id, theUser());
        VERIFY_OK(priv);
        f.clock.advanceSecs(2 * 86400);
        VERIFY_OK(Learning::setBrainPaused(f.db, true));
        QCOMPARE(*maintainLibrary(f.db, f.clock), 0);
        VERIFY_OK(Learning::setBrainPaused(f.db, false));
        auto result = maintainLibrary(f.db, f.clock);
        VERIFY_OK(result);
        QCOMPARE(*result, 2);
        for (const auto &id : {keep->id, conflict->id, manual->id, priv->memory.id, pending->memory.id})
            QCOMPARE(f.store->get(id)->status, MemoryStatus::Active);
        for (const auto &id : {saved->memory.id, past->memory.id}) {
            QCOMPARE(f.store->get(id)->status, MemoryStatus::Archived);
            QVERIFY(f.store->history(id)->last().reason.startsWith("Automatic maintenance: "));
            VERIFY_OK(f.store->restore(id, theUser(), 2));
        }
        QCOMPARE(*maintainLibrary(f.db, f.clock), 0);
    }
    void fileAndProposalProtection()
    {
        for (int scenario : {0, 1, 2}) {
            TestStore f;
            auto a = add(f, "codex", early);
            VERIFY_OK(a);
            auto existing = f.store->accept(a->id, theUser());
            VERIFY_OK(existing);
            auto manual = f.store->create(a->fields, theUser());
            VERIFY_OK(manual);
            auto id = existing->memory.id;
            auto before = maintenanceKey(f.db, f.clock);
            VERIFY_OK(before);
            if (scenario == 2) {
                ProposalRequest edit;
                edit.action = ProposalAction::Update;
                edit.targetId = id;
                edit.fields.body = late;
                VERIFY_OK(f.store->propose(edit, Actor::forAgent("claude")));
            } else {
                Document file;
                file.name = "hours.txt";
                file.bytes = "schedule";
                file.digest = "example";
                VERIFY_OK(Documents(f.db).save(scenario ? manual->id : id, 1, a->fields, {}, {file}));
            }
            auto result = reconcileLibrary(f.db, false);
            VERIFY_OK(result);
            QCOMPARE(result->value("removed").toInt(), 0);
            QCOMPARE(f.store->get(id)->status, MemoryStatus::Active);
            QVERIFY(*maintenanceKey(f.db, f.clock) != *before);
        }
    }
    void retrospective()
    {
        TestStore f;
        auto a = add(f, "codex", early);
        VERIFY_OK(a);
        auto existing = f.store->accept(a->id, theUser());
        VERIFY_OK(existing);
        auto m = draft(early, "general");
        m.title = "Garden hours";
        m.sensitivity = Sensitivity::Private;
        auto confirmed = f.store->create(m, theUser());
        VERIFY_OK(confirmed);
        auto preview = reconcileLibrary(f.db, true);
        VERIFY_OK(preview);
        QCOMPARE((*preview)["safe_duplicates"].toInt(), 1);
        QCOMPARE(f.store->get(existing->memory.id)->status, MemoryStatus::Active);
        auto applied = reconcileLibrary(f.db, false);
        VERIFY_OK(applied);
        QCOMPARE((*applied)["removed"].toInt(), 1);
        QCOMPARE(f.store->get(confirmed->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(existing->memory.id)->status, MemoryStatus::Archived);
        QCOMPARE(reconcileLibrary(f.db, false)->value("removed").toInt(), 0);
        VERIFY_OK(f.store->restore(existing->memory.id, theUser()));
        QCOMPARE(reconcileLibrary(f.db, true)->value("safe_duplicates").toInt(), 0);
    }
    void routineCannotBypass()
    {
        TestStore f;
        auto a = add(f, "claude", early);
        VERIFY_OK(a);
        VERIFY_OK(f.store->accept(a->id, theUser()));
        Learning l(f.db);
        VERIFY_OK(l.configure("enable"));
        VERIFY_OK(l.configure("routine"));
        QJsonObject turn{{"prompt", "What are the garden hours?"},
                         {"last_assistant_message", late},
                         {"session_id", "s"},
                         {"turn_id", "t"},
                         {"cwd", "/dev/garden"}};
        VERIFY_OK(l.capture(turn, false, 100));
        VERIFY_OK(l.capture(turn, true, 101));
        Extractor e{[] { return Allowance{}; },
                    [&](QJsonArray) {
                        QJsonObject note{
                            {"title", "Garden hours"}, {"kind", "fact"},     {"quote", late},  {"body", late},
                            {"review", false},         {"sensitive", false}, {"change", false}};
                        return QJsonObject{{"memories", QJsonArray{note}}};
                    }};
        VERIFY_OK(l.process(e, 800));
        QCOMPARE(l.status(810)["saved"].toInt(), 0);
        QCOMPARE(l.status(810)["pending"].toInt(), 1);
        QCOMPARE(l.status(810)["queued"].toInt(), 0);
    }
    void passagesAndNegation()
    {
        TestStore f;
        QString longNote;
        for (int i = 0; i < 55; ++i)
            longNote += "Unrelated historical reference number " + QString::number(i + 1000) + ".\n";
        longNote += "The local backup worker must never upload project files overnight.";
        auto a = add(f, "codex", longNote, "Backup history");
        VERIFY_OK(a);
        auto b = add(f, "claude", "The local backup worker must upload project files overnight.",
                     "Nightly policy");
        VERIFY_OK(b);
        auto r = reconcile(f.db);
        VERIFY_OK(r);
        QCOMPARE(r->counts["possible_conflicts"].toInt(), 1);
        auto snippet = r->pairs.first().toObject()["left"].toObject()["passage"].toString();
        QVERIFY(snippet.contains("never upload"));
        QVERIFY(!snippet.contains("Unrelated"));
    }
    void relatedIsNotContradictory()
    {
        TestStore f;
        VERIFY_OK(add(f, "codex", "The greenhouse opens at seven on Saturdays.", "Hours", "project/garden"));
        VERIFY_OK(add(f, "claude", "The greenhouse opens at eight on Sundays.", "Hours", "project/garden"));
        VERIFY_OK(add(f, "claude", "The greenhouse opens at nine on Saturdays.", "Hours", "project/garden-tools"));
        QVERIFY(reconcile(f.db)->pairs.isEmpty());
        VERIFY_OK(add(f, "claude", "Guests cannot enter until noon on Saturdays.", "Admission", "project/garden"));
        QCOMPARE(reconcile(f.db)->counts["possible_conflicts"].toInt(), 1);
    }
    void modelCalibration()
    {
        TestStore f;
        auto a = f.store->create(draft("Delivery starts at 7 on the north route.", "general"), theUser());
        auto b = f.store->create(draft("Signing requires 2 approval steps.", "general"), theUser());
        VERIFY_OK(a);
        VERIFY_OK(b);
        for (QString model : {"granite", "gemma"}) {
            VERIFY_OK(f.store->setSetting("model", model));
            VERIFY_OK(f.store->putEmbedding(a->id, model + "-q8-v1", a->contentHash, {1, 0}));
            VERIFY_OK(f.store->putEmbedding(b->id, model + "-q8-v1", b->contentHash, {.9f, .43589f}));
            auto report = reconcile(f.db);
            VERIFY_OK(report);
            QCOMPARE(report->counts["possible_conflicts"].toInt(), 0);
            QCOMPARE(report->counts["overlaps"].toInt(), model == "granite" ? 0 : 1);
        }
    }
    void embeddings()
    {
        TestStore f;
        auto a = f.store->create(draft("Garden opens after sunrise.", "general"), theUser());
        auto b = f.store->create(draft("La puerta está abierta por la mañana.", "general"), theUser());
        VERIFY_OK(a);
        VERIFY_OK(b);
        VERIFY_OK(f.store->setSetting("model", "sample"));
        for (const auto &item : {*a, *b})
            VERIFY_OK(f.store->putEmbedding(item.id, "sample-q8-v1", item.contentHash, {1, 0}));
        QCOMPARE(reconcile(f.db)->counts["overlaps"].toInt(), 1);
        VERIFY_OK(f.store->setSetting("model", "other"));
        QVERIFY(reconcile(f.db)->pairs.isEmpty());
    }
    void projectNames()
    {
        const QString home = "/nonexistent/home";
        const QString prefix = "-nonexistent-home-";
        QCOMPARE(importProjectName(prefix + "-t3-worktrees-brain-3b6b6e5f-727d9af87af60ff0", home), "brain");
        QCOMPARE(importProjectName(prefix + "-t3-worktrees-pi-vnext-3b6b6e5f-727d9af87af60ff0", home), "pi-vnext");
        QCOMPARE(importProjectName(prefix + "-t3-scratch-2026-12-18-plan-de61af60", home), QString());

        const QSet<QString> known{"player", "brain", "pi-vnext", "pi-vnext-prototype"};
        QCOMPARE(projectFromContent("Player aspect ratio choices", known), "player");
        QCOMPARE(projectFromContent("brain-app-direction", known), "brain");
        QCOMPARE(projectFromContent("## Task 2: pi-vnext prototype tokens", known), "pi-vnext-prototype");
        QCOMPARE(projectFromContent("Move Brain notes into Player", known), QString());
        QCOMPARE(projectFromContent("Brainstorm the release", known), QString());

        TestStore f;
        VERIFY_OK(f.store->create(draft("Release from main.", "project/player"), theUser()));
        for (const auto &[source, area] : {std::pair{"claude", "project/garden"},
                                           std::pair{"codex", "project/orchard-release-testing"}}) {
            auto p = add(f, source, QString("Sign the %1 build before upload.").arg(area), "Signing", area);
            VERIFY_OK(p);
            VERIFY_OK(f.store->accept(p->id, theUser()));
        }
        // Areas named after Codex tasks don't count as projects.
        QCOMPARE(*knownProjects(f.db), (QSet<QString>{"player", "garden"}));
    }
};
QTEST_GUILESS_MAIN(ReconcileTest)
#include "tst_reconcile.moc"

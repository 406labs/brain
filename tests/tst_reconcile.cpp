#include "testsupport.h"
#include <brain/documents.h>
#include <brain/learning.h>
#include <brain/reconcile.h>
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
        QVERIFY(f.store->accept(c->id, theUser()).outcome().isConflict());
        auto pair = r->pairs.first().toObject();
        VERIFY_OK(resolvePair(f.db, pair["key"].toString(), "both"));
        auto saved = f.store->accept(a->id, theUser());
        VERIFY_OK(saved);
        VERIFY_OK(f.store->accept(c->id, theUser()));
        QVERIFY(reconcile(f.db)->pairs.isEmpty());
        auto edit = draft("The public garden visitor entrance opens at ten every morning.", "");
        VERIFY_OK(f.store->update(saved->memory.id, 1, edit, theUser()));
        QCOMPARE(reconcile(f.db)->pairs.size(), 1);
        QVERIFY(resolvePair(f.db, pair["key"].toString(), saved->memory.id).isConflict());
        auto key = reconcile(f.db)->pairs.first().toObject()["key"].toString();
        VERIFY_OK(resolvePair(f.db, key, saved->memory.id));
        QCOMPARE(f.store->get(saved->memory.id)->status, MemoryStatus::Archived);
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

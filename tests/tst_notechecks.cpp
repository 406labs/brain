#include "testsupport.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <brain/documents.h>
#include <brain/embedder.h>
#include <brain/learning.h>
#include <brain/notechecks.h>
#include <brain/reconcile.h>
using namespace brain;

class NoteChecksTest : public QObject
{
    Q_OBJECT
    Memory save(TestStore &f, const QString &body, const QString &area = "project/orchard",
                Sensitivity level = Sensitivity::Normal)
    {
        auto fields = draft(body, area);
        fields.sensitivity = level;
        auto m = f.store->create(fields, theUser());
        return m ? *m : Memory{};
    }
    QJsonObject finding(int pair, const QString &a, const QString &b, const QString &verdict = "conflict",
                        const QString &stale = "none")
    {
        return {{"pair", pair}, {"verdict", verdict}, {"stale", stale}, {"quote_a", a}, {"quote_b", b},
                {"reason", "The notes give different rules for merging."}};
    }
    QJsonObject reply(int checked, const QJsonArray &findings = {})
    {
        return {{"checked", checked}, {"findings", findings}};
    }
    const QString green = "Merge the orchard pull request when checks are green.";
    const QString asked = "Merge the orchard pull request only after the owner says so.";
    // Flags the pair in each of `reads` separate reads.
    void flag(TestStore &f, int reads, const QString &verdict = "conflict", const QString &stale = "none")
    {
        NoteChecks checks(f.db);
        for (int i = 0; i < reads; ++i) {
            auto pairs = checks.waiting(16);
            VERIFY_OK(pairs);
            QCOMPARE(pairs->size(), 1);
            VERIFY_OK(checks.record(*pairs, reply(1, {finding(1, pairs->first().a.body, pairs->first().b.body, verdict, stale)}),
                                    "claude", 1000 + i));
        }
    }
    QHash<QString, QString> warned(TestStore &f, const QStringList &ids)
    {
        return NoteChecks::warnings(f.db, ids, [](const QString &) { return true; });
    }
    void attach(TestStore &f, const Memory &m)
    {
        MemoryFields fields;
        fields.title = m.title;
        fields.body = m.body;
        fields.kind = m.kind;
        fields.area = m.area;
        fields.sensitivity = m.sensitivity;
        fields.keywords = m.keywords;
        Document file;
        file.name = "plan.txt";
        file.bytes = "The orchard plan.";
        file.text = "The orchard plan.";
        file.digest = "example";
        file.size = file.bytes.size();
        VERIFY_OK(Documents(f.db).save(m.id, m.rev, fields, {}, {file}));
        QCOMPARE(f.store->get(m.id)->rev, m.rev);
    }
  private slots:
    void picksRelatedNotesThatMeet()
    {
        TestStore f;
        const auto a = save(f, green), b = save(f, asked, "prefs");
        save(f, "Tomatoes need six hours of sun.");
        save(f, green + " Always.", "project/vineyard/cellar");
        save(f, asked + " Quietly.", "project/orchard", Sensitivity::Private);
        NoteChecks checks(f.db);
        int left = 0;
        auto pairs = checks.waiting(16, &left);
        VERIFY_OK(pairs);
        QSet<QString> seen;
        for (const auto &p : *pairs) {
            QVERIFY(p.a.id < p.b.id);
            QVERIFY(p.a.sensitivity == Sensitivity::Normal && p.b.sensitivity == Sensitivity::Normal);
            // Notes of two different projects never reach the same agent.
            QVERIFY(!(p.a.area.startsWith("project/") && p.b.area.startsWith("project/")));
            seen.insert(p.a.id + p.b.id);
        }
        QVERIFY(seen.contains(qMin(a.id, b.id) + qMax(a.id, b.id)));
        QCOMPARE(left, 2);
        QCOMPARE(checks.waiting(1, &left)->size(), 1);
        QCOMPARE(left, 2);
        const auto input = NoteChecks::input(*pairs);
        QCOMPARE(input.first()["pair"].toInt(), 1);
        QVERIFY(!QJsonDocument(input).toJson().contains(a.id.toUtf8()));
    }
    void recommendationsOnlyAdvise()
    {
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        NoteChecks checks(f.db);
        flag(f, 2);
        const auto id = checks.open()->first().id;
        QVERIFY(checks.open()->first().advice.isEmpty());
        QVERIFY(!checks.status()->value("findings").toArray().first().toObject().contains("recommendation"));

        VERIFY_OK(checks.advise(id, a.id, "The owner's rule is newer.", "codex"));
        auto o = checks.status()->value("findings").toArray().first().toObject();
        QCOMPARE(o["check"].toInteger(), id);
        QCOMPARE(o["area"].toString(), "project/orchard");
        QCOMPARE(o["other_area"].toString(), "project/orchard");
        // Settling names the note to archive. The recommendation reads the other way: what stays.
        QCOMPARE(o["recommendation"].toObject()["keep"].toString(), b.id);
        VERIFY_OK(checks.advise(id, "keep", "They cover\ndifferent branches.", "claude"));
        o = checks.status()->value("findings").toArray().first().toObject();
        QCOMPARE(o["recommendation"].toObject()["keep"].toString(), "both");
        QCOMPARE(checks.open()->first().adviceWhy, "They cover different branches.");
        QCOMPARE(checks.open()->first().adviceAgent, "claude");
        for (const auto &m : {a, b}) {
            QCOMPARE(f.store->get(m.id)->rev, 1);
            QCOMPARE(f.store->get(m.id)->status, MemoryStatus::Active);
        }

        QVERIFY(checks.advise(id, "m_00000000", "Neither.", "claude").isRejected());
        QVERIFY(checks.advise(id, "keep", "  ", "claude").isRejected());
        QVERIFY(checks.advise(id, "keep", QString(301, 'x'), "claude").isRejected());
        QVERIFY(checks.advise(id, "keep", "The key is ghp_" + QString("a1B2c3D4e5F6").repeated(3), "claude").isRejected());
        QVERIFY(checks.advise(id, "keep", "Fine.", "ghp_" + QString("a1B2c3D4e5F6").repeated(3)).isRejected());
        for (const auto &name : {QString(), QString(41, 'x'), QString("two\nlines")})
            QVERIFY(checks.advise(id, "keep", "Fine.", name).isRejected());
        QCOMPARE(checks.open()->first().adviceAgent, "claude");
        QVERIFY(checks.advise(id + 1, "keep", "Another finding.", "claude").isNotFound());
        QCOMPARE(checks.open()->first().adviceWhy, "They cover different branches.");

        // It was about the old wording, so it must not reappear once the edited pair is flagged again.
        MemoryPatch patch;
        patch.body = green + " Never on Fridays.";
        VERIFY_OK(f.store->update(a.id, 1, patch, theUser()));
        QVERIFY(checks.advise(id, "keep", "Too late.", "claude").isNotFound());
        flag(f, 2);
        QCOMPARE(checks.open()->size(), 1);
        QVERIFY(checks.open()->first().advice.isEmpty());
        // The new finding has its own number, so a late answer to the old one can't land on it.
        QVERIFY(checks.open()->first().id > id);
        QVERIFY(checks.advise(id, "keep", "Too late.", "claude").isNotFound());

        // The same text again is still a change since the agent read it.
        VERIFY_OK(checks.advise(checks.open()->first().id, "keep", "Fridays are covered.", "claude"));
        QCOMPARE(checks.open()->first().advice, "keep");
        for (const auto &text : {QString("Something else entirely."), *patch.body}) {
            MemoryPatch next;
            next.body = text;
            VERIFY_OK(f.store->update(a.id, f.store->get(a.id)->rev, next, theUser()));
        }
        QCOMPARE(checks.open()->size(), 1);
        QVERIFY(checks.open()->first().advice.isEmpty());

        const auto again = checks.open()->first();
        VERIFY_OK(checks.settle(again.id, "keep", again.note.rev, again.other->rev));
        QVERIFY(checks.advise(again.id, "keep", "Already decided.", "claude").isNotFound());
    }
    void usesEmbeddings()
    {
        TestStore f;
        // No words in common, so only the vectors relate them.
        const auto a = save(f, "Ship changes once checks pass."), b = save(f, "Wait for approval before landing anything.");
        NoteChecks checks(f.db);
        QVERIFY(checks.waiting(16)->isEmpty());
        VERIFY_OK(f.store->setSetting("model", "granite"));
        VERIFY_OK(f.store->putEmbedding(a.id, "granite-q8-v1", a.contentHash, {1.f, .1f}));
        VERIFY_OK(f.store->putEmbedding(b.id, "granite-q8-v1", b.contentHash, {1.f, .2f}));
        QCOMPARE(checks.waiting(16)->size(), 1);
        VERIFY_OK(f.store->putEmbedding(b.id, "granite-q8-v1", b.contentHash, {.1f, 1.f}));
        QVERIFY(checks.waiting(16)->isEmpty());
    }
    void twoReadsMustAgree()
    {
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        NoteChecks checks(f.db);
        flag(f, 1);
        // One flag is a hint on the note, not a decision for the owner.
        QVERIFY(checks.open()->isEmpty());
        QCOMPARE(checks.open(true)->size(), 1);
        QVERIFY(warned(f, {a.id, b.id}).isEmpty());
        QCOMPARE(reconcile(f.db)->hints[a.id]["check"].toString(), "The notes give different rules for merging.");
        flag(f, 1);
        auto open = checks.open();
        VERIFY_OK(open);
        QCOMPARE(open->size(), 1);
        QVERIFY(open->first().confirmed);
        QCOMPARE(warned(f, {a.id}).value(a.id), "conflicts with " + b.id);
        QVERIFY(checks.waiting(16)->isEmpty());
        // Nothing was changed on the owner's behalf.
        QCOMPARE(f.store->get(a.id)->rev, 1);
        QCOMPARE(f.store->get(b.id)->status, MemoryStatus::Active);
    }
    void secondReadCanDisagree()
    {
        TestStore f;
        const auto a = save(f, green);
        save(f, asked);
        flag(f, 1);
        NoteChecks checks(f.db);
        VERIFY_OK(checks.record(*checks.waiting(16), reply(1), "claude", 2000));
        QVERIFY(checks.open()->isEmpty());
        QCOMPARE(checks.open(true)->size(), 1);
        QVERIFY(!checks.open(true)->first().confirmed);
        QVERIFY(checks.waiting(16)->isEmpty());
        QVERIFY(warned(f, {a.id}).isEmpty());
    }
    void readsMustSayTheSame()
    {
        const auto twice = [&](const QString &first, const QString &side, const QString &second, const QString &other) {
            TestStore f;
            save(f, green);
            save(f, asked);
            flag(f, 1, first, side);
            flag(f, 1, second, other);
            const auto open = NoteChecks(f.db).open();
            return open->isEmpty() ? QString("doubtful") : open->first().verdict + (open->first().staleId.isEmpty() ? "" : "/stale");
        };
        QCOMPARE(twice("outdated", "a", "outdated", "a"), QString("outdated/stale"));
        QCOMPARE(twice("outdated", "a", "outdated", "b"), QString("doubtful"));
        QCOMPARE(twice("conflict", "none", "duplicate", "a"), QString("doubtful"));
        QCOMPARE(twice("outdated", "b", "duplicate", "b"), QString("doubtful"));
        // Both say the notes cannot both hold. Only one claims to know which is older.
        QCOMPARE(twice("conflict", "none", "outdated", "a"), QString("conflict"));
        QCOMPARE(twice("outdated", "a", "conflict", "none"), QString("conflict"));
        QCOMPARE(twice("duplicate", "a", "duplicate", "b"), QString("duplicate"));
    }
    void badEvidenceIsNoAnswer()
    {
        const qint64 day = 86400;
        for (auto bad : {finding(1, "Never merge on weekends.", asked), finding(1, green, asked, "outdated"),
                         QJsonObject{{"pair", 1}, {"verdict", "conflict"}, {"stale", "none"}, {"quote_a", green}, {"quote_b", asked}, {"reason", " "}}}) {
            TestStore f;
            save(f, green);
            save(f, asked);
            NoteChecks checks(f.db);
            auto pairs = checks.waiting(16, nullptr, day);
            if (pairs->first().a.body != green) { // the first note has the smaller id
                const auto a = bad["quote_a"];
                bad["quote_a"] = a.toString() == green ? QJsonValue(asked) : a;
                bad["quote_b"] = green;
            }
            VERIFY_OK(checks.record(*pairs, reply(1, {bad}), "claude", day));
            QVERIFY(checks.open(true)->isEmpty());
            // Neither flagged nor cleared: read again, a little later each time.
            int left = 0;
            QVERIFY(checks.waiting(16, &left, day + 60)->isEmpty());
            QCOMPARE(left, 1);
            QCOMPARE(checks.waiting(16, nullptr, 2 * day)->size(), 1);
            VERIFY_OK(checks.missed(*pairs, "claude", 2 * day));
            QVERIFY(checks.waiting(16, nullptr, 3 * day)->isEmpty());
            QCOMPARE(checks.waiting(16, nullptr, 4 * day)->size(), 1);
        }
    }
    void failedPairsMakeWay()
    {
        TestStore f;
        for (int i = 0; i < 4; ++i)
            save(f, green + " Case " + QString::number(i) + ".");
        NoteChecks checks(f.db);
        const qint64 day = 86400;
        int all = 0;
        const auto first = checks.waiting(4, &all, day);
        QCOMPARE(first->size(), 4);
        QVERIFY(all > 4);
        VERIFY_OK(checks.missed(*first, "claude", day));
        const auto second = checks.waiting(16, nullptr, day + 1);
        QCOMPARE(second->size(), all - 4);
        // Even once they are due again, the others go first.
        const auto later = checks.waiting(16, nullptr, 9 * day);
        VERIFY_OK(later);
        for (const auto &p : *later)
            QVERIFY(std::none_of(first->cbegin(), first->cend(), [&](const auto &q) { return p.a.id + p.b.id == q.a.id + q.b.id; }));
        VERIFY_OK(checks.record(*second, reply(int(second->size())), "claude", day));
        QCOMPARE(checks.waiting(4, nullptr, 9 * day)->size(), 2);
    }
    void answersAboutOldNotesAreDropped()
    {
        TestStore f;
        const auto a = save(f, green);
        save(f, asked);
        NoteChecks checks(f.db);
        const auto read = checks.waiting(16);
        const auto said = reply(1, {finding(1, read->first().a.body, read->first().b.body)});
        MemoryPatch patch;
        patch.body = green + " This does not cover releases.";
        VERIFY_OK(f.store->update(a.id, 1, patch, theUser()));
        const auto edited = *f.store->get(a.id);
        VERIFY_OK(checks.recordChat(edited, "releases are covered now", "Releases are covered.", "claude", 10));
        VERIFY_OK(checks.record(*read, said, "claude", 20));
        // A slower agent answers about the first version. The finding about the current one stays.
        VERIFY_OK(checks.recordChat(a, "merge whenever you like", "The rule was dropped.", "codex", 30));
        const auto open = checks.open(true);
        QCOMPARE(open->size(), 1);
        QCOMPARE(open->first().reason, "Releases are covered.");
        QCOMPARE(checks.waiting(16)->size(), 1);
        // The owner decided while a second read was under way.
        const auto again = checks.waiting(16);
        const auto flagged = reply(1, {finding(1, again->first().a.body, again->first().b.body)});
        for (int i = 0; i < 2; ++i)
            VERIFY_OK(checks.record(*again, flagged, "claude", 40));
        const auto cards = checks.open();
        VERIFY_OK(cards);
        for (const auto &x : *cards)
            if (x.other)
                VERIFY_OK(checks.settle(x.id, "keep", x.note.rev, x.other->rev));
        VERIFY_OK(checks.record(*again, flagged, "claude", 50));
        QCOMPARE(checks.open()->size(), 1);
    }
    void withdrawnNotesLeaveTheCard_data()
    {
        QTest::addColumn<QString>("how");
        for (const char *how : {"expired", "file", "private", "archived"})
            QTest::newRow(how) << how;
    }
    void withdrawnNotesLeaveTheCard()
    {
        QFETCH(QString, how);
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        flag(f, 2);
        NoteChecks checks(f.db);
        const auto card = checks.open()->first();
        QCOMPARE(warned(f, {b.id}).size(), 1);
        if (how == "file")
            attach(f, a);
        else if (how == "archived")
            VERIFY_OK(f.store->archive(a.id, 1, theUser()));
        else {
            MemoryPatch patch;
            if (how == "expired")
                patch.validUntil = "2020-01-01T00:00:00Z";
            else
                patch.sensitivity = Sensitivity::Private;
            VERIFY_OK(f.store->update(a.id, 1, patch, theUser()));
        }
        QVERIFY(checks.open(true)->isEmpty());
        QVERIFY(warned(f, {a.id, b.id}).isEmpty());
        QVERIFY(!checks.settle(card.id, a.id, card.note.rev, card.other->rev));
        QVERIFY(!checks.settle(card.id, b.id, card.note.rev, card.other->rev));
        QCOMPARE(f.store->get(b.id)->status, MemoryStatus::Active);
    }
    void finalLookHoldsTheWriteLock()
    {
        TestStore f;
        save(f, green);
        save(f, asked);
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        // By the time the model is called the lock is free again, and the run is already counted.
        Extractor reader{[] { return Allowance{}; }, [&](const QJsonArray &input) {
                             Database other;
                             Database::Options quick;
                             quick.busyTimeoutMs = 1;
                             [&] {
                                 VERIFY_OK(other.open(f.db.path(), quick));
                                 VERIFY_OK(Store(other).setSetting("probe", "1"));
                                 QCOMPARE(Learning(other, "claude").status(1000)["runs"].toInt(), 1);
                             }();
                             return reply(int(input.size()));
                         }, "claude"};
        VERIFY_OK(learner.checkNotes(reader, 1000));
        QCOMPARE(*f.store->setting("probe"), QString("1"));
    }
    void newerFindingsDoNotHideAWarning()
    {
        TestStore f;
        const auto rule = save(f, green);
        NoteChecks checks(f.db);
        VERIFY_OK(checks.recordChat(rule, "merge whenever you like now", "The rule was dropped.", "claude", 10));
        for (int i = 0; i < 25; ++i) {
            const auto old = save(f, asked + " Case " + QString::number(i) + ".");
            const NotePair pair = rule.id < old.id ? NotePair{rule, old} : NotePair{old, rule};
            for (int read = 0; read < 2; ++read)
                VERIFY_OK(checks.record({pair}, reply(1, {finding(1, pair.a.body, pair.b.body, "outdated", pair.a.id == old.id ? "a" : "b")}), "claude", 20));
        }
        QCOMPARE(checks.open()->size(), 26);
        QCOMPARE(warned(f, {rule.id}).value(rule.id), QString("may be outdated"));
    }
    void warningsNameOnlyReachableNotes()
    {
        TestStore f;
        const auto rule = save(f, green, "prefs"), project = save(f, asked);
        flag(f, 2);
        const auto here = [](const QString &area) { return area == "prefs"; };
        QVERIFY(NoteChecks::warnings(f.db, {rule.id}, here).isEmpty());
        QCOMPARE(warned(f, {rule.id}).value(rule.id), "conflicts with " + project.id);
    }
    void repliesMustFit()
    {
        const auto ok = finding(1, green, asked);
        QVERIFY(NoteChecks::valid(reply(2, {ok}), 2));
        QVERIFY(NoteChecks::valid(reply(2), 2));
        // A count that is off means part of the batch may not have been read.
        QVERIFY(!NoteChecks::valid(reply(1), 2));
        QVERIFY(!NoteChecks::valid(reply(2, {finding(3, green, asked)}), 2));
        QVERIFY(!NoteChecks::valid(reply(2, {finding(1, green, asked, "delete")}), 2));
        auto extra = ok;
        extra["command"] = "archive";
        QVERIFY(!NoteChecks::valid(reply(2, {extra}), 2));
        QVERIFY(!NoteChecks::valid({{"checked", 2}}, 2));
        // The second answer may belong to the other pair.
        QVERIFY(!NoteChecks::valid(reply(2, {ok, ok}), 2));
    }
    void changedNotesAreReadAgain()
    {
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        flag(f, 2);
        NoteChecks checks(f.db);
        MemoryPatch patch;
        patch.body = green + " This does not cover releases.";
        VERIFY_OK(f.store->update(a.id, 1, patch, theUser()));
        // The finding was about the old text.
        QVERIFY(checks.open(true)->isEmpty());
        QVERIFY(warned(f, {a.id, b.id}).isEmpty());
        QCOMPARE(checks.waiting(16)->size(), 1);
        VERIFY_OK(checks.record(*checks.waiting(16), reply(1), "claude", 9));
        QVERIFY(checks.waiting(16)->isEmpty());
        // Case can be the whole difference in a path or a flag.
        MemoryPatch flagged;
        flagged.body = patch.body->toUpper();
        VERIFY_OK(f.store->update(a.id, 2, flagged, theUser()));
        QCOMPARE(checks.waiting(16)->size(), 1);
        VERIFY_OK(checks.record(*checks.waiting(16), reply(1), "claude", 9));
        // Where a note applies matters as much as what it says.
        MemoryPatch moved;
        moved.area = "prefs";
        VERIFY_OK(f.store->update(a.id, 3, moved, theUser()));
        QCOMPARE(checks.waiting(16)->size(), 1);
    }
    void settling()
    {
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        flag(f, 2, "outdated", "a");
        NoteChecks checks(f.db);
        const auto found = checks.open()->first();
        QCOMPARE(found.staleId, found.note.id);
        QCOMPARE(warned(f, {a.id, b.id}).size(), 1);
        QCOMPARE(warned(f, {found.staleId}).value(found.staleId), "may be outdated");
        QVERIFY(checks.settle(found.id, "keep", 7, 1).isConflict());
        QVERIFY(!checks.settle(found.id, "m_zzzzzzzz", 1, 1));
        VERIFY_OK(checks.settle(found.id, found.note.id, 1, 1));
        QCOMPARE(f.store->get(found.note.id)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(found.other->id)->status, MemoryStatus::Active);
        QVERIFY(checks.open(true)->isEmpty());

        TestStore g;
        save(g, green);
        save(g, asked);
        flag(g, 2);
        NoteChecks kept(g.db);
        VERIFY_OK(kept.settle(kept.open()->first().id, "keep", 1, 1));
        QVERIFY(kept.open(true)->isEmpty());
        // Kept pairs are not raised again.
        QVERIFY(kept.waiting(16)->isEmpty());
    }
    void chatEvidence()
    {
        TestStore f;
        const auto a = save(f, "Orchard releases need two approvals.");
        NoteChecks checks(f.db);
        const qint64 day = 86400;
        VERIFY_OK(checks.recordChat(a, "releases need no approval any more", "Approvals were dropped.", "codex", day));
        const auto found = checks.open();
        QCOMPARE(found->size(), 1);
        QVERIFY(!found->first().other);
        QCOMPARE(warned(f, {a.id}).value(a.id), "may be outdated");
        VERIFY_OK(checks.settle(found->first().id, "keep", 1));
        // The owner just said the note is right. One more chat must not ask again straight away.
        const auto now = QDateTime::currentSecsSinceEpoch();
        VERIFY_OK(checks.recordChat(a, "releases need no approval any more", "Approvals were dropped.", "codex", now));
        QVERIFY(checks.open()->isEmpty());
        VERIFY_OK(checks.recordChat(a, "releases need no approval any more", "Approvals were dropped.", "codex", now + 40 * day));
        QCOMPARE(checks.open()->size(), 1);
        MemoryPatch hide;
        hide.sensitivity = Sensitivity::Private;
        VERIFY_OK(f.store->update(a.id, 1, hide, theUser()));
        QVERIFY(checks.open(true)->isEmpty());
        QVERIFY(warned(f, {a.id}).isEmpty());
    }

    // ---- The learner.
    void learnerReadsNotesWhenIdle()
    {
        TestStore f;
        save(f, green);
        save(f, asked);
        Learning learner(f.db, "claude");
        int calls = 0;
        Extractor reader{[] { return Allowance{}; }, [&](const QJsonArray &input) {
                             ++calls;
                             auto r = reply(int(input.size()), {finding(1, input[0]["a"]["text"].toString(), input[0]["b"]["text"].toString())});
                             r["_usage"] = QJsonObject{{"input_tokens", 900}, {"output_tokens", 100}};
                             return r;
                         }, "claude"};
        // Nothing leaves the Mac while learning is off.
        VERIFY_OK(learner.checkNotes(reader, 1000));
        QCOMPARE(calls, 0);
        VERIFY_OK(learner.configure("enable"));
        VERIFY_OK(NoteChecks(f.db).setEnabled(false));
        VERIFY_OK(learner.checkNotes(reader, 1000));
        QCOMPARE(calls, 0);
        VERIFY_OK(NoteChecks(f.db).setEnabled(true));
        VERIFY_OK(learner.checkNotes(reader, 1000));
        QCOMPARE(calls, 1);
        QCOMPARE(learner.status(1000)["tokens"].toInt(), 1000);
        // The next batch waits, and an idle library costs nothing.
        VERIFY_OK(learner.checkNotes(reader, 1100));
        QCOMPARE(calls, 1);
        VERIFY_OK(learner.checkNotes(reader, 1600));
        QCOMPARE(calls, 2);
        QCOMPARE(NoteChecks(f.db).open()->size(), 1);
        VERIFY_OK(learner.checkNotes(reader, 2200));
        QCOMPARE(calls, 2);
    }
    void failedReadDoesNotHoldUpLearning()
    {
        TestStore f;
        save(f, green);
        save(f, asked);
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        int calls = 0;
        Extractor broken{[] { return Allowance{}; }, [&](const QJsonArray &) { ++calls; return QJsonObject{}; }, "claude"};
        VERIFY_OK(learner.checkNotes(broken, 1000));
        QCOMPARE(calls, 1);
        QCOMPARE(learner.status(1001)["after"].toInteger(), 0);
        VERIFY_OK(learner.checkNotes(broken, 1700));
        QCOMPARE(calls, 1);
        QCOMPARE(NoteChecks(f.db).waiting(16)->size(), 1);
        // The next try is a day away, not at the next hour.
        VERIFY_OK(learner.checkNotes(broken, 9000));
        QCOMPARE(calls, 1);
        VERIFY_OK(learner.checkNotes(broken, 1000 + 86400));
        QCOMPARE(calls, 2);
    }
    void nothingWithdrawnIsSent_data()
    {
        QTest::addColumn<QString>("how");
        for (const char *how : {"private", "file", "off"})
            QTest::newRow(how) << how;
    }
    // The account check can take seconds. What the owner changes meanwhile counts.
    void nothingWithdrawnIsSent()
    {
        QFETCH(QString, how);
        TestStore f;
        const auto a = save(f, green), b = save(f, asked);
        save(f, "Prune the vineyard rows in winter.", "project/vineyard");
        save(f, "Prune the vineyard rows in spring.", "project/vineyard");
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        const auto withdraw = [&] {
            if (how == "off")
                VERIFY_OK(NoteChecks(f.db).setEnabled(false));
            else if (how == "file")
                attach(f, a);
            else {
                MemoryPatch hide;
                hide.sensitivity = Sensitivity::Private;
                VERIFY_OK(f.store->update(a.id, 1, hide, theUser()));
            }
        };
        QByteArray sent;
        Extractor reader{[&] { withdraw(); return Allowance{}; }, [&](const QJsonArray &input) {
                             sent = QJsonDocument(input).toJson();
                             return reply(int(input.size()));
                         }, "claude"};
        VERIFY_OK(learner.checkNotes(reader, 1000));
        QVERIFY(!sent.contains("orchard"));
        QCOMPARE(sent.contains("vineyard"), how != "off");
        QCOMPARE(learner.status(1000)["runs"].toInt(), how == "off" ? 0 : 1);
        Q_UNUSED(b)
    }
    void limitsLeaveRoomForChats()
    {
        TestStore f;
        save(f, green);
        save(f, asked);
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        VERIFY_OK(learner.setLimits({{"daily", 5}}));
        int calls = 0;
        Extractor reader{[] { return Allowance{}; }, [&](const QJsonArray &input) {
                             ++calls;
                             return reply(int(input.size()), {finding(1, input[0]["a"]["text"].toString(), input[0]["b"]["text"].toString())});
                         }, "claude"};
        VERIFY_OK(learner.checkNotes(reader, 100000));
        VERIFY_OK(learner.checkNotes(reader, 100000 + 7200));
        QCOMPARE(calls, 1);
        VERIFY_OK(learner.checkNotes(reader, 100000 + 86400));
        QCOMPARE(calls, 2);

        // The only run of the day belongs to the next conversation.
        const qint64 later = 100000 + 3 * 86400;
        VERIFY_OK(learner.setLimits({{"daily", 1}}));
        VERIFY_OK(f.store->setSetting("checks/after", "0"));
        save(f, green + " Always.");
        VERIFY_OK(learner.checkNotes(reader, later));
        QCOMPARE(calls, 2);
        // So does any run while a conversation waits for its idle time.
        VERIFY_OK(learner.setLimits({{"daily", 5}}));
        QJsonObject turn{{"cwd", f.env.root()}, {"session_id", "s"}, {"prompt_id", "p"},
                         {"prompt", "Which orchard rows are pruned first?"}, {"last_assistant_message", "The northern rows are first."}};
        VERIFY_OK(learner.capture(turn, false, later));
        VERIFY_OK(learner.capture(turn, true, later));
        VERIFY_OK(learner.checkNotes(reader, later + 60));
        QCOMPARE(calls, 2);
        // Also when it arrives while the account is being checked.
        VERIFY_OK(f.db.exec("DELETE FROM learning_turns"));
        auto busy = reader;
        busy.quota = [&] {
            [&] { VERIFY_OK(learner.capture(turn, false, later)); VERIFY_OK(learner.capture(turn, true, later)); }();
            return Allowance{};
        };
        VERIFY_OK(learner.checkNotes(busy, later + 60));
        QCOMPARE(calls, 2);
        QCOMPARE(learner.status(later + 60)["queued"].toInt(), 1);
        VERIFY_OK(f.store->setSetting("checks/after", "0"));
        VERIFY_OK(learner.setLimits({{"daily", 0}}));
        VERIFY_OK(learner.checkNotes(reader, later + 60));
        QCOMPARE(calls, 3);
    }
    void claudeReadsWhenBothLearn()
    {
        TestStore f;
        save(f, green);
        save(f, asked);
        Learning claude(f.db, "claude"), codex(f.db, "codex");
        VERIFY_OK(claude.configure("enable"));
        VERIFY_OK(codex.configure("enable"));
        int calls = 0;
        Extractor reader{[] { return Allowance{}; }, [&](const QJsonArray &input) { ++calls; return reply(int(input.size())); }, "codex"};
        VERIFY_OK(codex.checkNotes(reader, 1000));
        QCOMPARE(calls, 0);
        // Claude waiting for its limit or sign-in is not permission to send its notes elsewhere.
        VERIFY_OK(f.store->setSetting("claude/learning_after", "9000"));
        QVERIFY(claude.status(1000)["after"].toInteger() > 1000);
        VERIFY_OK(codex.checkNotes(reader, 1000));
        QCOMPARE(calls, 0);
        VERIFY_OK(claude.configure("disable"));
        // Switched on again while Codex's account was being checked.
        auto slow = reader;
        slow.quota = [&] { [&] { VERIFY_OK(claude.configure("enable")); }(); return Allowance{}; };
        VERIFY_OK(codex.checkNotes(slow, 1000));
        QCOMPARE(calls, 0);
        VERIFY_OK(claude.configure("disable"));
        VERIFY_OK(f.store->setSetting("checks/after", "0"));
        VERIFY_OK(codex.checkNotes(reader, 1000));
        QCOMPARE(calls, 1);
    }
    void chatsFlagShownNotes()
    {
        TestStore f;
        const auto shown = save(f, "Orchard releases need two approvals."), unseen = save(f, "Use four spaces in Python files.");
        // Given a file while the learner checks the account.
        const auto filed = save(f, "The orchard map is on the shed wall.");
        const auto hidden = save(f, "The orchard gate code changed.", "project/orchard", Sensitivity::Private);
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        VERIFY_OK(f.env.paths().ensureCacheDir());
        QFile state(Learning::recallStatePath(f.env.paths(), "claude", "s"));
        QVERIFY(state.open(QIODevice::WriteOnly));
        state.write(QJsonDocument(QJsonObject{{shown.id, 1}, {hidden.id, 1}, {filed.id, 1}, {"bytes", 90}, {"prefs", true}}).toJson());
        state.close();
        const auto turn = [&](QString id, qint64 at) {
            QJsonObject p{{"cwd", f.env.root()}, {"session_id", "s"}, {"prompt_id", id},
                          {"prompt", "Releases need no approval any more, I turned the rule off."}, {"last_assistant_message", "Understood, releasing now."}};
            VERIFY_OK(learner.capture(p, false, at));
            VERIFY_OK(learner.capture(p, true, at));
        };
        turn("a", 100);
        QJsonArray given;
        QJsonArray outdated{QJsonObject{{"note", 1}, {"quote", "Releases need no approval any more"}, {"reason", "The approval rule was turned off."}},
                            // Not something anyone said, and a note that was never shown.
                            QJsonObject{{"note", 1}, {"quote", "Approvals are forbidden forever"}, {"reason", "Made up."}},
                            QJsonObject{{"note", 2}, {"quote", "Releases need no approval any more"}, {"reason", "No such note."}}};
        Extractor reader{[&] { attach(f, filed); return Allowance{}; }, [&](const QJsonArray &input) {
                             given = input;
                             return QJsonObject{{"memories", QJsonArray{}}, {"outdated", outdated}};
                         }, "claude"};
        VERIFY_OK(learner.process(reader, 800));
        QCOMPARE(given.size(), 2);
        const auto notes = given.last()["saved_notes"].toArray();
        QCOMPARE(notes.size(), 1);
        QCOMPARE(notes.first()["text"].toString(), shown.body);
        const auto open = NoteChecks(f.db).open();
        QCOMPARE(open->size(), 1);
        QCOMPARE(open->first().note.id, shown.id);
        QCOMPARE(open->first().quote, "Releases need no approval any more");
        QCOMPARE(f.store->get(unseen.id)->rev, 1);
        QCOMPARE(learner.status(900)["queued"].toInt(), 0);
    }
    void agentThreadsFlagOnlyTheirProject()
    {
        TestStore f;
        const auto own = save(f, "Orchard releases need two approvals."), global = save(f, "Releases happen on Mondays.", "prefs"),
                   other = save(f, "Harbour releases need a pilot.", "project/harbour");
        Learning learner(f.db, "claude");
        VERIFY_OK(learner.configure("enable"));
        VERIFY_OK(f.env.paths().ensureCacheDir());
        QFile state(Learning::recallStatePath(f.env.paths(), "claude", "s"));
        QVERIFY(state.open(QIODevice::WriteOnly));
        state.write(QJsonDocument(QJsonObject{{own.id, 1}, {global.id, 1}, {other.id, 1}}).toJson());
        state.close();
        const auto folder = f.env.root() + "/orchard";
        QVERIFY(QDir().mkpath(folder + "/.git"));
        const QString asked = "The secret migration moves releases to Friday.", replied = "The release script no longer checks approvals.";
        QJsonObject p{{"cwd", folder}, {"session_id", "s"}, {"prompt_id", "a"},
                      {"prompt", "[T3 Code: the agent in T3 thread \"500d6792\" sent this message, not the user.]\n\n" + asked},
                      {"last_assistant_message", replied + " " + QString(300, 'x')}};
        VERIFY_OK(learner.capture(p, false, 100, "mcp:launch:05e426ac"));
        VERIFY_OK(learner.capture(p, true, 100, "mcp:launch:05e426ac"));
        Extractor reader{[] { return Allowance{}; }, [&](const QJsonArray &) {
                             QJsonArray outdated;
                             for (int i = 1; i <= 3; ++i)
                                 for (const auto &quote : {asked, replied})
                                     outdated.append(QJsonObject{{"note", i}, {"quote", quote}, {"reason", "The release rule changed."}});
                             return QJsonObject{{"memories", QJsonArray{}}, {"outdated", outdated}};
                         }, "claude"};
        VERIFY_OK(learner.process(reader, 800));
        // The quote is shown wherever the note is, so it must not leave the project, and only the reply is evidence.
        const auto open = NoteChecks(f.db).open();
        QCOMPARE(open->size(), 1);
        QCOMPARE(open->first().note.id, own.id);
        QCOMPARE(open->first().quote, replied);
    }
};
QTEST_GUILESS_MAIN(NoteChecksTest)
#include "tst_notechecks.moc"

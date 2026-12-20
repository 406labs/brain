// Which inbox suggestions become desktop notifications, and what they may say.
#include "testsupport.h"

#include <brain/notifications.h>

using namespace brain;

namespace {

ProposalRequest suggestion(const QString &title, const QString &area, const QString &batch = {},
                           const QString &body = {})
{
    auto request = addRequest(body.isEmpty() ? title + QStringLiteral(" stays useful across sessions.") : body, area);
    request.fields.title = title;
    if (!batch.isEmpty())
        request.importBatchId = batch;
    return request;
}

} // namespace

class NotificationsTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultsAreOnWithoutText()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        Notifications n(f.db);
        QVERIFY(n.enabled());
        QVERIFY(!n.previews());
        VERIFY_OK(n.setEnabled(false));
        VERIFY_OK(n.setPreviews(true));
        QVERIFY(!n.enabled());
        QVERIFY(n.previews());
    }

    void groupsByBatchAndSession()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        const auto codex = Actor::forAgent(QStringLiteral("codex"), QStringLiteral("s1"), QStringLiteral("Learning / brain"));
        QStringList batch;
        for (const auto &title : {QStringLiteral("Release notes"), QStringLiteral("Build folder"), QStringLiteral("Test data")}) {
            auto p = f.store->propose(suggestion(title, QStringLiteral("project/brain"), QStringLiteral("learn_one")), codex);
            VERIFY_OK(p);
            batch << p->id;
        }
        const auto session = Actor::forAgent(QStringLiteral("claude"), QStringLiteral("s2"));
        auto c1 = f.store->propose(suggestion(QStringLiteral("Deploy order"), QStringLiteral("general")), session);
        auto c2 = f.store->propose(suggestion(QStringLiteral("Review owner"), QStringLiteral("general")), session);
        auto alone = f.store->propose(suggestion(QStringLiteral("Lone note"), QStringLiteral("general")),
                                      Actor::forAgent(QStringLiteral("cli")));
        // Imports and the owner's own notes happen in front of the owner.
        auto imported = f.store->propose(suggestion(QStringLiteral("Imported note"), QStringLiteral("general"), QStringLiteral("imp_1")),
                                         Actor::forImport(QStringLiteral("file"), QStringLiteral("codex")));
        VERIFY_OK(f.store->create(draft(QStringLiteral("Typed by the owner."), QStringLiteral("general")), theUser()));
        VERIFY_OK(c1);
        VERIFY_OK(c2);
        VERIFY_OK(alone);
        VERIFY_OK(imported);

        const auto items = Notifications(f.db).collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 3);
        QCOMPARE(items->at(0).key, QStringLiteral("learn_one"));
        QCOMPARE(items->at(0).proposalIds, batch);
        QCOMPARE(items->at(0).title, QStringLiteral("3 new suggestions from Codex"));
        QCOMPARE(items->at(0).body, QStringLiteral("brain \u00B7 Open Activity to review."));
        QCOMPARE(items->at(1).key, QStringLiteral("claude/s2"));
        QCOMPARE(items->at(1).proposalIds, (QStringList{c1->id, c2->id}));
        QCOMPARE(items->at(1).title, QStringLiteral("2 new suggestions from Claude"));
        QCOMPARE(items->at(1).body, QStringLiteral("Open Activity to review."));
        QCOMPARE(items->at(2).proposalIds, QStringList{alone->id});
        QCOMPARE(items->at(2).title, QStringLiteral("New suggestion from cli"));

        // Each suggestion is announced once, whichever connection asks next.
        Database other;
        VERIFY_OK(other.open(f.env.databasePath()));
        const auto again = Notifications(other).collect();
        VERIFY_OK(again);
        QVERIFY(again->isEmpty());
    }

    void skipsSuggestionsDecidedBeforeTheSweep()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        const auto batch = QStringLiteral("learn_two");
        auto kept = f.store->propose(suggestion(QStringLiteral("Kept"), QStringLiteral("general"), batch,
                                                QStringLiteral("Run the linter before pushing.")), claude());
        auto dismissed = f.store->propose(suggestion(QStringLiteral("Dismissed"), QStringLiteral("general"), batch,
                                                     QStringLiteral("Cats prefer warm windowsills.")), claude());
        auto saved = f.store->propose(suggestion(QStringLiteral("Auto-saved"), QStringLiteral("general"), batch,
                                                 QStringLiteral("The quarterly report ships in March.")), claude());
        VERIFY_OK(kept);
        VERIFY_OK(dismissed);
        VERIFY_OK(saved);
        VERIFY_OK(f.store->reject(dismissed->id, theUser()));
        VERIFY_OK(f.store->accept(saved->id, theUser()));
        const auto items = Notifications(f.db).collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().proposalIds, QStringList{kept->id});
        QCOMPARE(items->first().title, QStringLiteral("New suggestion from Claude"));
    }

    void aSweepWaitsForAnOpenBatch()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        Database other;
        Database::Options quick;
        quick.busyTimeoutMs = 50;
        VERIFY_OK(other.open(f.env.databasePath(), quick));
        const auto batch = QStringLiteral("learn_open");
        QString kept;
        {
            // Learning proposes and auto-saves a batch in one transaction.
            Transaction tx(f.db);
            VERIFY_OK(tx.status());
            auto pending = f.store->propose(suggestion(QStringLiteral("Pending"), QStringLiteral("general"), batch,
                                                       QStringLiteral("Run the linter before pushing.")), claude());
            auto saved = f.store->propose(suggestion(QStringLiteral("Saved"), QStringLiteral("general"), batch,
                                                     QStringLiteral("The quarterly report ships in March.")), claude());
            VERIFY_OK(pending);
            VERIFY_OK(saved);
            kept = pending->id;
            const auto during = Notifications(other).collect();
            QVERIFY(!during.ok());
            QCOMPARE(during.code(), ResultCode::Busy);
            VERIFY_OK(f.store->accept(saved->id, theUser()));
            VERIFY_OK(tx.commit());
        }
        const auto items = Notifications(other).collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().proposalIds, QStringList{kept});
    }

    void turningOffSkipsTheBacklog()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        Notifications n(f.db);
        VERIFY_OK(n.setEnabled(false));
        VERIFY_OK(f.store->propose(suggestion(QStringLiteral("While off"), QStringLiteral("general")), claude()));
        auto quiet = n.collect();
        VERIFY_OK(quiet);
        QVERIFY(quiet->isEmpty());
        VERIFY_OK(n.setEnabled(true));
        quiet = n.collect();
        VERIFY_OK(quiet);
        QVERIFY(quiet->isEmpty());
        auto later = f.store->propose(suggestion(QStringLiteral("After"), QStringLiteral("general")), claude());
        VERIFY_OK(later);
        const auto items = n.collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().proposalIds, QStringList{later->id});
    }

    void previewsShowOnlyNormalText()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        Notifications n(f.db);
        const auto codex = Actor::forAgent(QStringLiteral("codex"), QStringLiteral("s1"));
        VERIFY_OK(f.store->propose(suggestion(QStringLiteral("Quiet title"), QStringLiteral("project/atlas"), QStringLiteral("learn_a")), codex));
        auto items = n.collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 1);
        QVERIFY(!items->first().body.contains(QStringLiteral("Quiet")));
        QVERIFY(!items->first().body.contains(QStringLiteral("useful")));

        VERIFY_OK(n.setPreviews(true));
        VERIFY_OK(f.store->propose(suggestion(QStringLiteral("Shown title"), QStringLiteral("project/atlas"), QStringLiteral("learn_b")), codex));
        VERIFY_OK(f.store->propose(suggestion(QStringLiteral("Second title"), QStringLiteral("project/atlas"), QStringLiteral("learn_b")), codex));
        // Private areas never show text or their name, previews or not.
        VERIFY_OK(f.store->propose(suggestion(QStringLiteral("Clinic hours"), QStringLiteral("health"), QStringLiteral("learn_c")), codex));
        auto sealed = suggestion(QStringLiteral("Hidden plan"), QStringLiteral("project/vault"), QStringLiteral("learn_d"));
        sealed.fields.sensitivity = Sensitivity::Private;
        VERIFY_OK(f.store->propose(sealed, codex));
        items = n.collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 3);
        QCOMPARE(items->at(0).body, QStringLiteral("\u201CShown title\u201D and 1 more"));
        QCOMPARE(items->at(1).body, QStringLiteral("Open Activity to review."));
        QCOMPARE(items->at(2).body, QStringLiteral("Open Activity to review."));
    }

    void previewsKeepTheTargetsPrivacy()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        Notifications n(f.db);
        VERIFY_OK(n.setPreviews(true));
        auto note = draft(QStringLiteral("Account number stays here."), QStringLiteral("general"));
        note.sensitivity = Sensitivity::Private;
        auto target = f.store->create(note, theUser());
        VERIFY_OK(target);
        VERIFY_OK(n.collect());
        ProposalRequest change;
        change.action = ProposalAction::Update;
        change.targetId = target->id;
        change.targetRev = target->rev;
        change.fields.title = QStringLiteral("Renamed account");
        VERIFY_OK(f.store->propose(change, claude()));
        const auto items = n.collect();
        VERIFY_OK(items);
        QCOMPARE(items->size(), 1);
        QCOMPARE(items->first().body, QStringLiteral("Open Activity to review."));
    }
};

QTEST_GUILESS_MAIN(NotificationsTest)
#include "tst_notifications.moc"

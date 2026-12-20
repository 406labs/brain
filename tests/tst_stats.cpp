#include "testsupport.h"
#include <QFile>
#include <QJsonArray>
#include <brain/recallbudget.h>
#include <brain/recallstats.h>
using namespace brain;

class StatsTest : public QObject
{
    Q_OBJECT
    QString save(TestStore &f, const QString &body, Sensitivity level = Sensitivity::Normal,
                 const QString &area = "project/orchard")
    {
        auto fields = draft(body, area);
        fields.sensitivity = level;
        auto m = f.store->create(fields, theUser());
        return m ? m->id : QString();
    }
    qint64 now(TestStore &f, int daysAgo = 0) { return f.clock.now().toSecsSinceEpoch() - qint64(daysAgo) * 86400; }
    void queue(TestStore &f, const QString &agent, RecallTrigger trigger, QStringList ids, int daysAgo = 0)
    {
        QVERIFY(RecallStats::enqueue(f.env.paths(), {now(f, daysAgo), agent, trigger, ids}));
    }
    QJsonObject find(const QJsonArray &rows, const QString &id)
    {
        for (const auto &row : rows)
            if (row.toObject()["id"].toString() == id)
                return row.toObject();
        return {};
    }
  private slots:
    void countsAndRankings()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        const auto prefs = save(f, "Use the GitHub CLI.", Sensitivity::Normal, "prefs");
        const auto release = save(f, "Sign the build before upload.");
        const auto spare = save(f, "Water the seedlings weekly.");
        const auto hidden = save(f, "The supplier contact is private.", Sensitivity::Private);
        save(f, "Legal documents.", Sensitivity::Sealed);
        queue(f, "claude", RecallTrigger::Session, {prefs});
        queue(f, "claude", RecallTrigger::Session, {prefs});
        queue(f, "claude", RecallTrigger::Prompt, {release, prefs});
        queue(f, "claude", RecallTrigger::Prompt, {});
        queue(f, "claude", RecallTrigger::Prompt, {release, "m_zzzzzzzz", release});
        queue(f, "codex", RecallTrigger::Prompt, {release});
        queue(f, "cli", RecallTrigger::Explicit, {hidden});

        RecallStats stats(f.db, f.env.paths(), f.clock);
        QCOMPARE(*stats.ingest(), 7);
        QVERIFY(!QFile::exists(RecallStats::queuePath(f.env.paths())));
        QCOMPARE(*stats.ingest(), 0);

        auto report = stats.report(10, 30);
        VERIFY_OK(report);
        const auto totals = (*report)["totals"].toObject();
        // Prompts that found nothing still count, so the share of useful prompts is visible.
        QCOMPARE(totals["prompt"].toObject()["events"].toInt(), 4);
        QCOMPARE(totals["prompt"].toObject()["with_hits"].toInt(), 3);
        // Unknown and repeated ids within one event are not counted.
        QCOMPARE(totals["prompt"].toObject()["hits"].toInt(), 4);
        QCOMPARE(totals["session"].toObject()["hits"].toInt(), 2);
        QCOMPARE(totals["explicit"].toObject()["events"].toInt(), 1);

        const auto prompts = (*report)["top_prompt"].toArray();
        QCOMPARE(prompts.first().toObject()["id"].toString(), release);
        QCOMPARE(prompts.first().toObject()["count"].toInt(), 3);
        QCOMPARE(find(prompts, prefs)["count"].toInt(), 1);
        QCOMPARE((*report)["top_session"].toArray().first().toObject()["count"].toInt(), 2);
        // Lists for agents and the CLI never name private memories.
        QVERIFY((*report)["top_explicit"].toArray().isEmpty());
        QCOMPARE((*stats.report(10, 30, true))["top_explicit"].toArray().first().toObject()["id"].toString(), hidden);

        const auto agents = (*report)["agents"].toObject();
        QCOMPARE(agents["claude"].toObject()["prompt"].toInt(), 3);
        QCOMPARE(agents["codex"].toObject()["prompt"].toInt(), 1);

        const auto library = (*report)["library"].toObject();
        QCOMPARE(library["active"].toInt(), 5);
        QCOMPARE(library["automatic"].toInt(), 3);
        QCOMPARE(library["private"].toInt(), 1);
        QCOMPARE(library["sealed"].toInt(), 1);
        const auto never = (*report)["never"].toObject();
        QCOMPARE(never["count"].toInt(), 1);
        QCOMPARE(never["items"].toArray().first().toObject()["id"].toString(), spare);

        const auto timeline = (*report)["timeline"].toArray();
        QCOMPARE(timeline.size(), 30);
        QCOMPARE(timeline.last().toObject()["day"].toString(),
                 f.clock.now().toLocalTime().date().toString(Qt::ISODate));
        QCOMPARE(timeline.last().toObject()["prompts"].toInt(), 4);
        QCOMPARE(timeline.last().toObject()["prompts_with_hits"].toInt(), 3);
        QCOMPARE((*report)["areas"].toArray().first().toObject()["area"].toString(), "project/orchard");
    }
    void dormantAndWindow()
    {
        TestStore f;
        const auto old = save(f, "Sign the build before upload.");
        const auto fresh = save(f, "Water the seedlings weekly.");
        queue(f, "claude", RecallTrigger::Prompt, {old}, 10);
        queue(f, "claude", RecallTrigger::Prompt, {fresh});
        RecallStats stats(f.db, f.env.paths(), f.clock);
        VERIFY_OK(stats.ingest());
        auto week = stats.report(10, 7);
        VERIFY_OK(week);
        QCOMPARE((*week)["dormant"].toInt(), 1);
        QCOMPARE((*week)["never"].toObject()["count"].toInt(), 0);
        QCOMPARE((*week)["totals"].toObject()["prompt"].toObject()["events"].toInt(), 1);
        QCOMPARE((*stats.report(10, 30))["totals"].toObject()["prompt"].toObject()["events"].toInt(), 2);
    }
    void malformedQueueLines()
    {
        TestStore f;
        const auto id = save(f, "Sign the build before upload.");
        const auto at = QByteArray::number(now(f));
        QFile file(RecallStats::queuePath(f.env.paths()));
        VERIFY_OK(f.env.paths().ensureCacheDir());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not json\n[1,2]\n");
        file.write("[" + at + ",\"Bad Agent!\",\"prompt\",[\"" + id.toUtf8() + "\"]]\n");
        file.write("[" + at + ",\"claude\",\"whenever\",[\"" + id.toUtf8() + "\"]]\n");
        file.write("[" + QByteArray::number(now(f) + 3 * 86400) + ",\"claude\",\"prompt\",[\"" + id.toUtf8() + "\"]]\n");
        file.write("[" + at + ",\"claude\",\"prompt\",[\"" + id.toUtf8() + "\",\"../etc\"]]\n");
        file.close();
        RecallStats stats(f.db, f.env.paths(), f.clock);
        QCOMPARE(*stats.ingest(), 1);
        QCOMPARE((*stats.report())["top_prompt"].toArray().first().toObject()["count"].toInt(), 1);
    }
    void interruptedIngestKeepsEvents()
    {
        TestStore f;
        const auto id = save(f, "Sign the build before upload.");
        queue(f, "claude", RecallTrigger::Prompt, {id});
        const auto queuePath = RecallStats::queuePath(f.env.paths());
        QVERIFY(QFile::rename(queuePath, queuePath + ".ingesting"));
        queue(f, "claude", RecallTrigger::Prompt, {id});
        RecallStats stats(f.db, f.env.paths(), f.clock);
        QCOMPARE(*stats.ingest(), 2);
        QVERIFY(!QFile::exists(queuePath + ".ingesting"));
    }
    void turningOffDeletesCounts()
    {
        TestStore f;
        const auto id = save(f, "Sign the build before upload.");
        RecallStats stats(f.db, f.env.paths(), f.clock);
        queue(f, "claude", RecallTrigger::Prompt, {id});
        VERIFY_OK(stats.ingest());
        QVERIFY(RecallStats::enabled(f.db));
        VERIFY_OK(stats.setEnabled(false));
        QVERIFY(!RecallStats::enabled(f.db));
        auto report = stats.report();
        QVERIFY(!(*report)["enabled"].toBool());
        QVERIFY((*report)["top_prompt"].toArray().isEmpty());
        // Anything queued while off is dropped, not counted later.
        queue(f, "claude", RecallTrigger::Prompt, {id});
        QCOMPARE(*stats.ingest(), 0);
        QVERIFY(!QFile::exists(RecallStats::queuePath(f.env.paths())));
        VERIFY_OK(stats.setEnabled(true));
        queue(f, "claude", RecallTrigger::Prompt, {id});
        QCOMPARE(*stats.ingest(), 1);
        VERIFY_OK(stats.reset());
        QCOMPARE((*stats.report())["totals"].toObject()["prompt"].toObject()["events"].toInt(), 0);
    }
    void budgetDefaultsAndValidation()
    {
        TestStore f;
        auto budget = RecallBudget::load(f.db);
        QCOMPARE(budget.sessionStartBytes, 1200);
        QCOMPARE(budget.promptBytes, 1200);
        QCOMPARE(budget.promptMemories, 5);
        QCOMPARE(budget.sessionBytes, 9000);
        VERIFY_OK(RecallBudget::set(f.db, "session_start_bytes", 800));
        VERIFY_OK(RecallBudget::set(f.db, "prompt_memories", 2));
        QCOMPARE(RecallBudget::load(f.db).sessionStartBytes, 800);
        QCOMPARE(RecallBudget::load(f.db).promptMemories, 2);
        // Out of range or unknown values are refused, not clamped.
        QVERIFY(!RecallBudget::set(f.db, "prompt_memories", 11));
        QVERIFY(!RecallBudget::set(f.db, "session_bytes", 999));
        QVERIFY(!RecallBudget::set(f.db, "everything", 5));
        QCOMPARE(RecallBudget::load(f.db).promptMemories, 2);
        // A hook never fails on a bad stored value; it uses the default.
        VERIFY_OK(f.store->setSetting("recall_budget/prompt_bytes", "lots"));
        QCOMPARE(RecallBudget::load(f.db).promptBytes, 1200);
        VERIFY_OK(RecallBudget::reset(f.db));
        QCOMPARE(RecallBudget::load(f.db).sessionStartBytes, 1200);
        QCOMPARE(RecallBudget::load(f.db).promptMemories, 5);
        const auto ranges = RecallBudget::load(f.db).toJson()["ranges"].toObject();
        QCOMPARE(ranges["session_start_bytes"].toObject()["max"].toInt(), 4000);
    }
    void fullQueueDropsEvents()
    {
        TestStore f;
        VERIFY_OK(f.env.paths().ensureCacheDir());
        QFile file(RecallStats::queuePath(f.env.paths()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(1024 * 1024 + 1, '\n'));
        file.close();
        QVERIFY(!RecallStats::enqueue(f.env.paths(), {now(f), "claude", RecallTrigger::Prompt, {}}));
    }
};
QTEST_GUILESS_MAIN(StatsTest)
#include "tst_stats.moc"

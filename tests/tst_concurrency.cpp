// Several writers on separate connections, at once.
//
// Nothing here depends on timing: there are no sleeps and no deadlines. Each thread has its own
// connection with a very long busy timeout, retries on Conflict (and on Busy, should it ever
// surface), and the assertions are about the final state only.
#include "testsupport.h"

#include <brain/ids.h>

#include <QMutex>
#include <QSet>

#include <atomic>
#include <thread>
#include <vector>

using namespace brain;

namespace {

constexpr int kBusyTimeoutMs = 10 * 60 * 1000;
constexpr int kMaxAttempts = 1000000; // a bug must fail the test, not hang it

int count(Database &db, const char *sql)
{
    Statement st = db.prepare(sql);
    return st.next() ? st.intValue(0) : -1;
}

// One thread's connection.
struct Connection
{
    explicit Connection(const QString &path, Database::Mode mode = Database::Mode::ReadWrite)
    {
        Database::Options options;
        options.mode = mode;
        options.busyTimeoutMs = kBusyTimeoutMs;
        opened = db.open(path, options);
        store = std::make_unique<Store>(db);
    }

    Database db;
    Outcome opened;
    std::unique_ptr<Store> store;
};

// Errors from worker threads; Qt Test macros may only be used on the main thread.
class Problems
{
public:
    void add(const QString &what)
    {
        const QMutexLocker lock(&m_mutex);
        m_list << what;
    }
    QString text() const
    {
        const QMutexLocker lock(&m_mutex);
        return m_list.join(QStringLiteral("; "));
    }

private:
    mutable QMutex m_mutex;
    QStringList m_list;
};

void startTogether(std::vector<std::thread> &pool, std::atomic<bool> &go)
{
    go.store(true);
    for (std::thread &thread : pool)
        thread.join();
}

void waitFor(const std::atomic<bool> &go)
{
    while (!go.load())
        std::this_thread::yield();
}

} // namespace

class ConcurrencyTest : public QObject
{
    Q_OBJECT

private slots:
    void writersOnOneMemoryLoseNoUpdates();
    void proposalsFromManyConnectionsGetUniqueIds();
    void sameTextProposedAtOnceIsStoredOnce();
    void proposersEditorAndDeciderAtOnce();
    void staleRevisionIsCaughtAcrossConnections();
    void busyIsReportedAndNothingIsLost();
};

void ConcurrencyTest::writersOnOneMemoryLoseNoUpdates()
{
    TestEnv env;
    const QString path = env.databasePath();
    const int writers = 6;
    const int incrementsEach = 40;
    const int total = writers * incrementsEach;

    QString id;
    {
        Connection setup(path);
        VERIFY_OK(setup.opened);
        const auto created = setup.store->create(draft(QStringLiteral("Counter 0"), QStringLiteral("general")), theUser());
        VERIFY_OK(created);
        id = created->id;
    }

    Problems problems;
    std::atomic<bool> go{false};
    std::atomic<bool> writersDone{false};
    std::atomic<int> conflicts{0};
    std::atomic<int> busy{0};
    std::atomic<int> applied{0};
    std::atomic<int> snapshotsChecked{0};

    std::vector<std::thread> pool;
    for (int w = 0; w < writers; ++w) {
        pool.emplace_back([&, w] {
            Connection c(path);
            if (!c.opened.ok()) {
                problems.add(QStringLiteral("writer %1 open: %2").arg(w).arg(c.opened.message()));
                return;
            }
            waitFor(go);
            int done = 0;
            for (int attempt = 0; done < incrementsEach && attempt < kMaxAttempts; ++attempt) {
                // Read, add one, write back against the revision that was read.
                const auto current = c.store->get(id);
                if (!current.ok()) {
                    if (current.outcome().isBusy()) {
                        ++busy;
                        continue;
                    }
                    problems.add(QStringLiteral("writer %1 read: %2").arg(w).arg(current.message()));
                    return;
                }
                const int value = current->body.mid(8).toInt();
                MemoryFields patch;
                patch.body = QStringLiteral("Counter %1").arg(value + 1);
                const auto updated = c.store->update(id, current->rev, patch, theUser(), QStringLiteral("writer %1").arg(w));
                if (updated.ok()) {
                    ++done;
                    ++applied;
                    std::this_thread::yield(); // let the others in; affects only how much they interleave
                } else if (updated.outcome().isConflict()) {
                    ++conflicts; // someone else got there first: read again
                } else if (updated.outcome().isBusy()) {
                    ++busy;
                } else {
                    problems.add(QStringLiteral("writer %1 update: %2").arg(w).arg(describe(updated)));
                    return;
                }
            }
            if (done != incrementsEach)
                problems.add(QStringLiteral("writer %1 gave up after %2 increments").arg(w).arg(done));
        });
    }

    // A read-only connection watches while they write. Inside one read transaction the memory and
    // its history must always agree, whatever the writers are doing.
    std::thread reader([&] {
        Connection c(path, Database::Mode::ReadOnly);
        if (!c.opened.ok()) {
            problems.add(QStringLiteral("reader open: %1").arg(c.opened.message()));
            return;
        }
        waitFor(go);
        bool last = false;
        for (int round = 0; round < kMaxAttempts; ++round) {
            {
                Transaction snapshot(c.db, Database::TransactionMode::Deferred);
                if (!snapshot.status().ok()) {
                    problems.add(QStringLiteral("reader begin: %1").arg(snapshot.status().message()));
                    return;
                }
                const auto memory = c.store->get(id);
                const auto history = c.store->history(id);
                if (!memory.ok() || !history.ok()) {
                    problems.add(QStringLiteral("reader read: %1 %2").arg(memory.message(), history.message()));
                    return;
                }
                if (history->size() != memory->rev || history->last().snapshot.body != memory->body
                    || memory->body != QStringLiteral("Counter %1").arg(memory->rev - 1)) {
                    problems.add(QStringLiteral("reader saw a torn state at revision %1").arg(memory->rev));
                    return;
                }
                ++snapshotsChecked;
            }
            if (last)
                return;
            last = writersDone.load(); // one more look after the writers have finished
        }
    });

    startTogether(pool, go);
    writersDone.store(true);
    reader.join();

    QVERIFY2(problems.text().isEmpty(), qPrintable(problems.text()));
    QCOMPARE(applied.load(), total);
    QVERIFY(snapshotsChecked.load() >= 1);
    // Writers take the write lock up front and wait for it, so Busy has no reason to surface. If
    // it does, writes are being started as read transactions and upgraded, which SQLite refuses
    // at once under contention.
    QCOMPARE(busy.load(), 0);
    qInfo("%d updates, %d conflicts retried, %d busy retried, %d consistent snapshots read", applied.load(),
          conflicts.load(), busy.load(), snapshotsChecked.load());

    Connection check(path);
    VERIFY_OK(check.opened);
    const auto final = check.store->get(id);
    VERIFY_OK(final);
    // Every increment counted exactly once: none lost, none applied twice.
    QCOMPARE(final->body, QStringLiteral("Counter %1").arg(total));
    QCOMPARE(final->rev, total + 1);

    const auto history = check.store->history(id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), total + 1);
    QVector<int> perWriter(writers, 0);
    for (int i = 0; i < history->size(); ++i) {
        const Revision &r = history->at(i);
        QCOMPARE(r.rev, i + 1);
        QCOMPARE(r.snapshot.rev, i + 1);
        QCOMPARE(r.snapshot.body, QStringLiteral("Counter %1").arg(i));
        if (i > 0) {
            const int writer = r.reason.mid(7).toInt();
            QVERIFY(writer >= 0 && writer < writers);
            ++perWriter[writer];
        }
    }
    for (int w = 0; w < writers; ++w)
        QCOMPARE(perWriter.at(w), incrementsEach);

    QCOMPARE(count(check.db, "SELECT count(*) FROM memories"), 1);
    Statement integrity = check.db.prepare("PRAGMA integrity_check");
    QVERIFY(integrity.next());
    QCOMPARE(integrity.text(0), QStringLiteral("ok"));
    VERIFY_OK(check.db.exec("INSERT INTO memories_fts(memories_fts, rank) VALUES ('integrity-check', 1)"));
}

void ConcurrencyTest::proposalsFromManyConnectionsGetUniqueIds()
{
    TestEnv env;
    const QString path = env.databasePath();
    const int agents = 6;
    const int proposalsEach = 30;
    {
        Connection setup(path);
        VERIFY_OK(setup.opened);
    }

    Problems problems;
    std::atomic<bool> go{false};
    std::vector<QStringList> idsByAgent(static_cast<size_t>(agents));
    std::vector<std::thread> pool;
    for (int a = 0; a < agents; ++a) {
        pool.emplace_back([&, a] {
            Connection c(path);
            if (!c.opened.ok()) {
                problems.add(QStringLiteral("agent %1 open: %2").arg(a).arg(c.opened.message()));
                return;
            }
            const Actor actor = Actor::forAgent(QStringLiteral("agent-%1").arg(a), QStringLiteral("session-%1").arg(a));
            waitFor(go);
            for (int i = 0; i < proposalsEach; ++i) {
                const ProposalRequest request =
                    addRequest(QStringLiteral("Agent %1 noticed fact number %2.").arg(a).arg(i), QStringLiteral("general"));
                for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
                    const auto proposed = c.store->propose(request, actor);
                    if (proposed.ok()) {
                        idsByAgent[static_cast<size_t>(a)] << proposed->id;
                        break;
                    }
                    if (proposed.outcome().isBusy())
                        continue;
                    problems.add(QStringLiteral("agent %1 propose: %2").arg(a).arg(describe(proposed)));
                    return;
                }
            }
        });
    }
    startTogether(pool, go);
    QVERIFY2(problems.text().isEmpty(), qPrintable(problems.text()));

    QSet<QString> unique;
    for (const QStringList &proposalIds : idsByAgent) {
        QCOMPARE(proposalIds.size(), proposalsEach);
        for (const QString &id : proposalIds) {
            QVERIFY2(ids::isProposalId(id), qPrintable(id));
            unique.insert(id);
        }
    }
    QCOMPARE(unique.size(), agents * proposalsEach);

    Connection check(path);
    VERIFY_OK(check.opened);
    const auto pending = check.store->proposals();
    VERIFY_OK(pending);
    QCOMPARE(pending->size(), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(DISTINCT id) FROM proposals"), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(DISTINCT content_hash) FROM proposals"), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(*) FROM memories"), 0);

    // Each proposal carries the right author, and accepting them all gives as many distinct memories.
    QSet<QString> memoryIds;
    for (const Proposal &p : *pending) {
        const QString agent = p.sourceAgent.value_or(QString());
        QVERIFY2(p.fields.body->startsWith(QStringLiteral("Agent %1 noticed").arg(agent.mid(6))), qPrintable(*p.fields.body));
        const auto accepted = check.store->accept(p.id, theUser());
        VERIFY_OK(accepted);
        memoryIds.insert(accepted->memory.id);
    }
    QCOMPARE(memoryIds.size(), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(*) FROM memories"), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(*) FROM revisions"), agents * proposalsEach);
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals WHERE status = 'accepted'"), agents * proposalsEach);
}

void ConcurrencyTest::sameTextProposedAtOnceIsStoredOnce()
{
    TestEnv env;
    const QString path = env.databasePath();
    const int agents = 6;
    const int sharedTexts = 25;
    {
        Connection setup(path);
        VERIFY_OK(setup.opened);
    }

    Problems problems;
    std::atomic<bool> go{false};
    std::atomic<int> stored{0};
    std::atomic<int> duplicates{0};
    // winners[t] is the id of the proposal that got text t in; losers report the id they were told.
    std::vector<QString> winners(static_cast<size_t>(sharedTexts));
    std::vector<std::vector<QString>> told(static_cast<size_t>(agents), std::vector<QString>(static_cast<size_t>(sharedTexts)));
    QMutex winnersMutex;

    std::vector<std::thread> pool;
    for (int a = 0; a < agents; ++a) {
        pool.emplace_back([&, a] {
            Connection c(path);
            if (!c.opened.ok()) {
                problems.add(QStringLiteral("agent %1 open: %2").arg(a).arg(c.opened.message()));
                return;
            }
            const Actor actor = Actor::forAgent(QStringLiteral("agent-%1").arg(a));
            waitFor(go);
            for (int t = 0; t < sharedTexts; ++t) {
                // Every agent proposes the same thing, in a different case to exercise the hash.
                QString text = QStringLiteral("Everyone agrees on shared fact %1.").arg(t);
                if (a % 2)
                    text = text.toUpper();
                for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
                    const auto proposed = c.store->propose(addRequest(text, QStringLiteral("general")), actor);
                    if (proposed.ok()) {
                        ++stored;
                        const QMutexLocker lock(&winnersMutex);
                        if (!winners[static_cast<size_t>(t)].isEmpty())
                            problems.add(QStringLiteral("text %1 was stored twice").arg(t));
                        winners[static_cast<size_t>(t)] = proposed->id;
                        break;
                    }
                    if (proposed.outcome().isBusy())
                        continue;
                    if (proposed.rejectReason() == RejectReason::Duplicate) {
                        ++duplicates;
                        told[static_cast<size_t>(a)][static_cast<size_t>(t)] = proposed.relatedId();
                        break;
                    }
                    problems.add(QStringLiteral("agent %1 propose: %2").arg(a).arg(describe(proposed)));
                    return;
                }
            }
        });
    }
    startTogether(pool, go);
    QVERIFY2(problems.text().isEmpty(), qPrintable(problems.text()));

    // Exactly one proposal per text; everyone else was pointed at it.
    QCOMPARE(stored.load(), sharedTexts);
    QCOMPARE(duplicates.load(), sharedTexts * (agents - 1));
    for (int t = 0; t < sharedTexts; ++t) {
        const QString winner = winners[static_cast<size_t>(t)];
        QVERIFY(!winner.isEmpty());
        int pointedAtWinner = 0;
        for (int a = 0; a < agents; ++a) {
            const QString &id = told[static_cast<size_t>(a)][static_cast<size_t>(t)];
            if (!id.isEmpty()) {
                QCOMPARE(id, winner);
                ++pointedAtWinner;
            }
        }
        QCOMPARE(pointedAtWinner, agents - 1);
    }

    Connection check(path);
    VERIFY_OK(check.opened);
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals"), sharedTexts);
    QCOMPARE(count(check.db, "SELECT count(DISTINCT content_hash) FROM proposals"), sharedTexts);
}

void ConcurrencyTest::proposersEditorAndDeciderAtOnce()
{
    // Agents propose updates to one memory while the user edits it in one place and works through
    // the inbox in another. Whatever the interleaving, every proposal ends up accepted or in
    // conflict, and the memory's history accounts for exactly the changes that went through.
    TestEnv env;
    const QString path = env.databasePath();
    const int agents = 3;
    const int burstsEach = 12;
    const int burst = 2; // proposals made back to back, before either is decided
    const int userEdits = 25;
    const int totalProposals = agents * burstsEach * burst;

    QString id;
    {
        Connection setup(path);
        VERIFY_OK(setup.opened);
        const auto created = setup.store->create(draft(QStringLiteral("Shared note, as first written."), QStringLiteral("general")), theUser());
        VERIFY_OK(created);
        id = created->id;
    }

    Problems problems;
    std::atomic<bool> go{false};
    std::atomic<int> proposersLeft{agents};
    std::atomic<bool> failed{false}; // lets the other threads stop early instead of spinning
    std::atomic<int> proposed{0};
    std::atomic<int> staleWhenProposed{0};
    std::atomic<int> accepted{0};
    std::atomic<int> inConflict{0};
    std::atomic<int> edited{0};

    std::vector<std::thread> pool;
    for (int a = 0; a < agents; ++a) {
        pool.emplace_back([&, a] {
            Connection c(path);
            if (!c.opened.ok()) {
                problems.add(QStringLiteral("agent %1 open: %2").arg(a).arg(c.opened.message()));
                --proposersLeft;
                return;
            }
            const Actor actor = Actor::forAgent(QStringLiteral("agent-%1").arg(a));
            waitFor(go);
            for (int i = 0; i < burstsEach && !failed.load(); ++i) {
                // Two proposals against the revision the agent read. Only one change can ever be
                // applied to a given revision, so at most one proposal per burst is accepted: the
                // other is refused as stale when proposed, or ends in conflict when decided.
                const auto seen = c.store->get(id);
                if (!seen.ok()) {
                    problems.add(QStringLiteral("agent %1 read: %2").arg(a).arg(seen.message()));
                    failed.store(true);
                    break;
                }
                QStringList pendingIds;
                for (int j = 0; j < burst; ++j) {
                    ProposalRequest request;
                    request.action = ProposalAction::Update;
                    request.targetId = id;
                    request.targetRev = seen->rev;
                    request.fields.body =
                        QStringLiteral("Shared note, as agent %1 sees it at step %2.%3.").arg(a).arg(i).arg(j);
                    for (int attempt = 0; attempt < kMaxAttempts && !failed.load(); ++attempt) {
                        const auto result = c.store->propose(request, actor);
                        if (result.ok()) {
                            ++proposed;
                            pendingIds << result->id;
                            break;
                        }
                        if (result.outcome().isBusy())
                            continue;
                        if (result.outcome().isConflict()) {
                            ++staleWhenProposed; // the memory moved on since the agent read it
                            break;
                        }
                        problems.add(QStringLiteral("agent %1 propose: %2").arg(a).arg(describe(result)));
                        failed.store(true);
                        break;
                    }
                }
                // Wait until the user has decided both, so the next burst starts from a newer revision.
                for (const QString &proposalId : std::as_const(pendingIds)) {
                    for (int attempt = 0; attempt < kMaxAttempts && !failed.load(); ++attempt) {
                        const auto state = c.store->proposal(proposalId);
                        if (state.ok() && state->status != ProposalStatus::Pending)
                            break;
                        std::this_thread::yield();
                    }
                }
            }
            --proposersLeft;
        });
    }

    // The user editing the memory directly.
    pool.emplace_back([&] {
        Connection c(path);
        if (!c.opened.ok()) {
            problems.add(QStringLiteral("editor open: %1").arg(c.opened.message()));
            return;
        }
        waitFor(go);
        int done = 0;
        for (int attempt = 0; done < userEdits && attempt < kMaxAttempts && !failed.load(); ++attempt) {
            const auto current = c.store->get(id);
            if (!current.ok()) {
                problems.add(QStringLiteral("editor read: %1").arg(current.message()));
                failed.store(true);
                return;
            }
            MemoryFields patch;
            patch.body = QStringLiteral("Shared note, user edit %1.").arg(done);
            const auto updated = c.store->update(id, current->rev, patch, theUser());
            if (updated.ok()) {
                ++done;
                ++edited;
                std::this_thread::yield();
            } else if (!updated.outcome().isConflict() && !updated.outcome().isBusy()) {
                problems.add(QStringLiteral("editor update: %1").arg(describe(updated)));
                failed.store(true);
                return;
            }
        }
    });

    // The user deciding proposals, oldest first, until the agents are done and the inbox is empty.
    pool.emplace_back([&] {
        Connection c(path);
        if (!c.opened.ok()) {
            problems.add(QStringLiteral("decider open: %1").arg(c.opened.message()));
            failed.store(true);
            return;
        }
        waitFor(go);
        for (int round = 0; round < kMaxAttempts && !failed.load(); ++round) {
            const bool agentsFinished = proposersLeft.load() == 0;
            const auto pending = c.store->proposals();
            if (!pending.ok()) {
                problems.add(QStringLiteral("decider list: %1").arg(pending.message()));
                failed.store(true);
                return;
            }
            if (pending->isEmpty() && agentsFinished)
                return;
            for (const Proposal &p : *pending) {
                const auto result = c.store->accept(p.id, theUser());
                if (result.ok())
                    ++accepted;
                else if (result.outcome().isConflict())
                    ++inConflict;
                else if (!result.outcome().isBusy()) {
                    problems.add(QStringLiteral("decider accept: %1").arg(describe(result)));
                    failed.store(true);
                    return;
                }
            }
        }
        if (!failed.load())
            problems.add(QStringLiteral("decider never saw an empty inbox"));
        failed.store(true);
    });

    startTogether(pool, go);
    QVERIFY2(problems.text().isEmpty(), qPrintable(problems.text()));
    qInfo("%d proposals stored (%d refused as stale): %d accepted, %d in conflict; %d user edits", proposed.load(),
          staleWhenProposed.load(), accepted.load(), inConflict.load(), edited.load());

    QCOMPARE(proposed.load() + staleWhenProposed.load(), totalProposals);
    QCOMPARE(edited.load(), userEdits);
    // Every stored proposal was decided exactly once, one way or the other.
    QCOMPARE(accepted.load() + inConflict.load(), proposed.load());
    // Two changes were never applied to the same revision.
    QVERIFY2(accepted.load() <= agents * burstsEach, qPrintable(QString::number(accepted.load())));

    Connection check(path);
    VERIFY_OK(check.opened);
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals WHERE status = 'pending'"), 0);
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals WHERE status = 'accepted'"), accepted.load());
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals WHERE status = 'conflict'"), inConflict.load());
    QCOMPARE(count(check.db, "SELECT count(*) FROM proposals"), proposed.load());
    QCOMPARE(count(check.db, "SELECT count(*) FROM (SELECT target_rev FROM proposals WHERE status = 'accepted' "
                             "GROUP BY target_rev HAVING count(*) > 1)"), 0);

    // The memory changed once per accepted proposal and once per user edit, and no more.
    const auto final = check.store->get(id);
    VERIFY_OK(final);
    QCOMPARE(final->rev, 1 + userEdits + accepted.load());
    const auto history = check.store->history(id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), final->rev);
    int byAgents = 0;
    int byUser = 0;
    QSet<QString> bodies;
    for (int i = 0; i < history->size(); ++i) {
        const Revision &r = history->at(i);
        QCOMPARE(r.rev, i + 1);
        if (r.changedBy.startsWith(QStringLiteral("agent:")))
            ++byAgents;
        else if (r.changedBy == QStringLiteral("user"))
            ++byUser;
        bodies.insert(r.snapshot.body);
    }
    QCOMPARE(byAgents, accepted.load());
    QCOMPARE(byUser, 1 + userEdits);
    QCOMPARE(bodies.size(), int(history->size())); // every change is a distinct text: nothing applied twice

    // An accepted proposal was applied to exactly the revision it was made against.
    Statement st = check.db.prepare(
        "SELECT count(*) FROM proposals p WHERE p.status = 'accepted' AND NOT EXISTS ("
        "SELECT 1 FROM revisions r WHERE r.memory_id = p.target_id AND r.rev = p.target_rev + 1 "
        "AND instr(r.reason, p.id) > 0)");
    QVERIFY(st.next());
    QCOMPARE(st.intValue(0), 0);
    QCOMPARE(count(check.db, "SELECT count(*) FROM memories"), 1);
}

void ConcurrencyTest::staleRevisionIsCaughtAcrossConnections()
{
    // The same race as above, but with the interleaving written out step by step.
    TestEnv env;
    const QString path = env.databasePath();
    Connection window(path);
    Connection cli(path);
    VERIFY_OK(window.opened);
    VERIFY_OK(cli.opened);

    const auto created = window.store->create(draft(QStringLiteral("Starting point."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);

    // Both read revision 1.
    const auto seenByWindow = window.store->get(created->id);
    const auto seenByCli = cli.store->get(created->id);
    VERIFY_OK(seenByWindow);
    VERIFY_OK(seenByCli);
    QCOMPARE(seenByCli->rev, 1);

    // An agent proposes a change against revision 1 through the CLI's connection.
    ProposalRequest request;
    request.action = ProposalAction::Update;
    request.targetId = created->id;
    request.fields.body = QStringLiteral("The agent's version.");
    const auto proposed = cli.store->propose(request, claude());
    VERIFY_OK(proposed);

    // The window saves first.
    MemoryFields fromWindow;
    fromWindow.body = QStringLiteral("The window's version.");
    const auto saved = window.store->update(created->id, seenByWindow->rev, fromWindow, theUser());
    VERIFY_OK(saved);

    // The other connection's edit, based on what it read earlier, is refused, not merged or lost.
    MemoryFields fromCli;
    fromCli.body = QStringLiteral("The CLI's version.");
    const auto stale = cli.store->update(created->id, seenByCli->rev, fromCli, theUser());
    QCOMPARE(stale.code(), ResultCode::Conflict);
    QCOMPARE(stale.currentRev(), 2);
    QCOMPARE(cli.store->get(created->id)->body, QStringLiteral("The window's version."));

    // So is the agent's proposal, whichever connection accepts it.
    const auto accepted = window.store->accept(proposed->id, theUser());
    QCOMPARE(accepted.code(), ResultCode::Conflict);
    QCOMPARE(cli.store->proposal(proposed->id)->status, ProposalStatus::Conflict);

    // Reading again and retrying works.
    const auto retried = cli.store->update(created->id, stale.currentRev(), fromCli, theUser());
    VERIFY_OK(retried);
    QCOMPARE(window.store->get(created->id)->body, QStringLiteral("The CLI's version."));
    QCOMPARE(count(window.db, "SELECT count(*) FROM revisions"), 3);
}

void ConcurrencyTest::busyIsReportedAndNothingIsLost()
{
    // One connection holds the write lock; another with no patience at all tries to write. It must
    // be told Busy, change nothing, and succeed with the very same calls once the lock is gone.
    TestEnv env;
    const QString path = env.databasePath();
    Connection holder(path);
    VERIFY_OK(holder.opened);
    const auto created = holder.store->create(draft(QStringLiteral("Before the lock."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);

    Database::Options impatient;
    impatient.busyTimeoutMs = 0; // fail at once instead of waiting: no timing involved
    Database db;
    VERIFY_OK(db.open(path, impatient));
    Store store(db);

    VERIFY_OK(holder.db.begin());
    VERIFY_OK(holder.db.exec("INSERT INTO settings(key, value) VALUES ('held', 'yes')"));

    MemoryFields patch;
    patch.body = QStringLiteral("Changed while locked.");
    const ProposalRequest request = addRequest(QStringLiteral("Proposed while locked."), QStringLiteral("general"));

    const auto createBusy = store.create(draft(QStringLiteral("Created while locked."), QStringLiteral("general")), theUser());
    QCOMPARE(createBusy.code(), ResultCode::Busy);
    QVERIFY(!createBusy.message().isEmpty());
    QCOMPARE(store.update(created->id, 1, patch, theUser()).code(), ResultCode::Busy);
    QCOMPARE(store.archive(created->id, 1, theUser()).code(), ResultCode::Busy);
    QCOMPARE(store.supersede(created->id, 1, patch, theUser()).code(), ResultCode::Busy);
    QCOMPARE(store.propose(request, claude()).code(), ResultCode::Busy);
    QCOMPARE(store.setSetting(QStringLiteral("k"), QStringLiteral("v")).code(), ResultCode::Busy);
    QVERIFY(!db.inTransaction());

    // Readers are not blocked by the writer, and see only what is committed.
    const auto seen = store.get(created->id);
    VERIFY_OK(seen);
    QCOMPARE(seen->toJson(), created->toJson());
    QCOMPARE(count(db, "SELECT count(*) FROM memories"), 1);
    QCOMPARE(count(db, "SELECT count(*) FROM proposals"), 0);
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 0);

    VERIFY_OK(holder.db.commit());

    // Nothing was half-done, so the same calls now go through from the same starting point.
    const auto updated = store.update(created->id, 1, patch, theUser());
    VERIFY_OK(updated);
    QCOMPARE(updated->rev, 2);
    VERIFY_OK(store.propose(request, claude()));
    VERIFY_OK(store.create(draft(QStringLiteral("Created while locked."), QStringLiteral("general")), theUser()));
    QCOMPARE(count(db, "SELECT count(*) FROM memories"), 2);
    QCOMPARE(count(db, "SELECT count(*) FROM revisions"), 3);
    QCOMPARE(count(db, "SELECT count(*) FROM proposals"), 1);
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 1);
}

QTEST_GUILESS_MAIN(ConcurrencyTest)
#include "tst_concurrency.moc"

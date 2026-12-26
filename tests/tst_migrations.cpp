// Opening, creating and migrating the database, and the read-only mode.
#include "testsupport.h"

#include "migrations_p.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <sqlite3.h>

#include <atomic>
#include <thread>
#include <vector>

using namespace brain;

namespace {

QByteArray fileHash(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QByteArray();
    return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
}

QStringList names(Database &db, const char *type)
{
    QStringList out;
    Statement st = db.prepare("SELECT name FROM sqlite_master WHERE type = ?1 ORDER BY name");
    st.bind(1, QString::fromLatin1(type));
    while (st.next())
        out << st.text(0);
    return out;
}

QString pragmaText(Database &db, const char *sql)
{
    Statement st = db.prepare(sql);
    return st.next() ? st.text(0) : QStringLiteral("<no row>");
}

int count(Database &db, const char *sql)
{
    Statement st = db.prepare(sql);
    return st.next() ? st.intValue(0) : -1;
}

// A raw SQLite file that Brain did not create.
void makeForeignDatabase(const QString &path, const char *sql)
{
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open(path.toUtf8().constData(), &raw), SQLITE_OK);
    QCOMPARE(sqlite3_exec(raw, sql, nullptr, nullptr, nullptr), SQLITE_OK);
    QCOMPARE(sqlite3_close(raw), SQLITE_OK);
}

} // namespace

class MigrationsTest : public QObject
{
    Q_OBJECT

private slots:
    void upgradeEverySchemaWithExistingMemory()
    {
        const auto &all = detail::migrations();
        for (size_t n = 1; n < all.size(); ++n) {
            TestEnv env;
            VERIFY_OK(env.paths().ensureDataDir());
            sqlite3 *raw = nullptr;
            QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);
            VERIFY_OK(detail::applyMigrations(raw, std::vector<detail::Migration>(all.begin(), all.begin() + n)));
            QCOMPARE(sqlite3_exec(raw, R"sql(
                INSERT INTO memories(id,rev,title,body,kind,area,sensitivity,status,origin,provenance,
                                     content_hash,created_at,updated_at)
                VALUES('m_12345678',2,'Archive','Lighthouse','fact','general','private','active','user',
                       'user-confirmed','fixture','2026-12-18T14:03:22Z','2026-12-18T14:03:22Z');
            )sql", nullptr, nullptr, nullptr), SQLITE_OK);
            QCOMPARE(sqlite3_close(raw), SQLITE_OK);
            for (int pass = 0; pass < 2; ++pass) {
                Database db;
                VERIFY_OK(db.open(env.databasePath()));
                QCOMPARE(count(db, "PRAGMA user_version"), all.back().version);
                QCOMPARE(count(db, "SELECT count(*) FROM memories WHERE rev=2 AND sensitivity='private' "
                                   "AND id='m_12345678' AND body='Lighthouse'"), 1);
                QCOMPARE(count(db, "SELECT count(*) FROM memories_fts WHERE memories_fts MATCH 'lighthouse'"), 1);
                VERIFY_OK(db.integrityCheck());
            }
        }
    }
    void upgradeCodexLearning()
    {
        TestEnv env;
        VERIFY_OK(env.paths().ensureDataDir());
        sqlite3 *raw = nullptr;
        QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);
        const auto &m = detail::migrations();
        const std::vector<detail::Migration> old = {m.at(0),m.at(1)};
        VERIFY_OK(detail::applyMigrations(raw, old));
        QCOMPARE(sqlite3_exec(raw, R"sql(
            INSERT INTO learning_turns VALUES(42,'session','turn','project','question','answer',123);
            INSERT INTO learning_runs(id,started,resets,before_pct,charge,state) VALUES(9,100,600,5,1,'Completed');
            INSERT INTO settings VALUES('usage/9','{"input_tokens":100,"output_tokens":7}');
        )sql", nullptr, nullptr, nullptr), SQLITE_OK);
        QCOMPARE(sqlite3_close(raw), SQLITE_OK);
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        QCOMPARE(count(db,"SELECT count(*) FROM learning_turns WHERE provider='codex' AND id=42 AND answer='answer'"),1);
        QCOMPARE(count(db,"SELECT tokens FROM learning_runs WHERE provider='codex' AND id=9"),107);
    }
    void upgradeProviderLearning()
    {
        TestEnv env;
        VERIFY_OK(env.paths().ensureDataDir());
        sqlite3 *raw = nullptr;
        QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);
        const auto &m = detail::migrations();
        VERIFY_OK(detail::applyMigrations(raw, {m[0], m[1], m[2]}));
        QCOMPARE(sqlite3_exec(raw, R"sql(
            INSERT INTO learning_turns VALUES(1,'s','t','p','one','answer',10,'codex');
            INSERT INTO learning_turns VALUES(2,'s','t','p','two','reply',11,'claude');
            INSERT INTO learning_runs(id,started,resets,before_pct,charge,state,provider,tokens)
                VALUES(17,100,600,-1,0,'Completed','claude',231);
        )sql", nullptr, nullptr, nullptr), SQLITE_OK);
        sqlite3_close(raw);
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        QCOMPARE(count(db, "SELECT tokens FROM learning_runs WHERE id=17 AND provider='claude'"), 231);
        // Everything queued before agent-run threads counted came from the user.
        QCOMPARE(count(db, "SELECT count(*) FROM learning_turns WHERE source='user'"), 2);
        VERIFY_OK(db.exec("INSERT INTO learning_turns VALUES(3,'s','t','p','three','answer',12,'future','agent')"));
        QCOMPARE(count(db, "SELECT count(*) FROM learning_turns WHERE session='s' AND turn='t'"), 3);
        QVERIFY(!db.exec("INSERT INTO learning_turns VALUES(4,'s','t','p','x','answer',12,'claude','user')"));
    }
    void freshDatabaseHasTheWholeSchema();
    void freshDatabaseUsesWalAndForeignKeys();
    void freshDatabaseIsPrivate();
    void freshDatabaseGetsTheHomeScopeRuleOnce();
    void keywordIndexFollowsTheMemoriesTable();
    void closedSetsAreEnforcedBySchema();
    void reopenKeepsDataAndVersion();
    void newerVersionIsRefusedAndUntouched();
    void foreignDatabaseIsRefusedAndUntouched();
    void notADatabaseIsRefused();
    void readOnlyOpenOfAMissingFileCreatesNothing();
    void readOnlyOpenOfAnOlderSchemaFails();
    void readOnlyOpenReadsButNeverWrites();
    void readOnlyOpenWorksWithNoWriterAround();
    void failedMigrationLeavesThePreviousVersion();
    void migrationsApplyInOrderAndOnlyOnce();
    void concurrentFirstOpenMigratesOnce();
    void statementWrapperBasics();
    void transactionRollsBackUnlessCommitted();
    void upgradeKeepsExistingSuggestionsOutOfNotifications();
    void upgradeKeepsFindings();
};

void MigrationsTest::freshDatabaseHasTheWholeSchema()
{
    TestEnv env;
    Database db;
    VERIFY_OK(db.open(env.databasePath()));
    QVERIFY(db.isOpen());
    QVERIFY(!db.isReadOnly());

    const auto version = db.schemaVersion();
    VERIFY_OK(version);
    QCOMPARE(*version, 11);
    QCOMPARE(Database::latestSchemaVersion(), 11);
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 0);

    const QStringList tables = names(db, "table");
    for (const char *table : {"memories", "revisions", "proposals", "embeddings", "scope_rules", "import_batches",
                              "settings", "memories_fts", "documents", "document_text", "recall_counts",
                              "recall_days", "note_checks", "similar_advice"}) {
        QVERIFY2(tables.contains(QLatin1String(table)), table);
    }

    const QStringList indexes = names(db, "index");
    for (const char *index : {"memories_status_area", "memories_content_hash", "memories_source_hash",
                              "proposals_status_created", "proposals_source_hash"}) {
        QVERIFY2(indexes.contains(QLatin1String(index)), index);
    }
    QCOMPARE(names(db, "trigger"),
             QStringList({QStringLiteral("document_remove"), QStringLiteral("memories_fts_delete"), QStringLiteral("memories_fts_insert"),
                          QStringLiteral("memories_fts_update")}));

    // Every column the spec lists, in order.
    QStringList columns;
    Statement st = db.prepare("SELECT name FROM pragma_table_info('memories') ORDER BY cid");
    while (st.next())
        columns << st.text(0);
    QCOMPARE(columns.join(QLatin1Char(',')),
             QStringLiteral("id,rev,title,body,kind,area,sensitivity,status,origin,provenance,source_agent,"
                            "source_session,source_ref,source_hash,import_batch_id,content_hash,keywords,"
                            "valid_from,valid_until,last_confirmed_at,created_at,updated_at,supersedes_id"));

    columns.clear();
    Statement proposals = db.prepare("SELECT name FROM pragma_table_info('proposals') ORDER BY cid");
    while (proposals.next())
        columns << proposals.text(0);
    QCOMPARE(columns.join(QLatin1Char(',')),
             QStringLiteral("id,action,target_id,target_rev,payload,content_hash,origin,source_agent,"
                            "source_session,source_ref,source_hash,import_batch_id,flags,status,"
                            "result_memory_id,created_at,decided_at,decided_reason"));

    QCOMPARE(count(db, "PRAGMA application_id"), detail::kApplicationId);
    QCOMPARE(pragmaText(db, "PRAGMA integrity_check"), QStringLiteral("ok"));
}

void MigrationsTest::freshDatabaseUsesWalAndForeignKeys()
{
    TestEnv env;
    Database db;
    Database::Options options;
    options.busyTimeoutMs = 1234;
    VERIFY_OK(db.open(env.databasePath(), options));

    QCOMPARE(pragmaText(db, "PRAGMA journal_mode"), QStringLiteral("wal"));
    QCOMPARE(count(db, "PRAGMA foreign_keys"), 1);
    QCOMPARE(count(db, "PRAGMA synchronous"), 1); // NORMAL
    QCOMPARE(count(db, "PRAGMA busy_timeout"), 1234);
    QCOMPARE(db.busyTimeoutMs(), 1234);

    // The default is 3000 ms.
    QCOMPARE(Database::Options().busyTimeoutMs, 3000);

    // Foreign keys are really enforced.
    const Outcome orphan = db.exec("INSERT INTO revisions(memory_id, rev, snapshot, changed_by, at) "
                                   "VALUES ('m_missing1', 1, '{}', 'user', '2026-12-18T14:03:22Z')");
    QVERIFY(!orphan.ok());
    QVERIFY2(orphan.message().contains(QStringLiteral("FOREIGN KEY"), Qt::CaseInsensitive),
             qPrintable(orphan.message()));

    // Double-quoted strings are not accepted as string literals (SQLITE_DQS=0).
    QVERIFY(!db.exec("INSERT INTO settings(key, value) VALUES (\"k\", \"v\")").ok());
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 0);
}

void MigrationsTest::freshDatabaseIsPrivate()
{
    TestEnv env;
    QVERIFY(!QFileInfo::exists(env.paths().dataDir()));
    Database db;
    VERIFY_OK(db.open(env.databasePath()));

    const QFile::Permissions groupAndOther = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
                                             | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
    const QFileInfo dir(env.paths().dataDir());
    QVERIFY(dir.isDir());
    QCOMPARE(dir.permissions() & groupAndOther, QFile::Permissions());
    QVERIFY(dir.permissions() & QFile::ExeOwner);

    const QFileInfo file(env.databasePath());
    QVERIFY(file.isFile());
    QCOMPARE(file.permissions() & groupAndOther, QFile::Permissions());
}

void MigrationsTest::freshDatabaseGetsTheHomeScopeRuleOnce()
{
    TestEnv env;
    {
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        Statement st = db.prepare("SELECT pattern, areas_allowed, areas_denied, allow_private, priority FROM scope_rules");
        QVERIFY(st.next());
        QCOMPARE(st.text(0), QStringLiteral("~"));
        QCOMPARE(st.text(1), QStringLiteral("*"));
        QVERIFY(st.isNull(2));
        QCOMPARE(st.intValue(3), 1);
        QCOMPARE(st.intValue(4), 0);
        QVERIFY(!st.next());

        // The user removes it; it must not come back on the next open.
        VERIFY_OK(db.exec("DELETE FROM scope_rules"));
    }
    Database again;
    VERIFY_OK(again.open(env.databasePath()));
    QCOMPARE(count(again, "SELECT count(*) FROM scope_rules"), 0);
}

void MigrationsTest::keywordIndexFollowsTheMemoriesTable()
{
    TestStore t;
    VERIFY_OK(t.opened);
    const auto match = [&t](const char *term) {
        Statement st = t.db.prepare("SELECT count(*) FROM memories_fts WHERE memories_fts MATCH ?1");
        st.bind(1, QString::fromUtf8(term));
        return st.next() ? st.intValue(0) : -1;
    };

    MemoryFields fields = draft(QStringLiteral("La póliza del coche vence en marzo."), QStringLiteral("money/car"));
    fields.title = QStringLiteral("Seguro del coche");
    fields.keywords = QStringLiteral("mapfre, renovación");
    const auto created = t.store->create(fields, theUser());
    VERIFY_OK(created);

    QCOMPARE(match("\"marzo\""), 1);
    QCOMPARE(match("\"seguro\""), 1);  // title
    QCOMPARE(match("\"mapfre\""), 1);  // keywords
    QCOMPARE(match("\"poliza\""), 1);  // diacritics are removed on both sides
    QCOMPARE(match("\"renovacion\""), 1);
    QCOMPARE(match("\"abril\""), 0);

    MemoryFields patch;
    patch.body = QStringLiteral("La póliza del coche vence en abril.");
    const auto updated = t.store->update(created->id, 1, patch, theUser());
    VERIFY_OK(updated);
    QCOMPARE(match("\"marzo\""), 0);
    QCOMPARE(match("\"abril\""), 1);

    // A status change keeps the row searchable at this level; filtering by status is the search's job.
    VERIFY_OK(t.store->archive(created->id, 2, theUser()));
    QCOMPARE(match("\"abril\""), 1);

    // Break the index on purpose, then rebuild it.
    VERIFY_OK(t.db.exec("INSERT INTO memories_fts(memories_fts) VALUES ('delete-all')"));
    QCOMPARE(match("\"abril\""), 0);
    VERIFY_OK(t.store->rebuildSearchIndex());
    QCOMPARE(match("\"abril\""), 1);
    VERIFY_OK(t.db.exec("INSERT INTO memories_fts(memories_fts, rank) VALUES ('integrity-check', 1)"));
}

void MigrationsTest::closedSetsAreEnforcedBySchema()
{
    TestEnv env;
    Database db;
    VERIFY_OK(db.open(env.databasePath()));

    const char *insert =
        "INSERT INTO memories(id, rev, title, body, kind, area, sensitivity, status, origin, provenance, "
        "content_hash, created_at, updated_at) VALUES (?1, 1, 't', 'b', 'fact', 'general', ?2, ?3, 'user', "
        "'user-confirmed', 'h', '2026-12-18T14:03:22Z', '2026-12-18T14:03:22Z')";

    Statement good = db.prepare(insert);
    good.bind(1, QStringLiteral("m_aaaaaaaa")).bind(2, QStringLiteral("normal")).bind(3, QStringLiteral("active"));
    QVERIFY(good.run());

    Statement badSensitivity = db.prepare(insert);
    badSensitivity.bind(1, QStringLiteral("m_bbbbbbbb")).bind(2, QStringLiteral("public")).bind(3, QStringLiteral("active"));
    QVERIFY(!badSensitivity.run());
    QVERIFY(badSensitivity.failed());

    // The plan's old `inbox` status does not exist: inbox items are proposals.
    Statement badStatus = db.prepare(insert);
    badStatus.bind(1, QStringLiteral("m_cccccccc")).bind(2, QStringLiteral("normal")).bind(3, QStringLiteral("inbox"));
    QVERIFY(!badStatus.run());

    // Same id twice.
    Statement duplicate = db.prepare(insert);
    duplicate.bind(1, QStringLiteral("m_aaaaaaaa")).bind(2, QStringLiteral("normal")).bind(3, QStringLiteral("active"));
    QVERIFY(!duplicate.run());

    QCOMPARE(count(db, "SELECT count(*) FROM memories"), 1);
}

void MigrationsTest::reopenKeepsDataAndVersion()
{
    TestEnv env;
    QString id;
    {
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        Store store(db);
        const auto created = store.create(draft(QStringLiteral("Reopen keeps this."), QStringLiteral("general")), theUser());
        VERIFY_OK(created);
        id = created->id;
        VERIFY_OK(store.setSetting(QStringLiteral("answer"), QStringLiteral("42")));
    }
    for (int i = 0; i < 3; ++i) {
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        const auto version = db.schemaVersion();
        VERIFY_OK(version);
        QCOMPARE(*version, Database::latestSchemaVersion());
        Store store(db);
        const auto loaded = store.get(id);
        VERIFY_OK(loaded);
        QCOMPARE(loaded->body, QStringLiteral("Reopen keeps this."));
        QCOMPARE(count(db, "SELECT count(*) FROM memories"), 1);
        QCOMPARE(count(db, "SELECT count(*) FROM revisions"), 1);
        QCOMPARE(count(db, "SELECT count(*) FROM scope_rules"), 1);
        const auto answer = store.setting(QStringLiteral("answer"));
        VERIFY_OK(answer);
        QCOMPARE(*answer, QStringLiteral("42"));
    }
}

void MigrationsTest::newerVersionIsRefusedAndUntouched()
{
    TestEnv env;
    {
        Database db;
        VERIFY_OK(db.open(env.databasePath()));
        Store store(db);
        VERIFY_OK(store.create(draft(QStringLiteral("From the future."), QStringLiteral("general")), theUser()));
        VERIFY_OK(db.exec("PRAGMA user_version = 99"));
    }
    const QByteArray before = fileHash(env.databasePath());
    QVERIFY(!before.isEmpty());

    Database db;
    const Outcome readWrite = db.open(env.databasePath());
    QVERIFY(!readWrite.ok());
    QCOMPARE(readWrite.code(), ResultCode::Error);
    QVERIFY2(readWrite.message().contains(QStringLiteral("99")), qPrintable(readWrite.message()));
    QVERIFY2(readWrite.message().contains(QStringLiteral("newer")), qPrintable(readWrite.message()));
    QVERIFY(!db.isOpen());
    QCOMPARE(fileHash(env.databasePath()), before);

    Database::Options readOnlyOptions;
    readOnlyOptions.mode = Database::Mode::ReadOnly;
    const Outcome readOnly = db.open(env.databasePath(), readOnlyOptions);
    QVERIFY(!readOnly.ok());
    QVERIFY2(readOnly.message().contains(QStringLiteral("newer")), qPrintable(readOnly.message()));
    QVERIFY(!db.isOpen());
    QCOMPARE(fileHash(env.databasePath()), before);

    // Still exactly what it was: version 99, one memory.
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open_v2(env.databasePath().toUtf8().constData(), &raw, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
    sqlite3_stmt *stmt = nullptr;
    QCOMPARE(sqlite3_prepare_v2(raw, "PRAGMA user_version", -1, &stmt, nullptr), SQLITE_OK);
    QCOMPARE(sqlite3_step(stmt), SQLITE_ROW);
    QCOMPARE(sqlite3_column_int(stmt, 0), 99);
    sqlite3_finalize(stmt);
    sqlite3_close(raw);
}

void MigrationsTest::foreignDatabaseIsRefusedAndUntouched()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());

    // Some other application's database with no version set.
    const QString other = env.paths().dataDir() + QStringLiteral("/other.db");
    makeForeignDatabase(other, "CREATE TABLE notes(id INTEGER PRIMARY KEY, text TEXT); INSERT INTO notes(text) VALUES ('x');");
    if (QTest::currentTestFailed())
        return;
    QByteArray before = fileHash(other);

    Database db;
    Outcome opened = db.open(other);
    QVERIFY(!opened.ok());
    QVERIFY2(opened.message().contains(QStringLiteral("not a Brain database")), qPrintable(opened.message()));
    QVERIFY(!db.isOpen());
    QCOMPARE(fileHash(other), before);

    // A database that has a version in our range but is not ours.
    const QString versioned = env.paths().dataDir() + QStringLiteral("/versioned.db");
    makeForeignDatabase(versioned, "CREATE TABLE notes(id INTEGER PRIMARY KEY); PRAGMA user_version = 1;");
    if (QTest::currentTestFailed())
        return;
    before = fileHash(versioned);
    opened = db.open(versioned);
    QVERIFY(!opened.ok());
    QVERIFY2(opened.message().contains(QStringLiteral("not a Brain database")), qPrintable(opened.message()));
    QCOMPARE(fileHash(versioned), before);

    Database::Options readOnly;
    readOnly.mode = Database::Mode::ReadOnly;
    opened = db.open(versioned, readOnly);
    QVERIFY(!opened.ok());
    QCOMPARE(fileHash(versioned), before);
}

void MigrationsTest::notADatabaseIsRefused()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    const QString path = env.paths().dataDir() + QStringLiteral("/notes.txt");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(4096, 'x'));
    file.close();
    const QByteArray before = fileHash(path);

    Database db;
    const Outcome opened = db.open(path);
    QVERIFY(!opened.ok());
    QVERIFY(!db.isOpen());
    QCOMPARE(fileHash(path), before);
}

void MigrationsTest::readOnlyOpenOfAMissingFileCreatesNothing()
{
    TestEnv env;
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;

    Database db;
    const Outcome opened = db.open(env.databasePath(), options);
    QVERIFY(!opened.ok());
    QCOMPARE(opened.code(), ResultCode::NotFound);
    QVERIFY2(opened.message().contains(env.databasePath()), qPrintable(opened.message()));
    QVERIFY(!db.isOpen());

    // Neither the file nor its folder.
    QVERIFY(!QFileInfo::exists(env.databasePath()));
    QVERIFY(!QFileInfo::exists(env.paths().dataDir()));

    // Same when the folder exists and only the file is missing.
    VERIFY_OK(env.paths().ensureDataDir());
    QVERIFY(!db.open(env.databasePath(), options).ok());
    QVERIFY(QDir(env.paths().dataDir()).isEmpty());
}

void MigrationsTest::readOnlyOpenOfAnOlderSchemaFails()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    // An empty file is a valid SQLite database at schema version 0.
    QFile file(env.databasePath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    Database db;
    const Outcome opened = db.open(env.databasePath(), options);
    QVERIFY(!opened.ok());
    QCOMPARE(opened.code(), ResultCode::Error);
    QVERIFY2(opened.message().contains(QStringLiteral("older")), qPrintable(opened.message()));
    QVERIFY(!db.isOpen());

    // It was not migrated behind our back.
    QCOMPARE(QFileInfo(env.databasePath()).size(), 0);
    QCOMPARE(QDir(env.paths().dataDir()).entryList(QDir::Files).size(), 1);
}

void MigrationsTest::readOnlyOpenReadsButNeverWrites()
{
    TestEnv env;
    QString id;
    Database writer;
    VERIFY_OK(writer.open(env.databasePath()));
    Store writerStore(writer);
    {
        const auto created = writerStore.create(draft(QStringLiteral("Visible to readers."), QStringLiteral("general")), theUser());
        VERIFY_OK(created);
        id = created->id;
    }

    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    Database reader;
    VERIFY_OK(reader.open(env.databasePath(), options));
    QVERIFY(reader.isReadOnly());

    Store readerStore(reader);
    const auto loaded = readerStore.get(id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->body, QStringLiteral("Visible to readers."));
    VERIFY_OK(readerStore.list());
    VERIFY_OK(readerStore.history(id));
    VERIFY_OK(readerStore.proposals());

    // Every write path fails and says why.
    const auto created = readerStore.create(draft(QStringLiteral("No."), QStringLiteral("general")), theUser());
    QCOMPARE(created.code(), ResultCode::Error);
    QVERIFY2(created.message().contains(QStringLiteral("read-only")), qPrintable(created.message()));
    QCOMPARE(readerStore.propose(addRequest(QStringLiteral("No."), QStringLiteral("general")), claude()).code(),
             ResultCode::Error);
    QCOMPARE(readerStore.archive(id, 1, theUser()).code(), ResultCode::Error);
    QCOMPARE(readerStore.setSetting(QStringLiteral("k"), QStringLiteral("v")).code(), ResultCode::Error);
    QCOMPARE(readerStore.rebuildSearchIndex().code(), ResultCode::Error);
    QVERIFY(!reader.exec("INSERT INTO settings(key, value) VALUES ('k', 'v')").ok());
    QVERIFY(!reader.exec("DELETE FROM memories").ok());
    QVERIFY(!reader.begin(Database::TransactionMode::Immediate).ok());

    // A reader sees what the writer commits afterwards.
    VERIFY_OK(writerStore.create(draft(QStringLiteral("Written later."), QStringLiteral("general")), theUser()));
    const auto all = readerStore.list();
    VERIFY_OK(all);
    QCOMPARE(all->size(), 2);
    QCOMPARE(count(writer, "SELECT count(*) FROM settings"), 0);
}

void MigrationsTest::readOnlyOpenWorksWithNoWriterAround()
{
    // The hook case: nothing else has the database open, so there is no -wal or -shm file yet.
    // SQLite creates those two side files itself; the database file must stay byte for byte the same.
    TestEnv env;
    QString id;
    {
        Database writer;
        VERIFY_OK(writer.open(env.databasePath()));
        Store store(writer);
        const auto created = store.create(draft(QStringLiteral("Written, then everyone left."), QStringLiteral("general")), theUser());
        VERIFY_OK(created);
        id = created->id;
    }
    const QByteArray before = fileHash(env.databasePath());

    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    options.busyTimeoutMs = 50;
    {
        Database reader;
        VERIFY_OK(reader.open(env.databasePath(), options));
        const auto version = reader.schemaVersion();
        VERIFY_OK(version);
        QCOMPARE(*version, Database::latestSchemaVersion());
        Store store(reader);
        const auto loaded = store.get(id);
        VERIFY_OK(loaded);
        QCOMPARE(loaded->body, QStringLiteral("Written, then everyone left."));

        // Two readers at once are fine.
        Database second;
        VERIFY_OK(second.open(env.databasePath(), options));
        QCOMPARE(count(second, "SELECT count(*) FROM memories"), 1);
    }
    QCOMPARE(fileHash(env.databasePath()), before);

    // Whatever was left next to it is only SQLite's own bookkeeping.
    QStringList files = QDir(env.paths().dataDir()).entryList(QDir::Files);
    files.removeAll(QStringLiteral("brain.db"));
    files.removeAll(QStringLiteral("brain.db-wal"));
    files.removeAll(QStringLiteral("brain.db-shm"));
    QVERIFY2(files.isEmpty(), qPrintable(files.join(QLatin1Char(' '))));
    QCOMPARE(QFileInfo(env.databasePath() + QStringLiteral("-wal")).size(), 0);
}

void MigrationsTest::failedMigrationLeavesThePreviousVersion()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);

    const std::vector<detail::Migration> broken = {
        {1, "CREATE TABLE one(x INTEGER); INSERT INTO one VALUES (1);"},
        {2, "CREATE TABLE two(x INTEGER); INSERT INTO two VALUES (2); INSERT INTO missing_table VALUES (3);"},
        {3, "CREATE TABLE three(x INTEGER);"},
    };
    const Outcome result = detail::applyMigrations(raw, broken);
    QVERIFY(!result.ok());
    QVERIFY2(result.message().contains(QStringLiteral("version 2")), qPrintable(result.message()));

    const auto scalar = [raw](const char *sql) {
        sqlite3_stmt *stmt = nullptr;
        int value = -1;
        if (sqlite3_prepare_v2(raw, sql, -1, &stmt, nullptr) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW)
            value = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
        return value;
    };
    // Migration 1 stayed, migration 2 left no trace, migration 3 never ran.
    QCOMPARE(scalar("PRAGMA user_version"), 1);
    QCOMPARE(scalar("SELECT count(*) FROM one"), 1);
    QCOMPARE(scalar("SELECT count(*) FROM sqlite_master WHERE name IN ('two', 'three')"), 0);
    QCOMPARE(sqlite3_get_autocommit(raw), 1);
    sqlite3_close(raw);
}

void MigrationsTest::migrationsApplyInOrderAndOnlyOnce()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);

    const std::vector<detail::Migration> first = {
        {1, "CREATE TABLE log(step INTEGER); INSERT INTO log VALUES (1);"},
    };
    std::vector<detail::Migration> second = first;
    second.push_back({2, "INSERT INTO log VALUES (2);"});
    second.push_back({3, "INSERT INTO log VALUES (3);"});

    VERIFY_OK(detail::applyMigrations(raw, first));
    VERIFY_OK(detail::applyMigrations(raw, second));
    VERIFY_OK(detail::applyMigrations(raw, second)); // nothing left to do

    sqlite3_stmt *stmt = nullptr;
    QCOMPARE(sqlite3_prepare_v2(raw, "SELECT group_concat(step) FROM (SELECT step FROM log ORDER BY rowid)", -1, &stmt, nullptr),
             SQLITE_OK);
    QCOMPARE(sqlite3_step(stmt), SQLITE_ROW);
    QCOMPARE(QByteArray(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0))), QByteArray("1,2,3"));
    sqlite3_finalize(stmt);
    sqlite3_close(raw);

    // The real list starts at 1 and has no gaps.
    int expected = 1;
    for (const detail::Migration &m : detail::migrations())
        QCOMPARE(m.version, expected++);
}

void MigrationsTest::concurrentFirstOpenMigratesOnce()
{
    // Several connections race to create the same database. Whoever loses the race must wait and
    // then find it already migrated. No sleeps: the busy timeout is generous instead.
    for (int round = 0; round < 5; ++round) {
        TestEnv env;
        const QString path = env.databasePath();
        const int threads = 6;
        std::atomic<int> failures{0};
        std::atomic<bool> go{false};
        std::vector<QString> messages(threads);
        std::vector<std::thread> pool;
        for (int i = 0; i < threads; ++i) {
            pool.emplace_back([&, i] {
                while (!go.load())
                    std::this_thread::yield();
                Database db;
                Database::Options options;
                options.busyTimeoutMs = 120000;
                const Outcome opened = db.open(path, options);
                if (!opened.ok()) {
                    messages[size_t(i)] = opened.message();
                    ++failures;
                    return;
                }
                Store store(db);
                const auto created = store.create(
                    draft(QStringLiteral("Written by connection %1.").arg(i), QStringLiteral("general")), theUser());
                if (!created.ok()) {
                    messages[size_t(i)] = created.message();
                    ++failures;
                }
            });
        }
        go.store(true);
        for (std::thread &thread : pool)
            thread.join();

        for (const QString &message : messages)
            QVERIFY2(message.isEmpty(), qPrintable(message));
        QCOMPARE(failures.load(), 0);

        Database db;
        VERIFY_OK(db.open(path));
        QCOMPARE(count(db, "PRAGMA user_version"), Database::latestSchemaVersion());
        QCOMPARE(count(db, "SELECT count(*) FROM scope_rules"), 1);
        QCOMPARE(count(db, "SELECT count(*) FROM memories"), threads);
        QCOMPARE(pragmaText(db, "PRAGMA integrity_check"), QStringLiteral("ok"));
    }
}

void MigrationsTest::statementWrapperBasics()
{
    TestEnv env;
    Database db;
    VERIFY_OK(db.open(env.databasePath()));

    // Text with quotes, SQL and non-ASCII goes in and comes out unchanged, because it is bound.
    const QString nasty = QStringLiteral("x'); DROP TABLE settings; -- \"ñ\" 日本");
    Statement insert = db.prepare("INSERT INTO settings(key, value) VALUES (?1, ?2)");
    QVERIFY(insert.isValid());
    insert.bind(1, QStringLiteral("nasty")).bind(2, nasty);
    QVERIFY(insert.run());
    QCOMPARE(db.changes(), qint64(1));
    // A finished statement does not run again by accident.
    QVERIFY(!insert.next());
    QVERIFY(!insert.failed());
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 1);

    // After reset it can be reused with new values.
    insert.reset();
    insert.bind(1, QStringLiteral("empty")).bind(2, QString());
    QVERIFY(insert.run());

    Statement select = db.prepare("SELECT value, length(value), value IS NULL FROM settings WHERE key = ?1");
    select.bind(1, QStringLiteral("nasty"));
    QVERIFY(select.next());
    QCOMPARE(select.text(0), nasty);
    QCOMPARE(select.columnCount(), 3);
    QVERIFY(!select.next());

    // A null QString is stored as the empty string, never as NULL.
    select.reset();
    select.bind(1, QStringLiteral("empty"));
    QVERIFY(select.next());
    QCOMPARE(select.text(0), QString());
    QCOMPARE(select.intValue(2), 0);
    QVERIFY(select.optText(0).has_value());

    // NULLs, integers, doubles and blobs.
    Statement values = db.prepare("SELECT ?1, ?2, ?3, ?4, ?5, ?6");
    values.bindNull(1)
        .bind(2, qint64(1) << 40)
        .bind(3, 2.5)
        .bindBlob(4, QByteArray("\x00\x01\x02", 3))
        .bindNullable(5, std::optional<QString>())
        .bindNullable(6, std::optional<int>(7));
    QVERIFY(values.next());
    QVERIFY(values.isNull(0));
    QVERIFY(!values.optText(0).has_value());
    QCOMPARE(values.int64Value(1), qint64(1) << 40);
    QCOMPARE(values.doubleValue(2), 2.5);
    QCOMPARE(values.blob(3), QByteArray("\x00\x01\x02", 3));
    QVERIFY(values.isNull(4));
    QCOMPARE(values.optInt(5), std::optional<int>(7));

    // Bad SQL gives a statement that is safe to use and reports the error.
    Statement bad = db.prepare("SELECT x FROM nowhere_table");
    QVERIFY(!bad.isValid());
    bad.bind(1, QStringLiteral("ignored"));
    QVERIFY(!bad.next());
    QVERIFY(!bad.run());
    QVERIFY(bad.failed());
    QCOMPARE(bad.outcome().code(), ResultCode::Error);
    QVERIFY2(bad.outcome().message().contains(QStringLiteral("nowhere_table")), qPrintable(bad.outcome().message()));

    // A closed database fails cleanly too.
    Database closed;
    QVERIFY(!closed.exec("SELECT 1").ok());
    QVERIFY(closed.prepare("SELECT 1").failed());
    QVERIFY(!closed.schemaVersion().ok());
    QVERIFY(!closed.open(QString()).ok());

    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 2);
}

void MigrationsTest::transactionRollsBackUnlessCommitted()
{
    TestEnv env;
    Database db;
    VERIFY_OK(db.open(env.databasePath()));

    {
        Transaction tx(db);
        VERIFY_OK(tx.status());
        QVERIFY(db.inTransaction());
        VERIFY_OK(db.exec("INSERT INTO settings(key, value) VALUES ('a', '1')"));
    }
    QVERIFY(!db.inTransaction());
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 0);

    {
        Transaction tx(db);
        VERIFY_OK(db.exec("INSERT INTO settings(key, value) VALUES ('a', '1')"));
        VERIFY_OK(tx.commit());
        QVERIFY(!tx.isActive());
        QVERIFY(!tx.commit().ok()); // only once
    }
    QCOMPARE(count(db, "SELECT count(*) FROM settings"), 1);

    {
        Transaction tx(db, Database::TransactionMode::Deferred);
        VERIFY_OK(tx.status());
        tx.rollback();
        QVERIFY(!db.inTransaction());
    }
}

void MigrationsTest::upgradeKeepsExistingSuggestionsOutOfNotifications()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);
    std::vector<detail::Migration> before = detail::migrations();
    while (before.back().version > 5)
        before.pop_back();
    QCOMPARE(before.back().version, 5);
    VERIFY_OK(detail::applyMigrations(raw, before));
    QCOMPARE(sqlite3_exec(raw,
                          "INSERT INTO proposals(id, action, payload, origin, source_agent, status, created_at) VALUES "
                          "('p_old1', 'add', '{}', 'agent', 'codex', 'pending', '2026-01-01T00:00:00Z'),"
                          "('p_old2', 'add', '{}', 'agent', 'codex', 'pending', '2026-01-01T00:00:00Z');",
                          nullptr, nullptr, nullptr),
             SQLITE_OK);
    QCOMPARE(sqlite3_close(raw), SQLITE_OK);

    Database db;
    VERIFY_OK(db.open(env.databasePath()));
    QCOMPARE(*db.schemaVersion(), 11);
    QCOMPARE(pragmaText(db, "SELECT value FROM settings WHERE key = 'notify/cursor'"), QStringLiteral("2"));
}

void MigrationsTest::upgradeKeepsFindings()
{
    TestEnv env;
    VERIFY_OK(env.paths().ensureDataDir());
    sqlite3 *raw = nullptr;
    QCOMPARE(sqlite3_open(env.databasePath().toUtf8().constData(), &raw), SQLITE_OK);
    std::vector<detail::Migration> before = detail::migrations();
    while (before.back().version > 8)
        before.pop_back();
    VERIFY_OK(detail::applyMigrations(raw, before));
    QCOMPARE(sqlite3_exec(raw,
                          "INSERT INTO memories(id,rev,title,body,kind,area,sensitivity,status,origin,provenance,created_at,updated_at,content_hash) "
                          "VALUES('m_12345678',1,'Merge','Merge when green','fact','general','normal','active','user','user-confirmed',"
                          "'2026-01-01T00:00:00Z','2026-01-01T00:00:00Z','x');"
                          "INSERT INTO note_checks(id,note_id,note_hash,verdict,stale_id,reason,quote,agent,state,attempts,checked_at) "
                          "VALUES(7,'m_12345678','h','outdated','m_12345678','Changed','we stopped','claude','open',2,99);",
                          nullptr, nullptr, nullptr),
             SQLITE_OK);
    QCOMPARE(sqlite3_close(raw), SQLITE_OK);

    Database db;
    VERIFY_OK(db.open(env.databasePath()));
    QCOMPARE(count(db, "SELECT count(*) FROM note_checks WHERE id=7 AND note_hash='h' AND verdict='outdated' AND other_id IS NULL "
                       "AND stale_id='m_12345678' AND reason='Changed' AND quote='we stopped' AND agent='claude' AND state='open' "
                       "AND attempts=2 AND checked_at=99 AND advice='' AND advice_rev=0"), 1);
    const auto indexes = names(db, "index");
    QVERIFY(indexes.contains("note_checks_pair") && indexes.contains("note_checks_other"));
    // A finding's number never goes to another one, including the numbers from before the upgrade.
    VERIFY_OK(db.exec("DELETE FROM note_checks"));
    VERIFY_OK(db.exec("INSERT INTO note_checks(note_id,note_hash,verdict,agent,state,checked_at) VALUES('m_12345678','h','fine','claude','settled',1)"));
    QCOMPARE(count(db, "SELECT id FROM note_checks"), 8);
    VERIFY_OK(db.exec("DELETE FROM memories"));
    QCOMPARE(count(db, "SELECT count(*) FROM note_checks"), 0);
}

QTEST_GUILESS_MAIN(MigrationsTest)
#include "tst_migrations.moc"

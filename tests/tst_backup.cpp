// Backup: a checked copy of the database, and how many are kept.
#include "testsupport.h"

#include <brain/backup.h>
#include <brain/documents.h>
#include <brain/scopes.h>
#include <brain/search.h>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLockFile>
#include <QSemaphore>
#include <QThread>

#include <atomic>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

using namespace brain;

namespace {

int count(Database &db, const char *sql)
{
    Statement st = db.prepare(sql);
    return st.next() ? st.intValue(0) : -1;
}

QStringList entries(const QString &dir)
{
    QStringList names = QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    names.sort();
    return names;
}

QByteArray json(const QList<Memory> &memories)
{
    QByteArray out;
    for (const Memory &m : memories)
        out += QJsonDocument(m.toJson()).toJson(QJsonDocument::Compact) + '\n';
    return out;
}

Outcome openReadOnly(Database &db, const QString &path)
{
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    return db.open(path, options);
}

} // namespace

class BackupTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void createMakesACheckedSingleFile();
    void roundTrip();
    void aBackupIsOneMomentInTime();
    void restoredBackupIsAWorkingDatabase();
    void restoreSealedCollection()
    {
        Document file;
        file.name = "Records/2026/receipt.pdf";
        file.bytes = QByteArray("test\0data", 9);
        file.digest = "fixture";
        file.text = "Narwhal receipt";
        const auto saved = Documents(t->db).save("", 0, draft("Local collection", "general"), {}, {file});
        VERIFY_OK(saved);
        QCOMPARE(saved->sensitivity, Sensitivity::Sealed);
        const auto snapshot = Backup(t->db, t->env.paths(), t->clock).create();
        VERIFY_OK(snapshot);
        const auto path = t->env.root() + "/restored.db";
        QVERIFY(QFile::copy(snapshot->path, path));
        Database db;
        VERIFY_OK(db.open(path));
        Documents files(db);
        const auto hits = files.search("narwhal");
        VERIFY_OK(hits);
        QCOMPARE(hits->size(), 1);
        const auto hit = hits->first();
        QCOMPARE(hit.memoryId, saved->id);
        QCOMPARE(hit.name, file.name);
        const auto bytes = files.bytes(hit.memoryId, hit.fileId);
        VERIFY_OK(bytes);
        QCOMPARE(*bytes, file.bytes);
        QCOMPARE(count(db, "SELECT count(*) FROM memories WHERE sensitivity='sealed'"), 1);
        VERIFY_OK(db.integrityCheck());
    }
    void keepsTheNewestTen();
    void onlyBackupsAreEverRemoved();
    void severalInTheSameSecond();
    void concurrentBackups();
    void theNewBackupSurvivesAClockThatWentBack();
    void verifyFindsDamage();
    void failuresLeaveNothingBehind();
    void fromAReadOnlyConnection();
    void whileAnotherConnectionWrites();
    void integrityCheckOnTheDatabase();

private:
    void fill()
    {
        MemoryFields car = draft(QStringLiteral("La póliza del coche vence en marzo."), QStringLiteral("money/car"));
        car.keywords = QStringLiteral("seguro, coche");
        const auto first = t->store->create(car, theUser());
        Q_ASSERT(first.ok());
        MemoryPatch patch;
        patch.body = QStringLiteral("La póliza del coche vence en abril.");
        const auto second = t->store->update(first->id, first->rev, patch, theUser(), QStringLiteral("new date"));
        Q_ASSERT(second.ok());
        const auto sealed = t->store->create(draft(QStringLiteral("Sealed note."), QStringLiteral("home")), theUser());
        Q_ASSERT(sealed.ok());
        const auto pending = t->store->propose(addRequest(QStringLiteral("Prefers tabs."), QStringLiteral("prefs")), claude());
        Q_ASSERT(pending.ok());
        const Outcome setting = t->store->setSetting(QStringLiteral("private_areas"), QStringLiteral("health,money"));
        Q_ASSERT(setting.ok());
        Q_UNUSED(second);
        Q_UNUSED(sealed);
        Q_UNUSED(pending);
        Q_UNUSED(setting);
    }

    std::unique_ptr<TestStore> t;
};

void BackupTest::init()
{
    t = std::make_unique<TestStore>();
    VERIFY_OK(t->opened);
}

void BackupTest::cleanup()
{
    t.reset();
}

void BackupTest::createMakesACheckedSingleFile()
{
    fill();
    const Paths paths = t->env.paths();
    QVERIFY(!QFileInfo::exists(paths.backupsDir())); // nothing is created before it is needed

    Backup backup(t->db, paths, t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);

    QCOMPARE(made->fileName, QStringLiteral("brain-20261218T140322Z.db"));
    QCOMPARE(made->path, paths.backupsDir() + QStringLiteral("/brain-20261218T140322Z.db"));
    QCOMPARE(made->createdAt, QStringLiteral("2026-12-18T14:03:22Z"));
    QVERIFY(made->bytes > 0);
    QCOMPARE(made->bytes, QFileInfo(made->path).size());

    // One file: no -wal, no -shm, no journal, nothing half-written.
    QCOMPARE(entries(paths.backupsDir()), QStringList{made->fileName});
    // Rollback-journal mode: bytes 18 and 19 of the header are 1 (2 would be WAL).
    QFile file(made->path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray header = file.read(100);
    QCOMPARE(header.left(15), QByteArray("SQLite format 3"));
    QCOMPARE(int(header.at(18)), 1);
    QCOMPARE(int(header.at(19)), 1);
    file.close();

#ifdef Q_OS_UNIX
    const QFile::Permissions ownerOnly = QFile::ReadOwner | QFile::WriteOwner;
    const QFile::Permissions others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther
                                      | QFile::WriteOther | QFile::ExeOther;
    QCOMPARE(QFileInfo(made->path).permissions() & (ownerOnly | others), ownerOnly);
    QVERIFY(!(QFileInfo(paths.backupsDir()).permissions() & others));
#endif

    VERIFY_OK(Backup::verify(made->path));
    const auto listed = backup.list();
    VERIFY_OK(listed);
    QCOMPARE(listed->size(), 1);
    QCOMPARE(listed->first().path, made->path);
    QCOMPARE(listed->first().createdAt, made->createdAt);
    QCOMPARE(listed->first().bytes, made->bytes);

    // The source is untouched and still writable.
    QVERIFY(!t->db.inTransaction());
    VERIFY_OK(t->store->create(draft(QStringLiteral("After the backup."), QStringLiteral("general")), theUser()));
}

void BackupTest::roundTrip()
{
    fill();
    Scopes scopes(t->db);
    VERIFY_OK(scopes.addRule(ScopeRule{0, QStringLiteral("~/Developer/**"), {QStringLiteral("work")}, {}, false, 3}, theUser()));

    const auto memories = t->store->list();
    VERIFY_OK(memories);
    QString firstId;
    for (const auto &memory : *memories)
        if (memory.area == "money/car")
            firstId = memory.id;
    QVERIFY(!firstId.isEmpty());
    const auto history = t->store->history(firstId);
    VERIFY_OK(history);

    Backup backup(t->db, t->env.paths(), t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);

    // Opened in place, read-only: everything is there, byte for byte.
    Database copy;
    VERIFY_OK(openReadOnly(copy, made->path));
    QCOMPARE(*copy.schemaVersion(), Database::latestSchemaVersion());
    Store copied(copy, t->clock);

    const auto copiedMemories = copied.list();
    VERIFY_OK(copiedMemories);
    QCOMPARE(json(*copiedMemories), json(*memories));
    QVERIFY(memories->size() >= 2);

    const auto copiedHistory = copied.history(firstId);
    VERIFY_OK(copiedHistory);
    QCOMPARE(copiedHistory->size(), history->size());
    for (qsizetype i = 0; i < history->size(); ++i) {
        QCOMPARE(copiedHistory->at(i).snapshot.toJson(), history->at(i).snapshot.toJson());
        QCOMPARE(copiedHistory->at(i).changedBy, history->at(i).changedBy);
        QCOMPARE(copiedHistory->at(i).reason, history->at(i).reason);
        QCOMPARE(copiedHistory->at(i).at, history->at(i).at);
    }

    const auto proposals = copied.proposals();
    VERIFY_OK(proposals);
    QCOMPARE(proposals->size(), 1);
    QCOMPARE(proposals->first().toJson(), t->store->proposals()->first().toJson());

    QCOMPARE(*copied.setting(QStringLiteral("private_areas")), QStringLiteral("health,money"));
    Scopes copiedScopes(copy);
    QCOMPARE(copiedScopes.rules()->size(), 2);
    QCOMPARE(copiedScopes.rules()->last().pattern, QStringLiteral("~/Developer/**"));

    // The keyword index came along.
    Search search(copy, t->clock);
    SearchRequest request;
    request.query = QStringLiteral("poliza");
    request.includePrivate = true;
    request.scope = ScopeDecision::everything();
    const auto found = search.run(request);
    VERIFY_OK(found);
    QCOMPARE(found->size(), 1);
    QCOMPARE(found->first().id, firstId);

    // Reading it left no side files next to it.
    copy.close();
    QCOMPARE(entries(t->env.paths().backupsDir()), QStringList{made->fileName});
}

void BackupTest::aBackupIsOneMomentInTime()
{
    fill();
    const int before = count(t->db, "SELECT count(*) FROM memories");

    Backup backup(t->db, t->env.paths(), t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);

    // What happens afterwards is not in it.
    VERIFY_OK(t->store->create(draft(QStringLiteral("Written after the backup."), QStringLiteral("general")), theUser()));
    const auto all = t->store->list();
    VERIFY_OK(t->store->archive(all->first().id, all->first().rev, theUser()));

    Database copy;
    VERIFY_OK(openReadOnly(copy, made->path));
    QCOMPARE(count(copy, "SELECT count(*) FROM memories"), before);
    QCOMPARE(count(copy, "SELECT count(*) FROM memories WHERE status = 'archived'"), 0);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), before + 1);
}

void BackupTest::restoredBackupIsAWorkingDatabase()
{
    fill();
    Backup backup(t->db, t->env.paths(), t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);
    const auto original = t->store->list();
    VERIFY_OK(original);

    // Restoring is copying the file into place.
    const QString restoredDir = t->env.root() + QStringLiteral("/restored");
    QVERIFY(QDir().mkpath(restoredDir));
    const QString restoredPath = restoredDir + QStringLiteral("/brain.db");
    QVERIFY(QFile::copy(made->path, restoredPath));

    Database restored;
    VERIFY_OK(restored.open(restoredPath));
    Store store(restored, t->clock);
    QCOMPARE(json(*store.list()), json(*original));

    // It takes writes, keeps the index in step, and can be backed up again.
    const auto created = store.create(draft(QStringLiteral("Written into the restored copy: narwhal."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);
    const auto updated = store.update(original->first().id, original->first().rev, draft(QStringLiteral("Changed after restoring."), {}), theUser());
    VERIFY_OK(updated);
    VERIFY_OK(store.checkSearchIndex());
    VERIFY_OK(restored.integrityCheck());

    Backup again(restored, Paths(restoredDir, restoredDir + QStringLiteral("/cache")), t->clock);
    const auto second = again.create();
    VERIFY_OK(second);
    VERIFY_OK(Backup::verify(second->path));
    // And the original was not touched by any of it.
    QCOMPARE(json(*t->store->list()), json(*original));
}

void BackupTest::keepsTheNewestTen()
{
    fill();
    Backup backup(t->db, t->env.paths(), t->clock);

    QStringList made;
    for (int i = 0; i < 13; ++i) {
        const auto one = backup.create();
        VERIFY_OK(one);
        made << one->fileName;
        // Never more than ten, at any point.
        QVERIFY(entries(t->env.paths().backupsDir()).size() <= Backup::KeepCount);
        t->clock.advanceSecs(3600);
    }
    QCOMPARE(Backup::KeepCount, 10);

    QStringList expected = made.mid(3); // the three oldest are gone
    expected.sort();
    QCOMPARE(entries(t->env.paths().backupsDir()), expected);

    const auto listed = backup.list();
    VERIFY_OK(listed);
    QCOMPARE(listed->size(), 10);
    QCOMPARE(listed->first().fileName, made.last()); // newest first
    QCOMPARE(listed->last().fileName, made.at(3));
    for (const BackupInfo &info : *listed)
        VERIFY_OK(Backup::verify(info.path));
}

void BackupTest::onlyBackupsAreEverRemoved()
{
    fill();
    const Paths paths = t->env.paths();
    VERIFY_OK(paths.ensureBackupsDir());
    const QString dir = paths.backupsDir();

    // Things a person might keep in the folder. None of them is named exactly like a backup.
    const QStringList foreign{
        QStringLiteral("notes.txt"),
        QStringLiteral("brain-before-the-move.db"),
        QStringLiteral("brain-20200101T000000Z.db.bak"),
        QStringLiteral("brain-20200101T000000Z.db-wal"),
        QStringLiteral("Brain-20200101T000000Z.DB.old"),
        QStringLiteral("brain-20200101.db"),
        QStringLiteral("xbrain-20200101T000000Z.db"),
        QStringLiteral("brain-20200101T000000Z-0.db"),
        QStringLiteral(".hidden"),
    };
    for (const QString &name : foreign) {
        QFile file(dir + QLatin1Char('/') + name);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("keep me");
    }
    QVERIFY(QDir().mkpath(dir + QStringLiteral("/brain-20190101T000000Z.db"))); // a folder, of all things
    // And two real old backups, which do count.
    QVERIFY(QFile::copy(paths.databasePath(), dir + QStringLiteral("/brain-20200101T000000Z.db")));
    QVERIFY(QFile::copy(paths.databasePath(), dir + QStringLiteral("/brain-20200102T000000Z.db")));

    Backup backup(t->db, paths, t->clock);
    QCOMPARE(backup.list()->size(), 2);
    for (int i = 0; i < 12; ++i) {
        VERIFY_OK(backup.create());
        t->clock.advanceSecs(60);
    }

    const QStringList now = entries(dir);
    for (const QString &name : foreign)
        QVERIFY2(now.contains(name), qPrintable(name));
    QVERIFY(QFileInfo(dir + QStringLiteral("/brain-20190101T000000Z.db")).isDir());
    QVERIFY(!now.contains(QStringLiteral("brain-20200101T000000Z.db")));
    QVERIFY(!now.contains(QStringLiteral("brain-20200102T000000Z.db")));
    QCOMPARE(backup.list()->size(), 10);
    QCOMPARE(now.size(), 10 + foreign.size() + 1);
}

void BackupTest::severalInTheSameSecond()
{
    fill();
    Backup backup(t->db, t->env.paths(), t->clock);

    const auto first = backup.create();
    const auto second = backup.create();
    const auto third = backup.create();
    VERIFY_OK(first);
    VERIFY_OK(second);
    VERIFY_OK(third);
    QCOMPARE(first->fileName, QStringLiteral("brain-20261218T140322Z.db"));
    QCOMPARE(second->fileName, QStringLiteral("brain-20261218T140322Z-2.db"));
    QCOMPARE(third->fileName, QStringLiteral("brain-20261218T140322Z-3.db"));
    QCOMPARE(third->createdAt, QStringLiteral("2026-12-18T14:03:22Z"));

    auto listed = backup.list();
    QCOMPARE(listed->size(), 3);
    QCOMPARE(listed->at(0).fileName, third->fileName);
    QCOMPARE(listed->at(1).fileName, second->fileName);
    QCOMPARE(listed->at(2).fileName, first->fileName);

    // Retention counts them in the order they were made, also past -9 and -10.
    for (int i = 0; i < 10; ++i)
        VERIFY_OK(backup.create());
    listed = backup.list();
    QCOMPARE(listed->size(), 10);
    QCOMPARE(listed->first().fileName, QStringLiteral("brain-20261218T140322Z-13.db"));
    QCOMPARE(listed->last().fileName, QStringLiteral("brain-20261218T140322Z-4.db"));

    // A number that was freed is not reused while later ones exist.
    const auto next = backup.create();
    VERIFY_OK(next);
    QCOMPARE(next->fileName, QStringLiteral("brain-20261218T140322Z-14.db"));
}

void BackupTest::concurrentBackups()
{
    fill();
    const auto paths = t->env.paths();
    VERIFY_OK(paths.ensureBackupsDir());
    QLockFile held(paths.backupsDir() + "/.brain-backup.lock");
    QVERIFY(held.tryLock());
    Database impatient;
    VERIFY_OK(impatient.open(t->env.databasePath(), {Database::Mode::ReadOnly, 0}));
    QVERIFY(Backup(impatient, paths, t->clock).create().outcome().isBusy());
    held.unlock();
    QVERIFY(entries(paths.backupsDir()).isEmpty());

    constexpr int count = 4;
    QSemaphore ready, start;
    QList<QThread *> threads;
    std::atomic<int> made{0};
    for (int i = 0; i < count; ++i) {
        auto thread = QThread::create([&] {
            Database db;
            const auto opened = openReadOnly(db, paths.databasePath());
            ready.release();
            start.acquire();
            if (opened && Backup(db, paths, t->clock).create())
                ++made;
        });
        threads.append(thread);
        thread->start();
    }
    ready.acquire(count);
    start.release(count);
    for (auto thread : threads) {
        thread->wait();
        delete thread;
    }
    QCOMPARE(made.load(), count);
    auto backups = Backup(t->db, paths, t->clock).list();
    VERIFY_OK(backups);
    QCOMPARE(backups->size(), count);
    QCOMPARE(entries(paths.backupsDir()).size(), count);
    for (const auto &backup : *backups)
        VERIFY_OK(Backup::verify(backup.path));
}

void BackupTest::theNewBackupSurvivesAClockThatWentBack()
{
    fill();
    Backup backup(t->db, t->env.paths(), t->clock);
    for (int i = 0; i < 10; ++i) {
        VERIFY_OK(backup.create());
        t->clock.advanceSecs(60);
    }

    // The clock is corrected to a year earlier: by its name the next backup is the oldest.
    t->clock.set(QDateTime(QDate(2025, 1, 1), QTime(0, 0, 0), QTimeZone::UTC));
    const auto made = backup.create();
    VERIFY_OK(made);
    QCOMPARE(made->fileName, QStringLiteral("brain-20250101T000000Z.db"));
    QVERIFY(QFileInfo::exists(made->path));
    QCOMPARE(backup.list()->size(), 10);
    QCOMPARE(backup.list()->last().fileName, made->fileName);
    // The one that made room was the oldest of the others.
    QVERIFY(!QFileInfo::exists(t->env.paths().backupsDir() + QStringLiteral("/brain-20261218T140322Z.db")));
}

void BackupTest::verifyFindsDamage()
{
    fill();
    for (int i = 0; i < 200; ++i)
        VERIFY_OK(t->store->create(draft(QStringLiteral("Padding note number %1 so the file has many pages.").arg(i), QStringLiteral("general")), theUser()));

    Backup backup(t->db, t->env.paths(), t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);
    VERIFY_OK(Backup::verify(made->path));

    const QString dir = t->env.root();
    QFile good(made->path);
    QVERIFY(good.open(QIODevice::ReadOnly));
    const QByteArray bytes = good.readAll();
    good.close();
    QVERIFY(bytes.size() > 8 * 4096);

    const auto write = [&dir](const QString &name, const QByteArray &content) {
        const QString path = dir + QLatin1Char('/') + name;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            qFatal("cannot write %s", qPrintable(path));
        file.write(content);
        return path;
    };

    // Missing, empty of meaning, cut short, and scribbled over in the middle.
    QCOMPARE(Backup::verify(dir + QStringLiteral("/nothing-here.db")).code(), ResultCode::NotFound);
    QCOMPARE(Backup::verify(dir).code(), ResultCode::NotFound); // a folder is not a backup
    QCOMPARE(Backup::verify(write(QStringLiteral("garbage.db"), QByteArray(8192, 'x'))).code(), ResultCode::Error);
    QCOMPARE(Backup::verify(write(QStringLiteral("text.db"), "this is not a database\n")).code(), ResultCode::Error);
    QCOMPARE(Backup::verify(write(QStringLiteral("truncated.db"), bytes.left(bytes.size() / 2))).code(), ResultCode::Error);
    QByteArray scribbled = bytes;
    for (qsizetype i = 4096 * 3; i < 4096 * 7; ++i)
        scribbled[i] = char(i * 31);
    const Outcome damaged = Backup::verify(write(QStringLiteral("scribbled.db"), scribbled));
    QCOMPARE(damaged.code(), ResultCode::Error);
    QVERIFY(!damaged.message().isEmpty());

    // Verifying never changes the file it looks at, nor leaves anything next to it.
    QFile again(made->path);
    QVERIFY(again.open(QIODevice::ReadOnly));
    QCOMPARE(again.readAll(), bytes);
    QCOMPARE(entries(t->env.paths().backupsDir()), QStringList{made->fileName});
}

void BackupTest::failuresLeaveNothingBehind()
{
    fill();
    const Paths paths = t->env.paths();
    Backup backup(t->db, paths, t->clock);

    // Inside a transaction: refused before anything is created.
    {
        Transaction tx(t->db);
        VERIFY_OK(tx.status());
        QCOMPARE(backup.create().code(), ResultCode::Error);
    }
    QVERIFY(!QFileInfo::exists(paths.backupsDir()));

    // A closed database.
    Database closed;
    Backup onClosed(closed, paths, t->clock);
    QCOMPARE(onClosed.create().code(), ResultCode::Error);
    QVERIFY(!QFileInfo::exists(paths.backupsDir()));

    // The backups folder cannot be made: something else has its name.
    {
        QFile blocker(paths.backupsDir());
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.write("in the way");
    }
    QCOMPARE(backup.create().code(), ResultCode::Error);
    QVERIFY(QFileInfo(paths.backupsDir()).isFile());
    QVERIFY(QFile::remove(paths.backupsDir()));

    // A good backup, then a folder that can no longer be written: the good one stays, and no
    // half-written file is left once the folder is writable again.
    const auto good = backup.create();
    VERIFY_OK(good);
#ifdef Q_OS_UNIX
    if (::geteuid() != 0) {
        const QFile::Permissions original = QFile::permissions(paths.backupsDir());
        QVERIFY(QFile::setPermissions(paths.backupsDir(), QFile::ReadOwner | QFile::ExeOwner));
        t->clock.advanceSecs(1);
        const auto failed = backup.create();
        QVERIFY(QFile::setPermissions(paths.backupsDir(), original));
        QCOMPARE(failed.code(), ResultCode::Error);
        QVERIFY2(!failed.message().isEmpty(), "a failed backup must say why");
        QCOMPARE(entries(paths.backupsDir()), QStringList{good->fileName});
        VERIFY_OK(Backup::verify(good->path));
    }
#endif

    // A leftover from a run that was killed is not counted as a backup and gets replaced.
    t->clock.advanceSecs(1);
    const QString stamp = t->clock.now().toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'"));
    const QString leftover = paths.backupsDir() + QStringLiteral("/.brain-") + stamp + QStringLiteral(".db.partial");
    {
        QFile file(leftover);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("half a backup");
    }
    QCOMPARE(backup.list()->size(), 1);
    const auto next = backup.create();
    VERIFY_OK(next);
    QVERIFY(!QFileInfo::exists(leftover));
    VERIFY_OK(Backup::verify(next->path));
    QCOMPARE(backup.list()->size(), 2);
}

void BackupTest::fromAReadOnlyConnection()
{
    fill();
    Database readOnly;
    VERIFY_OK(openReadOnly(readOnly, t->env.databasePath()));

    Backup backup(readOnly, t->env.paths(), t->clock);
    const auto made = backup.create();
    VERIFY_OK(made);
    VERIFY_OK(Backup::verify(made->path));

    Database copy;
    VERIFY_OK(openReadOnly(copy, made->path));
    QCOMPARE(count(copy, "SELECT count(*) FROM memories"), count(t->db, "SELECT count(*) FROM memories"));
    QCOMPARE(count(copy, "SELECT count(*) FROM proposals"), 1);
}

void BackupTest::whileAnotherConnectionWrites()
{
    fill();
    const QString path = t->env.databasePath();
    const int writes = 150;
    std::atomic<int> failures{0};
    std::atomic<bool> started{false};

    // A writer on its own connection, creating memories and changing one of them, all the while.
    QThread *writer = QThread::create([&] {
        Database db;
        Database::Options options;
        options.busyTimeoutMs = 60000;
        if (!db.open(path, options)) {
            ++failures;
            started = true;
            return;
        }
        FixedClock clock(QStringLiteral("2026-12-18T15:00:00Z"));
        Store store(db, clock);
        started = true;
        for (int i = 0; i < writes; ++i) {
            const auto created = store.create(draft(QStringLiteral("Written during the backups, number %1.").arg(i), QStringLiteral("general")), theUser());
            if (!created) {
                ++failures;
                continue;
            }
            MemoryPatch patch;
            patch.keywords = QStringLiteral("k%1").arg(i);
            if (!store.update(created->id, created->rev, patch, theUser()))
                ++failures;
        }
    });
    writer->start();
    while (!started)
        QThread::yieldCurrentThread();

    // Backups keep being made until the writer is done; how many depends on the machine, and
    // nothing below depends on how many.
    Backup backup(t->db, t->env.paths(), t->clock);
    QStringList made;
    QString backupFailure;
    do {
        const auto one = backup.create();
        if (!one) {
            backupFailure = describe(one);
            break;
        }
        made << one->path;
        t->clock.advanceSecs(1);
    } while (!writer->wait(0));
    writer->wait(); // before any check that could leave this function
    delete writer;
    QVERIFY2(backupFailure.isEmpty(), qPrintable(backupFailure));
    QCOMPARE(failures.load(), 0);
    const auto last = backup.create();
    VERIFY_OK(last);
    made << last->path;

    const int finalCount = count(t->db, "SELECT count(*) FROM memories");
    QCOMPARE(finalCount, 2 + writes);

    int previous = 0;
    for (const QString &file : std::as_const(made)) {
        if (!QFileInfo::exists(file))
            continue; // rotated out by a later one
        VERIFY_OK(Backup::verify(file));
        Database copy;
        VERIFY_OK(openReadOnly(copy, file));
        const int memories = count(copy, "SELECT count(*) FROM memories");
        QVERIFY(memories >= 2 && memories <= finalCount);
        QVERIFY(memories >= previous); // later backups never have less
        previous = memories;
        // Whole transactions only: every memory has the revision row of each of its revisions,
        // and the keyword index knows every memory the writer added.
        QCOMPARE(count(copy, "SELECT count(*) FROM memories m WHERE "
                             "(SELECT count(*) FROM revisions r WHERE r.memory_id = m.id) <> m.rev"),
                 0);
        QCOMPARE(count(copy, "SELECT count(*) FROM memories_fts WHERE memories_fts MATCH '\"written\"'"), memories - 2);
    }
    // The last one has everything.
    Database copy;
    VERIFY_OK(openReadOnly(copy, last->path));
    QCOMPARE(count(copy, "SELECT count(*) FROM memories"), finalCount);
}

void BackupTest::integrityCheckOnTheDatabase()
{
    fill();
    VERIFY_OK(t->db.integrityCheck());

    Database readOnly;
    VERIFY_OK(openReadOnly(readOnly, t->env.databasePath()));
    VERIFY_OK(readOnly.integrityCheck());

    Database closed;
    QCOMPARE(closed.integrityCheck().code(), ResultCode::Error);
}

QTEST_GUILESS_MAIN(BackupTest)
#include "tst_backup.moc"

#include "../cli/integration.h"
#include "learner.h"
#include "testsupport.h"
#include <brain/documents.h>
#include <QFile>
#include <QJsonDocument>
#include <QDir>

using namespace brain;

class IntegrationTest : public QObject
{
    Q_OBJECT

    static QByteArray read(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    static bool write(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
    }

private slots:
    void sharedSchedulerPlist()
    {
        const auto plist = QString::fromUtf8(schedulerPlist("/Apps/R&D/Brain.app/Contents/MacOS/brain-cli"));
        QVERIFY(plist.contains("<key>Label</key><string>local.brain.learning</string>"));
        QVERIFY(plist.contains("<string>/Apps/R&amp;D/Brain.app/Contents/MacOS/brain-cli</string>"
                               "<string>learning</string><string>run</string><string>--all</string></array>"));
        QVERIFY(!plist.contains("--agent"));
        QVERIFY(!legacySchedulers.contains(learningScheduler));
    }
    void schedulerRecovery()
    {
        TestEnv env;
        const auto path = env.root() + "/helper.plist";
        auto fail = [] { return Outcome::error("Hook write failed"); };
        auto ok = [] { return Outcome::success(); };
        QList<bool> operations;
        auto control = [&](bool load) {
            operations << load;
            return true;
        };
        // A first-time failure should leave no job behind.
        QVERIFY(!installScheduler(path, "new", false, control, fail));
        QCOMPARE(operations, QList<bool>({true, false}));
        QVERIFY(!QFile::exists(path));

        QVERIFY(write(path, "old"));
        operations.clear();
        QVERIFY(!installScheduler(path, "new", true, control, fail));
        QCOMPARE(operations, QList<bool>({false, true, false, true}));
        QCOMPARE(read(path), "old");

        // A failed bootstrap must reload the old bytes.
        operations.clear();
        auto rejectNew = [&](bool load) {
            operations << load;
            return read(path) == "old";
        };
        QVERIFY(!installScheduler(path, "new", true, rejectNew, ok));
        QCOMPARE(operations, QList<bool>({false, true, true}));
        QCOMPARE(read(path), "old");
        QVERIFY(!installScheduler(path, "new", true, [](bool) { return false; }, ok));
        QCOMPARE(read(path), "old");

        // Simulate an interruption after publication but before bootstrap.
        operations.clear();
        VERIFY_OK(installScheduler(path, "old", false, control, ok));
        QCOMPARE(operations, QList<bool>{true});
        operations.clear();
        VERIFY_OK(installScheduler(path, "old", true, control, ok));
        QVERIFY(!installScheduler(path, "old", true, control, fail));
        QVERIFY(operations.isEmpty());
        QCOMPARE(read(path), "old");
    }

    void hookSetupRecovery()
    {
        TestStore f;
        for (const auto &spec : providers()) {
            const auto home = f.env.root() + "/" + spec.id;
            QVERIFY(qputenv(spec.homeEnv.toUtf8().constData(), home.toUtf8()));
            QCOMPARE(spec.home(), home);
            const auto path = home + "/" + spec.configFile;
            auto fail = [] { return Outcome::error("Settings write failed"); };
            QVERIFY(!configureHooks(spec.id, true, false, true, fail));
            QVERIFY(!QFile::exists(path));
            QVERIFY(!QFile::exists(path + ".brain-original"));
            const auto original = QByteArray("{ \"other\": 41 }\n");
            QVERIFY(write(path, original));
            VERIFY_OK(configureHooks(spec.id, true, false));
            const auto recall = read(path);
            QVERIFY(!configureHooks(spec.id, true, false, true, fail));
            QCOMPARE(read(path), recall);
            QCOMPARE(read(path + ".brain-original"), original);
            Learning learner(f.db, spec.id);
            QVERIFY(!learner.enabled());
            auto enable = [&] { return learner.configure("enable"); };
            VERIFY_OK(configureHooks(spec.id, true, false, true, enable));
            QVERIFY(learner.enabled());
            QVERIFY(read(path).contains("Stop"));
            VERIFY_OK(configureHooks(spec.id, false, false));
            QCOMPARE(read(path), original);

            auto edited = [&] {
                write(path, "{\"later\":true}");
                return fail();
            };
            auto failed = configureHooks(spec.id, true, false, true, edited);
            QVERIFY(!failed);
            QVERIFY(failed.message().contains("restore failed"));
            QCOMPARE(read(path), "{\"later\":true}");
        }
    }

    void deliveryRechecksRankedResults()
    {
        TestStore f;
        const auto folder = f.env.root();
        Database reader;
        VERIFY_OK(reader.open(f.env.databasePath(), {Database::Mode::ReadOnly, 30}));
        auto fields = draft("The reference shelf holds ATLAS-519.", "general");
        auto note = f.store->create(fields, theUser());
        VERIFY_OK(note);
        SearchRequest request;
        request.query = "ATLAS-519";
        request.mode = SearchMode::Injection;
        request.scope = *Scopes(reader).decide(folder);
        auto ranked = Search(reader).run(request);
        VERIFY_OK(ranked);
        QCOMPARE(ranked->size(), 1);
        VERIFY_OK(Learning::setBrainPaused(f.db, true));
        QVERIFY(!canDeliver(reader, folder, *ranked, "codex"));
        QVERIFY(canDeliver(reader, folder, *ranked, {}));
        VERIFY_OK(Learning::setBrainPaused(f.db, false));
        for (const auto &agent : providerIds()) {
            Learning learner(f.db, agent);
            QVERIFY(canDeliver(reader, folder, *ranked, agent));
            VERIFY_OK(learner.configure("recall-off"));
            QVERIFY(!canDeliver(reader, folder, *ranked, agent));
            VERIFY_OK(learner.configure("recall-on"));
        }
        ScopeRule rule;
        rule.pattern = folder;
        rule.areasAllowed = {"prefs"};
        Scopes scopes(f.db);
        auto deny = scopes.addRule(rule, theUser());
        VERIFY_OK(deny);
        QVERIFY(!canDeliver(reader, folder, *ranked, "codex"));
        QVERIFY(!canDeliver(reader, folder, *ranked, {}));
        VERIFY_OK(scopes.removeRule(deny->id, theUser()));
        QVERIFY(canDeliver(reader, folder, *ranked, "claude"));
        Document file;
        file.name = "notes.txt";
        file.digest = "example";
        file.bytes = "personal";
        fields.sensitivity = Sensitivity::Normal;
        auto attached = Documents(f.db).save(note->id, note->rev, fields, {}, {file});
        VERIFY_OK(attached);
        QCOMPARE(attached->rev, note->rev);
        QVERIFY(!canDeliver(reader, folder, *ranked, "claude"));
        QVERIFY(canDeliver(reader, folder, *ranked, {}));
        fields.sensitivity = Sensitivity::Sealed;
        VERIFY_OK(f.store->update(note->id, note->rev, fields, theUser()));
        QVERIFY(!canDeliver(reader, folder, *ranked, {}, true));
    }
};

QTEST_GUILESS_MAIN(IntegrationTest)
#include "tst_integration.moc"

#include "../cli/integration.h"
#include "../cli/guidance.h"
#include "learner.h"
#include "testsupport.h"
#include <brain/recallbudget.h>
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
    void promptIntents()
    {
        using guidance::Intent;
        const QList<QPair<QString, Intent>> cases{
            {"remember it in the brain", Intent::Save},
            {"Remember that releases are cut on Fridays.", Intent::Save},
            {"ok. Please remember we use tabs here", Intent::Save},
            {"can you remember that?", Intent::Save},
            {"put this into my brain", Intent::Save},
            {"guárdalo en el cerebro", Intent::Save},
            {"recuerda que usamos pnpm", Intent::Save},
            {"remember to open PRs as drafts", Intent::Save},
            {"remember how we fixed the login bug?", Intent::Recall},
            {"do you remember the token format?", Intent::Recall},
            {"search the brain for the deploy steps", Intent::Recall},
            {"what do we have in the brain about releases?", Intent::Recall},
            {"¿recuerdas cómo arreglamos esto?", Intent::Recall},
            {"recuerda cómo lo arreglamos", Intent::Recall},
            {"flag an issue urgent priority for this", Intent::Write},
            {"open a draft PR", Intent::Write},
            {"create the pull request and link it", Intent::Write},
            {"gh pr create", Intent::Write},
            {"crea un issue para esto", Intent::Write},
            {"add a test to the brain repo", Intent::None},
            {"fix the brain hook timeout", Intent::None},
            {"make sure there is no issue with the build", Intent::None},
            {"there's an issue with the login", Intent::None},
            {"fix the issue in parser.ts", Intent::None},
            {"refactor the parser to stream input", Intent::None},
            {"/compact remember it in the brain", Intent::None},
        };
        for (const auto &[prompt, intent] : cases)
            QVERIFY2(guidance::classify(prompt).intent == intent, qPrintable(prompt));
        QCOMPARE(guidance::classify("flag an issue urgent priority").noun, QString("issue"));
        QCOMPARE(guidance::classify("open a pull request").noun, QString("PR"));
        QVERIFY(guidance::classify("file a ticket").words.contains("issues"));
    }
    void agentBrief()
    {
        const auto learning = guidance::brief("brain", "project/player", true, 1200);
        for (const auto &part : {"separate from your built-in memory", "brain search", "brain add",
                                 "--area project/player", "--kind", "--title", "commits", "Save when asked, don't offer"})
            QVERIFY2(learning.contains(part), part);
        QVERIFY(!learning.contains("`brain` is"));
        const auto outside = guidance::brief("brain", {}, true, 1200, false);
        QVERIFY(outside.contains("brain search") && outside.contains("brain add"));
        QVERIFY(!outside.contains("PRs") && !outside.contains("commits") && !outside.contains("issues"));
        const auto manual = guidance::brief("brain", {}, false, 1200);
        QVERIFY(manual.contains("--area AREA") && manual.contains("Save lasting preferences and decisions"));
        QVERIFY(!manual.contains("don't offer"));
        // A path that is not on PATH is spelled out once, unless it is too long.
        const QString installed = "/Users/someone/Applications/Brain.app/Contents/MacOS/brain-cli";
        QVERIFY(guidance::brief(installed, "project/player", true, 1200).contains("`brain` is " + installed + "."));
        QVERIFY(guidance::brief("/" + QString(400, 'x'), {}, true, 1200).contains("hook settings have brain's full path"));
        // Text that changed with the budget would let a larger budget load fewer preferences.
        const int least = RecallBudget::SessionStart.minimum, most = RecallBudget::SessionStart.maximum;
        for (const auto &command : {QString("brain"), QString("'/Apps/My Brain/brain-cli'"), installed, "/" + QString(400, 'x')})
            for (const auto &area : {QString(), QString("project/player"), "project/" + QString(60, 'p'), "project/" + QString(300, 'p')})
                for (bool learns : {true, false}) {
                    const auto smallest = guidance::brief(command, area, learns, least);
                    QVERIFY(smallest.contains("brain search") && smallest.contains("brain add") && smallest.contains("--kind"));
                    QVERIFY(smallest.contains(learns ? "don't offer" : "Save lasting preferences"));
                    QVERIFY(smallest.toUtf8().size() + 10 <= least);
                    QCOMPARE(guidance::brief(command, {}, learns, most, false), guidance::brief(command, {}, learns, least, false));
                    QVERIFY(guidance::brief(command, {}, learns, least, false).contains("brain add"));
                    const auto cue = guidance::cueText(guidance::classify("remember it in the brain"), command, area);
                    QVERIFY(cue.contains(" add ") && cue.contains(" supersede ") && cue.contains("inbox"));
                    QVERIFY(cue.toUtf8().size() + 10 <= RecallBudget::Prompt.minimum);
                    for (int limit = least; limit <= most; ++limit)
                        QCOMPARE(guidance::brief(command, area, learns, limit), smallest);
                }
        QVERIFY(guidance::brief("brain", {}, true, 100).isEmpty());
        QCOMPARE(guidance::projectArea("player"), QString("project/player"));
        QVERIFY(guidance::projectArea({}).isEmpty());
        const auto save = guidance::cueText(guidance::classify("remember it in the brain"), "brain", "project/player");
        QCOMPARE(save.count("--title"), 2);
        QVERIFY(save.contains("brain add") && save.contains("--area project/player") && save.contains("not your built-in memory"));
        // Only the save cue explains these; the session brief leaves them out.
        QVERIFY(save.contains("brain supersede") && save.contains("inbox"));
        QVERIFY(guidance::cueText(guidance::classify("open a PR"), "brain", {}).contains("brain search \"PR\""));
        QVERIFY(guidance::cueText(guidance::classify("refactor this"), "brain", {}).isEmpty());
    }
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

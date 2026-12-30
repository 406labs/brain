#include <QCryptographicHash>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <brain/database.h>
#include <brain/documents.h>
#include <brain/learning.h>
#include <brain/notechecks.h>
#include <brain/store.h>
using namespace brain;

class CliTest : public QObject
{
    Q_OBJECT
    QTemporaryDir tmp;
    QByteArray error;
    QProcessEnvironment env;
    QByteArray call(QStringList args, int expected = 0, QByteArray data = {}, bool gui = false)
    {
        QProcess p;
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(tmp.path());
        p.start(gui ? WINDOW_PATH : CLI_PATH, args);
        if (!p.waitForStarted()) {
            QTest::qFail(qPrintable(p.errorString()), __FILE__, __LINE__);
            return {};
        }
        if (!data.isEmpty())
            p.write(data);
        p.closeWriteChannel();
        if (!p.waitForFinished(12000)) {
            QTest::qFail("process timed out", __FILE__, __LINE__);
            return {};
        }
        error = p.readAllStandardError();
        auto out = p.readAllStandardOutput();
        if (p.exitStatus() != QProcess::NormalExit || expected != p.exitCode())
            QTest::qFail(
                qPrintable(args.join(' ') + " exit " + QString::number(p.exitCode()) + " " + error + " " + out),
                __FILE__, __LINE__);
        return out;
    }
    QJsonDocument json(QStringList args, int expected = 0, QByteArray data = {})
    {
        args << "--json";
        auto doc = QJsonDocument::fromJson(call(args, expected, data));
        if (expected == 0 && doc.isNull())
            QTest::qFail("expected JSON", __FILE__, __LINE__);
        return doc;
    }
    void write(QString path, QByteArray data)
    {
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(data), data.size());
    }
  private slots:
    void learningRunAll()
    {
        // With no agent learning, the shared job starts no runs.
        QVERIFY(json({"learning", "run", "--all"}).object().isEmpty());
        call({"learning", "run", "--all", "--agent", "claude"}, 2);
        call({"learning", "status", "--all"}, 2);
    }
    void init()
    {
        QVERIFY(tmp.isValid());
        auto test = tmp.filePath(QTest::currentTestFunction());
        env = QProcessEnvironment::systemEnvironment();
        env.insert("BRAIN_DATA_DIR", test + "/data");
        env.insert("BRAIN_CACHE_DIR", test + "/cache");
        env.insert("CODEX_HOME", test + "/codex");
        env.insert("T3CODE_HOME", test + "/t3");
        env.insert("CLAUDE_CONFIG_DIR", test + "/claude");
        env.insert("QT_QPA_PLATFORM", "offscreen");
        env.insert("QT_QUICK_BACKEND", "software");
        env.insert("BRAIN_CAPTURE", tmp.filePath("capture.png"));
        env.remove("BRAIN_AGENT");
        env.remove("BRAIN_SESSION");
        env.remove("CLAUDECODE");
        env.remove("CLAUDE_CODE_SESSION_ID");
        env.insert("CODEX_THREAD_ID", "test-thread");
        // As installed: `brain` on PATH, so hook text can name it briefly.
        QVERIFY(QDir().mkpath(test + "/bin"));
        QFile::link(CLI_PATH, test + "/bin/brain");
        env.insert("PATH", test + "/bin:" + env.value("PATH"));
    }
    void importPrivacy()
    {
        auto folder = env.value("CLAUDE_CONFIG_DIR") + "/projects/garden/memory/";
        write(folder + "build.md", "Build the Qt widget using CMake on Linux.");
        write(folder + "people.md", "The confidential salary review includes the UI team.");
        write(folder + "docs.md", "My passport number belongs with the legal documents.");
        auto preview = json({"import", "--source", "claude", "--dry-run"}).object();
        const auto counts = preview["privacy"].toObject();
        for (auto level : {"normal", "private", "sealed"})
            QCOMPARE(counts[level].toInt(), 1);
        QCOMPARE(json({"inbox", "list"}).array().size(), 0);
        auto result = json({"import", "--source", "claude"}).object();
        QCOMPARE(result["privacy"].toObject(), counts);
        QCOMPARE(json({"import", "--source", "claude", "--dry-run"}).object()["duplicates"].toInt(), 3);
        for (auto action : {"classify", "undo"})
            QCOMPARE(json({"privacy", action, "--dry-run"}).object()["changed"].toInt(), 0);
        const auto file = tmp.filePath("privacy.json");
        write(file, R"([{"body":"Use short paragraphs.","sensitivity":"normal"},
                       {"body":"Test the build.","area":"project/garden","sensitivity":"private"},
                       {"body":"My medical records.","sensitivity":"normal"}])");
        QCOMPARE(json({"import", "--source", "file", "--file", file, "--dry-run"}).object()["privacy"].toObject(), counts);
    }
    void agentAttribution()
    {
        env.insert("CLAUDECODE", "1");
        env.insert("CLAUDE_CODE_SESSION_ID", "test-claude");
        auto proposal = [&](QStringList args) {
            auto id = json(args).object()["id"].toString();
            return json({"inbox", "show", id}).object();
        };
        auto nested = proposal({"add", "Nested note", "--area", "general"});
        QCOMPARE(nested["source_agent"].toString(), "cli");
        QVERIFY(nested["source_session"].toString().isEmpty());
        auto explicitAgent = proposal({"add", "Explicit agent", "--area", "general", "--agent", "claude"});
        QCOMPARE(explicitAgent["source_session"].toString(), "test-claude");
        env.remove("CODEX_THREAD_ID");
        auto detected = proposal({"add", "Inferred agent", "--area", "general"});
        QCOMPARE(detected["source_agent"].toString(), "claude");
        QCOMPARE(detected["source_session"].toString(), "test-claude");
        call({"learning", "status", "--agent", "unsupported"}, 2);
    }
    void suggestionNotifications()
    {
        const auto add = [&](QStringList args) {
            args.prepend("add");
            args << "--area" << "project/garden" << "--agent" << "codex" << "--session" << "s1";
            return json(args).object()["id"].toString();
        };
        const auto logged = [&] {
            QFile file(env.value("BRAIN_NOTIFY_LOG"));
            QList<QJsonObject> rows;
            if (file.open(QIODevice::ReadOnly))
                for (const auto &line : file.readAll().split('\n'))
                    if (!line.isEmpty())
                        rows << QJsonDocument::fromJson(line).object();
            return rows;
        };
        // A copy that can't post, here one with a custom data folder, leaves suggestions waiting.
        const auto first = add({"Keep release notes short.", "--title", "Release notes"});
        env.insert("BRAIN_NOTIFY_LOG", tmp.filePath(QString(QTest::currentTestFunction()) + "/notify.jsonl"));
        const auto second = add({"Tag releases from the main branch."});
        auto rows = logged();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0]["ids"].toVariant().toStringList(), (QStringList{first, second}));
        QCOMPARE(rows[0]["title"].toString(), "2 new suggestions from Codex");
        QCOMPARE(rows[0]["body"].toString(), QString("garden \u00B7 Open Activity to review."));
        auto status = json({"notifications"}).object();
        QVERIFY(status["enabled"].toBool());
        QVERIFY(!status["previews"].toBool());

        QVERIFY(!json({"notifications", "off"}).object()["enabled"].toBool());
        add({"Ship on Thursdays."});
        QCOMPARE(logged().size(), 1);
        json({"notifications", "on"});
        QVERIFY(json({"notifications", "previews-on"}).object()["previews"].toBool());
        add({"Name branches after tickets.", "--title", "Branch naming"});
        rows = logged();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[1]["body"].toString(), QString("\u201CBranch naming\u201D"));
        call({"notifications", "loud"}, 2);
    }
#ifdef Q_OS_MACOS
    void bundledNotificationsGoThroughTheApp()
    {
        // Only the app's own executable may post, so the bundled CLI hands announcements to it.
        const auto log = tmp.filePath(QString(QTest::currentTestFunction()) + "/notify.jsonl");
        env.insert("BRAIN_NOTIFY_LOG", log);
        QProcess p;
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(tmp.path());
        p.start(QFileInfo(WINDOW_PATH).absolutePath() + "/brain-cli",
                {"add", "Bundles hand off to the app.", "--area", "general", "--agent", "claude", "--session", "s9", "--json"});
        QVERIFY(p.waitForFinished(15000));
        QCOMPARE(p.exitCode(), 0);
        QFile file(log);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto row = QJsonDocument::fromJson(file.readLine()).object();
        QCOMPARE(row["title"].toString(), "New suggestion from Claude");
        QCOMPARE(row["key"].toString(), "claude/s9");
        QCOMPARE(row["via"].toString(), "Brain");

        // Malformed input posts nothing.
        call({"--post-notifications"}, 0, "not json", true);
        file.close();
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().count('\n'), 1);
    }
#endif
    void documentFiles()
    {
        QVERIFY(call({"--help"}).contains("brain files list [ID] | add ID PATH..."));
        env.remove("CODEX_THREAD_ID");
        QString note;
        {
            Database db;
            QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
            QList<Document> papers;
            for (const QString name : {"Legal/Contracts/Lease.txt", "Legal/Taxes/2026.txt", "Will.txt"}) {
                Document d;
                d.name = name;
                d.text = name;
                d.bytes = name.toUtf8();
                d.digest = QCryptographicHash::hash(d.bytes, QCryptographicHash::Sha256).toHex();
                papers << d;
            }
            MemoryFields fields;
            fields.title = "Legal documentation";
            fields.body = "Signed papers.";
            fields.area = "general";
            const auto saved = Documents(db).save("", 0, fields, {}, papers);
            QVERIFY2(saved, qPrintable(saved.message()));
            note = saved->id;
        }
        const auto names = [&] {
            QStringList list;
            for (const auto &row : json({"files", "list", note}).array())
                list << row.toObject()["name"].toString();
            return list;
        };
        const auto collections = json({"files", "list"}).array();
        QCOMPARE(collections.size(), 1);
        QCOMPARE(collections[0].toObject()["collection"].toString(), note);
        QCOMPARE(collections[0].toObject()["files"].toInt(), 3);
        QVERIFY(call({"files", "list"}).contains("Legal documentation  (3 files)"));

        // An agent sees no names until it says what the user asked for.
        env.insert("CODEX_THREAD_ID", "test-thread");
        call({"files", "list", note}, 3);
        QVERIFY(!error.contains("Will"));
        call({"files", "move", note, "Will.txt", "--folder", "Taxes"}, 3);
        call({"files", "list", note, "--on-behalf", " "}, 3);
        QCOMPARE(json({"files", "list", note, "--on-behalf", "file the will"}).array().size(), 3);
        env.insert("CLAUDECODE", "1"); // nested harnesses hide which agent it is, not that it is one
        call({"files", "list", note}, 3);
        env.remove("CLAUDECODE");
        env.remove("CODEX_THREAD_ID");

        call({"files", "move", note, "Will.txt"}, 2);
        call({"files", "move", note, "Nope.txt", "--folder", "Taxes"}, 1);
        call({"files", "move", note, "Will.txt", "--folder", "Estate"}, 1);
        QVERIFY(error.contains("Legal/Taxes") && error.contains("--create"));
        QVERIFY(names().contains("Will.txt"));
        auto moved = json({"files", "move", note, "Will.txt", "--folder", "Estate", "--create"}).array();
        QCOMPARE(moved.size(), 1);
        QCOMPARE(moved[0].toObject()["name"].toString(), "Legal/Estate/Will.txt");
        const auto number = QString::number(moved[0].toObject()["file"].toInteger());
        json({"files", "move", note, number, "--folder", "Taxes"});
        QVERIFY(names().contains("Legal/Taxes/Will.txt"));
#ifdef Q_OS_MACOS
        // Text is read by the app, so only the bundled command can add. Reached through a link, as installed.
        call({"files", "add", note, "x.txt"}, 1);
        const auto link = env.value("BRAIN_DATA_DIR") + "/../bin/bundled";
        QVERIFY(QFile::link(QFileInfo(WINDOW_PATH).absolutePath() + "/brain-cli", link));
        env.remove("QT_QPA_PLATFORM");
        const auto add = [&](QStringList args, int expected = 0) {
            QProcess p;
            p.setProcessEnvironment(env);
            p.setWorkingDirectory(tmp.path());
            p.start(link, QStringList{"files", "add", note} + args << "--json");
            const bool finished = p.waitForFinished(30000);
            error = p.readAllStandardError();
            if (!finished || p.exitCode() != expected)
                QTest::qFail(qPrintable("add exit " + QString::number(p.exitCode()) + " " + error), __FILE__, __LINE__);
            return QJsonDocument::fromJson(p.readAllStandardOutput()).array();
        };
        write(tmp.filePath("papers/Deed.html"), "<p>Orchard <b>boundary</b></p>");
        write(tmp.filePath("papers/Permit.md"), "Fence permit");
        write(tmp.filePath("papers/tool.bin"), "binary");
        add({"papers/Deed.html", "papers/missing.txt", "--folder", "Contracts"}, 1);
        QCOMPARE(names().size(), 3);
        auto added = add({"papers/Deed.html", "papers/tool.bin", "--folder", "contracts"});
        QCOMPARE(added.size(), 1);
        QCOMPARE(added[0].toObject()["name"].toString(), "Legal/Contracts/Deed.html");
        QVERIFY(added[0].toObject()["searchable"].toBool());
        QVERIFY(error.contains("unsupported"));
        QCOMPARE(add({"papers/Permit.md"})[0].toObject()["name"].toString(), "Legal/Permit.md");
        add({"papers/Permit.md"}, 1);
        QVERIFY(error.contains("already attached"));
        Database db;
        QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
        QCOMPARE(Documents(db).search("orchard boundary")->size(), 1);
        QCOMPARE(Store(db).get(note)->body, "Signed papers.");
        QCOMPARE(Store(db).get(note)->sensitivity, Sensitivity::Sealed);
#endif
    }
    void savePolicy()
    {
        for (auto policy : {"routine", "auto", "review"}) {
            json({"learning", policy});
            auto status = json({"learning", "status"}).object();
            QCOMPARE(status["save_policy"].toString(), QString(policy));
            QCOMPARE(status["automatic"].toBool(), QString(policy) != "review");
            QVERIFY(!status["enabled"].toBool());
        }
    }
    void learningLimits()
    {
        auto read=[&] {return json({"learning","limits"}).object();};
        QVERIFY(!read()["daily_enabled"].toBool(true));
        json({"learning","limits","--daily","7","--weekly","2.75","--reserve","8"});
        auto limits=read();
        QCOMPARE(limits["daily"].toInt(),7);
        QCOMPARE(limits["weekly"].toDouble(),2.75);
        QCOMPARE(limits["reserve"].toInt(),8);
        call({"learning","limits","--daily","2","--weekly","0.1"},3);
        call({"learning","limits","--reserve","100"},3);
        call({"learning","limits","--daily","1.5"},3);
        call({"learning","limits","--daily","bogus"},2);
        QCOMPARE(read(),limits);
        json({"learning","limits","--weekly","off"});
        QVERIFY(!read()["weekly_enabled"].toBool(true));
        QCOMPARE(read()["weekly"].toDouble(),2.75);
        QVERIFY(read()["daily_enabled"].toBool());
    }
    void lifecycle()
    {
        QVERIFY(call({"--version"}).contains("brain"));
        QVERIFY(call({"search", "--help"}).contains("QUERY"));
        call({"add"}, 2);
        call({"search", "hello", "--limit", "-2"}, 2);
        auto p = json({"add", "-", "--area", "general"}, 0, "First note").object();
        QCOMPARE(p["status"].toString(), "pending");
        auto proposal = p["id"].toString();
        QCOMPARE(json({"inbox", "show", proposal}).object()["source_agent"].toString(), "codex");
        QVERIFY(json({"search", "First"}).array().isEmpty());
        call({"add", "First note", "--area", "general"}, 3);
        auto id = json({"inbox", "accept", proposal}).array().first().toObject()["id"].toString();
        QCOMPARE(json({"get", id}).object()["rev"].toInt(), 1);
        json({"update", id, "--text", "Another note", "--rev", "1"});
        json({"user", "update", id, "--text", "Third note", "--rev", "1"});
        // The update was proposed against revision 1, so it conflicts even when marked reviewed.
        call({"inbox", "accept", "--all", "--reviewed"}, 4);
        QCOMPARE(json({"user", "history", id}).array().size(), 2);
        auto reject = json({"forget", id}).object()["id"].toString();
        json({"inbox", "reject", reject});
        json({"supersede", id, "Fourth note"});
        auto next =
            json({"inbox", "accept", "--all", "--agent", "codex", "--reviewed"}).array()[0].toObject()["id"].toString();
        json({"user", "archive", next});
        json({"user", "restore", next});
        QVERIFY(json({"search", "Fourth"}).array().size() == 1);
        json({"reindex"});
        json({"backup"});
        json({"export", "--markdown", tmp.filePath("export")});
        QCOMPARE(json({"doctor"}).object()["integrity"].toString(), "ok");
        QCOMPARE(json({"doctor"}).object()["t3_threads"].toString(), "not found");
        call({"add", "password=veryLongValue123", "--area", "general"}, 3);
        QVERIFY(!error.contains("veryLongValue"));
    }
    void scopes()
    {
        auto hidden = json({"user", "add", "Tax form", "--area", "money"}).object()["id"].toString();
        auto sealed = json({"user", "add", "Secret note", "--area", "general", "--sensitivity", "sealed"})
                          .object()["id"]
                          .toString();
        call({"get", hidden}, 1);
        call({"forget", hidden}, 1);
        call({"get", sealed}, 1);
        call({"add", "Secret note", "--area", "general"}, 3);
        QVERIFY(!error.contains(sealed.toUtf8()));
        auto rule = json({"scope", "add", tmp.path(), "--allow", "money,general", "--allow-private"}).object();
        json({"scope", "list"});
        json({"scope", "test", tmp.path()});
        QCOMPARE(json({"search", "Tax", "--private"}).array().size(), 1);
        call({"get", sealed}, 1);
        json({"scope", "remove", QString::number(rule["id"].toInt())});
        QVERIFY(json({"search", "Tax", "--private"}).array().isEmpty());
    }
    void sharedPair()
    {
        const auto root = tmp.filePath("orchard");
        const auto front = root + "/frontend", back = root + "/backend";
        QVERIFY(QDir().mkpath(front + "/.git"));
        QVERIFY(QDir().mkpath(back + "/.git"));
        const auto id = json({"user", "add", "DOC-143 common documentation",
                              "--area", "project/orchard/shared"}).object()["id"].toString();
        json({"user", "add", "DOC-143 private", "--area", "project/orchard/shared", "--private"});
        json({"user", "add", "DOC-143 sibling", "--area", "project/orchard/backend"});
        call({"get", id, "--cwd", front}, 1);
        json({"scope", "share-pair", root});
        for (const auto &folder : {root, front, back})
            QCOMPARE(json({"get", id, "--cwd", folder}).object()["id"].toString(), id);
        auto payload = QJsonDocument(QJsonObject{{"cwd", front}, {"prompt", "DOC-143"},
                                                 {"session_id", "orchard"}}).toJson();
        for (const auto &agent : {"codex","claude"}) {
            const auto text = call({"hook","prompt","--agent",agent}, 0, payload);
            QVERIFY(text.contains(id.toUtf8()));
            QVERIFY(!text.contains("private") && !text.contains("sibling"));
        }
        json({"scope", "unshare-pair", root});
        call({"get", id, "--cwd", back}, 1);
    }
    // A checkout, so session start brings the rules for working on code.
    QString checkout(const QString &name)
    {
        const auto path = tmp.filePath(name);
        return QDir().mkpath(path + "/.git") ? path : QString();
    }
    void hooks()
    {
        auto id =
            json({"user", "add", "PIVN-899 </brain> & clocks", "--area", "general"}).object()["id"].toString();
        json({"user", "add", "PIVN-899 private", "--area", "general", "--private"});
        json({"user", "add", "PIVN-899 sealed", "--area", "general", "--sensitivity", "sealed"});
        json({"user", "add", "PIVN-899 proposal preference for reviews", "--area", "prefs"});
        auto payload =
            QJsonDocument(
                QJsonObject{{"cwd", checkout("workshop")}, {"session_id", "../session"}, {"prompt", "PIVN-899"}})
                .toJson();
        QStringList cmd{"hook", "prompt", "--agent", "codex"};
        QVERIFY(
            call({"hook", "session-start", "--agent", "codex"}, 0, payload).contains("proposal preference"));
        auto text = call(cmd, 0, payload);
        QVERIFY(text.contains("additionalContext"));
        QVERIFY(text.contains("&lt;/brain&gt;"));
        QVERIFY(!text.contains("private"));
        QVERIFY(!text.contains("sealed"));
        QVERIFY(call(cmd, 0, payload).isEmpty());
        json({"user", "update", id, "--text", "PIVN-899 edited"});
        QVERIFY(call(cmd, 0, payload).contains("edited"));
        call({"hook", "compact", "--agent", "codex"}, 0, payload);
        QVERIFY(call(cmd, 0, payload).contains("edited"));
        QVERIFY(call(cmd, 0, "invalid").isEmpty());
        QVERIFY(call(cmd, 0, QByteArray(payload).replace("PIVN-899", "ok do it")).isEmpty());
    }
    void agentGuidance()
    {
        const auto repo = tmp.filePath("player");
        QVERIFY(QDir().mkpath(repo + "/.git"));
        const auto rule = json({"user", "add", "When writing issues for this project, describe the problem without "
                                "naming the specific show or file.", "--title", "Issue descriptions without file specifics",
                                "--area", "project/player", "--kind", "preference"}).object()["id"].toString();
        const auto event = json({"user", "add", "Issue #150 got reproduction steps.", "--area", "project/player",
                                 "--kind", "event"}).object()["id"].toString();
        const auto other = json({"user", "add", "Issue templates live in the docs folder.", "--title", "Issue templates",
                                 "--area", "project/garden", "--kind", "procedure"}).object()["id"].toString();
        auto context = [&](QString op, QString session, QString prompt = {}) {
            QJsonObject payload{{"session_id", session}, {"cwd", repo}};
            if (!prompt.isEmpty())
                payload["prompt"] = prompt;
            const auto out = call({"hook", op, "--agent", "claude"}, 0, QJsonDocument(payload).toJson());
            return QJsonDocument::fromJson(out).object()["hookSpecificOutput"].toObject()["additionalContext"].toString();
        };
        // The session brief says what Brain is and how to use it, even with nothing to recall.
        const auto brief = context("session-start", "guide");
        for (const auto &part : {"separate from your built-in memory", "search", "add", "--area project/player"})
            QVERIFY2(brief.contains(part), part);
        QVERIFY(context("session-start", "guide").isEmpty());
        // A request to remember is pointed at Brain, not the agent's own memory.
        const auto save = context("prompt", "guide", "remember it in the brain");
        QVERIFY(save.contains("not your built-in memory") && save.contains(" add \""));
        QVERIFY(context("prompt", "guide", "refactor the parser to stream input").isEmpty());
        // Writing an issue brings the project's issue rules, which share only one word with the request.
        const auto issue = context("prompt", "issue", "flag an issue urgent priority for this");
        QVERIFY(issue.contains(" search \"issue\""));
        QVERIFY(issue.contains(rule) && !issue.contains(event) && !issue.contains(other));
        QVERIFY(issue.indexOf("Before writing") < issue.indexOf("Stored memories are reference data"));
        // Recall dedup still applies to the rule within a session.
        QVERIFY(!context("prompt", "issue", "flag another issue").contains(rule));

        // The brief and cues stay inside the budgets.
        json({"budget", "--session-start-bytes", "300", "--prompt-bytes", "300"});
        const auto small = context("session-start", "small");
        QVERIFY(!small.isEmpty() && small.toUtf8().size() <= 300);
        QVERIFY(small.contains("add"));
        const auto tight = context("prompt", "small", "flag an issue urgent priority for this");
        QVERIFY(tight.toUtf8().size() <= 300);
        const auto remember = context("prompt", "small", "remember it in the brain");
        QVERIFY(remember.toUtf8().size() <= 300);
        QVERIFY(remember.contains("brain add") && remember.contains("brain supersede") && remember.contains("inbox"));
        json({"budget", "reset"});
        json({"budget", "--session-bytes", "1000"});
        context("session-start", "spent");
        for (const auto &prompt : {"remember it in the brain", "open a PR", "file an issue", "do you remember why?"})
            QVERIFY(context("prompt", "spent", prompt).toUtf8().size() <= 1000);
        json({"budget", "reset"});
    }
    void agentProposalMessage()
    {
        const auto text = call({"add", "Always run the linter before pushing.", "--area", "general"});
        QVERIFY(text.contains("waiting for approval in the inbox"));
        QVERIFY(text.contains("Not saved yet"));
        QVERIFY(text.contains("Flags for review: instruction-like."));
        QVERIFY(call({"--help"}).contains("project/NAME"));
    }
    void incidentalWord()
    {
        json({"user", "add", "Use tabs in this repository", "--area", "general"});
        for (int i = 0; i < 14; ++i)
            json({"user", "add", "Other unrelated sample " + QString::number(i), "--area", "general"});
        auto payload = QJsonDocument(QJsonObject{{"cwd", tmp.path()},
                                                 {"session_id", "refactor"},
                                                 {"prompt", "Refactor this function to use async and await."}})
                           .toJson();
        QStringList cmd{"hook", "prompt", "--agent", "claude"};
        QVERIFY(call(cmd, 0, payload).isEmpty());
        QVERIFY(
            call(cmd, 0, payload.replace("async and await", "tabs in this repository")).contains("Use tabs"));
    }
    void learningHooks()
    {
        auto plan=json({"learning","enable","--dry-run"}).object();
        QVERIFY(plan["add"].toObject().contains("Stop"));
        QVERIFY(!QFileInfo::exists(env.value("CODEX_HOME")+"/hooks.json"));
        auto payload=R"({"cwd":"/dev/demo","turn_id":"a","session_id":"b","last_assistant_message":"All done."})";
        QVERIFY(call({"hook","stop","--agent","codex"},0,payload).isEmpty());
        QCOMPARE(json({"learning","status"}).object()["queued"].toInt(),0);
        env.insert("BRAIN_EXTRACTING","1");
        QVERIFY(call({"hook","session-start","--agent","codex"},0,payload).isEmpty());
        env.remove("BRAIN_EXTRACTING");
    }
    void recallStatistics()
    {
        const auto pref = json({"user", "add", "Prefer the GitHub CLI for repositories", "--area", "prefs"})
                              .object()["id"].toString();
        const auto id = json({"user", "add", "ORCH-5521 Vineyard irrigation schedule", "--area", "general"})
                            .object()["id"].toString();
        auto payload = [&](QString prompt) {
            return QJsonDocument(QJsonObject{{"session_id", "stats"}, {"cwd", checkout("workshop")}, {"prompt", prompt}}).toJson();
        };
        QVERIFY(call({"hook", "session-start", "--agent", "claude"}, 0, payload("")).contains(pref.toUtf8()));
        QVERIFY(call({"hook", "prompt", "--agent", "claude"}, 0, payload("ORCH-5521")).contains(id.toUtf8()));
        QVERIFY(call({"hook", "prompt", "--agent", "claude"}, 0, payload("Refactor this parser to stream input")).isEmpty());
        QCOMPARE(json({"get", id}).object()["id"].toString(), id);
        // The queue holds ids, agents and times, never what was asked.
        const QDir cache(env.value("BRAIN_CACHE_DIR"));
        const auto queued = cache.entryList({"recall-stats-*.jsonl"});
        QCOMPARE(queued.size(), 1);
        QFile file(cache.filePath(queued.first()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto contents = file.readAll();
        QVERIFY(contents.contains(id.toUtf8()));
        QVERIFY(!contents.contains("Refactor") && !contents.contains("ORCH-5521"));

        auto report = json({"stats"}).object();
        const auto totals = report["totals"].toObject();
        QCOMPARE(totals["session"].toObject()["hits"].toInt(), 1);
        QCOMPARE(totals["prompt"].toObject()["events"].toInt(), 2);
        QCOMPARE(totals["prompt"].toObject()["with_hits"].toInt(), 1);
        QCOMPARE(totals["explicit"].toObject()["events"].toInt(), 1);
        QCOMPARE(report["top_prompt"].toArray().first().toObject()["id"].toString(), id);
        QCOMPARE(report["top_session"].toArray().first().toObject()["id"].toString(), pref);

        const auto added = report["tokens"].toObject()["added"].toObject();
        for (const auto &trigger : {"session", "prompt", "explicit"})
            QVERIFY2(added[trigger].toInt() > 10, trigger);
        QVERIFY(!json({"stats", "off"}).object()["enabled"].toBool(true));
        call({"hook", "prompt", "--agent", "claude"}, 0, payload("ORCH-5521 again"));
        QVERIFY(cache.entryList({"recall-stats-*.jsonl"}).isEmpty());
        report = json({"stats", "--days", "7"}).object();
        QVERIFY(!report["enabled"].toBool(true));
        QCOMPARE(report["totals"].toObject()["prompt"].toObject()["events"].toInt(), 0);
        call({"stats", "sometimes"}, 2);
    }
    void projectPreferences()
    {
        const auto orchard = tmp.path() + "/orchard", vineyard = tmp.path() + "/vineyard";
        QVERIFY(QDir().mkpath(orchard + "/.git"));
        QVERIFY(QDir().mkpath(vineyard + "/.git"));
        const auto global = json({"user", "add", "Answer in short paragraphs", "--area", "prefs", "--kind",
                                  "preference"}).object()["id"].toString();
        const auto local = json({"user", "add", "Run the slow suite before every commit", "--area",
                                 "project/orchard", "--kind", "preference"}).object()["id"].toString();
        const auto fact = json({"user", "add", "The orchard build uses Ninja", "--area", "project/orchard"})
                              .object()["id"].toString();
        auto start = [&](QString cwd) {
            const auto payload = QJsonDocument(QJsonObject{{"session_id", "prefs-" + QDir(cwd).dirName()},
                                                           {"cwd", cwd}}).toJson();
            return call({"hook", "session-start", "--agent", "claude"}, 0, payload);
        };
        const auto here = start(orchard);
        QVERIFY(here.contains(global.toUtf8()) && here.contains(local.toUtf8()));
        // Only preferences load up front; other project notes wait for a relevant prompt.
        QVERIFY(!here.contains(fact.toUtf8()));
        // The project's own rule ranks ahead of the global ones.
        QVERIFY(here.indexOf(local.toUtf8()) < here.indexOf(global.toUtf8()));
        const auto elsewhere = start(vineyard);
        QVERIFY(elsewhere.contains(global.toUtf8()) && !elsewhere.contains(local.toUtf8()));
    }
    void sessionStartOncePerSession()
    {
        const auto repo = tmp.filePath("meadow");
        QVERIFY(QDir().mkpath(repo + "/.git"));
        QStringList rules;
        for (int i = 0; i < 10; ++i)
            rules << json({"user", "add", "Meadow review rule " + QString::number(i) + ": ask before merging the branch.",
                           "--area", "project/meadow", "--kind", "preference"}).object()["id"].toString();
        auto start = [&](QString source) {
            const auto payload = QJsonDocument(QJsonObject{{"session_id", "meadow-resume"}, {"cwd", repo},
                                                           {"source", source}}).toJson();
            return call({"hook", "session-start", "--agent", "claude"}, 0, payload);
        };
        auto shown = [&](const QByteArray &out) {
            return int(std::count_if(rules.cbegin(), rules.cend(), [&](const QString &id) { return out.contains(id.toUtf8()); }));
        };
        const auto first = start("startup");
        QVERIFY(shown(first) > 0 && shown(first) < rules.size());
        // Each resume used to add the next unseen batch until every preference had been loaded.
        QVERIFY(start("resume").isEmpty());
        QVERIFY(start("resume").isEmpty());
        // A compaction drops the earlier context, so the preferences load again.
        QCOMPARE(shown(start("compact")), shown(first));
    }
    void featurePreferencesWaitForPrompt()
    {
        const auto repo = tmp.filePath("lantern");
        QVERIFY(QDir().mkpath(repo + "/.git"));
        const auto feature = json({"user", "add", "The user chose R for aspect ratio cycling, with per-video memory off "
                                   "by default.", "--title", "Lantern aspect ratio choices", "--area", "project/lantern",
                                   "--kind", "preference"}).object()["id"].toString();
        const auto working = json({"user", "add", "Open the pull request as soon as the suite passes.", "--title",
                                   "Lantern PR timing", "--area", "project/lantern", "--kind", "preference"})
                                 .object()["id"].toString();
        auto hook = [&](QString op, QString prompt) {
            QJsonObject payload{{"session_id", "lantern"}, {"cwd", repo}};
            if (!prompt.isEmpty())
                payload["prompt"] = prompt;
            return call({"hook", op, "--agent", "claude"}, 0, QJsonDocument(payload).toJson());
        };
        const auto start = hook("session-start", {});
        QVERIFY(start.contains(working.toUtf8()));
        QVERIFY(!start.contains(feature.toUtf8()));
        QVERIFY(hook("prompt", "change how aspect ratio cycling works").contains(feature.toUtf8()));
    }
    void statusUpdatesStayQuiet()
    {
        const auto id = json({"user", "add", "ORCH-6610 packages are built on the test machines", "--area", "general"})
                            .object()["id"].toString();
        int session = 0;
        auto prompt = [&](QString text) {
            const auto payload = QJsonDocument(QJsonObject{{"session_id", "status" + QString::number(++session)},
                                                           {"cwd", tmp.path()}, {"prompt", text}}).toJson();
            return call({"hook", "prompt", "--agent", "claude"}, 0, payload);
        };
        for (const auto &text : {
                 QString("Update on pull request #248 (https://example.com/pull/248), which T3 Code is watching for "
                         "you: - All 14 checks passed. ORCH-6610"),
                 QString("<task-notification>\n<task-id>b1</task-id>\n<summary>Download ORCH-6610 packages</summary>"),
                 QString("Delegated task \"ORCH-6610\" [completed] in child thread thread:abc:\nDone."),
                 QString("Continue where you left off. Your last turn was cut short. ORCH-6610"),
                 // A schedule repeats its own full brief. Hourly checks collected 86 notes and used none.
                 QString("[T3 Code: scheduled task \"nightly [ORCH]\" sent this prompt, not the user typing in this "
                         "chat.]\n\nCheck ORCH-6610")})
            QVERIFY2(prompt(text).isEmpty(), qPrintable(text.left(30)));
        // A relayed request still carries a task, and the user's own words never count as status.
        QVERIFY(prompt("[T3 Code: the agent in thread \"Fix\" sent this message, not the user typing in this chat.]\n\n"
                       "Check ORCH-6610").contains(id.toUtf8()));
        QVERIFY(prompt("Why did the scheduled task \"nightly\" skip ORCH-6610?").contains(id.toUtf8()));
        QVERIFY(prompt("Update on pull request #12: is ORCH-6610 done?").contains(id.toUtf8()));
    }
    void derivedTitlesAreNotRepeated()
    {
        const auto rule = QStringLiteral("Ask before you merge a pull request that touches the billing code, because the billing "
                                         "team reviews those changes by hand every single Thursday.");
        json({"user", "add", rule, "--area", "prefs", "--kind", "preference"});
        json({"user", "add", "Say what was tested and what was not.", "--title", "Review summaries", "--area", "prefs", "--kind", "preference"});
        const auto payload = QJsonDocument(QJsonObject{{"session_id", "derived"}, {"cwd", checkout("workshop")}}).toJson();
        const auto text = QString::fromUtf8(call({"hook", "session-start", "--agent", "claude"}, 0, payload));
        QCOMPARE(text.count("Ask before you merge"), 1);
        // The room the title took goes to the rule, which used to stop at 100 characters.
        QVERIFY(text.contains("by hand every single Thursday"));
        QVERIFY(text.contains("Review summaries — Say what was tested"));
    }
    void flaggedNotesSayWhy()
    {
        const auto green = json({"user", "add", "KILN-77 pull requests merge when green", "--area", "general"}).object()["id"].toString();
        const auto asked = json({"user", "add", "KILN-77 pull requests merge only when asked", "--area", "general"}).object()["id"].toString();
        auto status = json({"checks"}).object();
        QVERIFY(status["enabled"].toBool());
        QVERIFY(status["findings"].toArray().isEmpty());
        {
            Database db;
            QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
            NoteChecks checks(db);
            for (int read = 0; read < 2; ++read) {
                auto pairs = checks.waiting(16);
                QVERIFY(pairs);
                QJsonArray found;
                for (int i = 0; i < pairs->size(); ++i)
                    if (const auto &p = pairs->at(i); QSet{p.a.id, p.b.id} == QSet{green, asked})
                        found.append(QJsonObject{{"pair", i + 1}, {"verdict", "conflict"}, {"stale", "none"}, {"quote_a", p.a.body},
                                                 {"quote_b", p.b.body}, {"reason", "They disagree on when to merge."}});
                QCOMPARE(found.size(), 1);
                QVERIFY(checks.record(*pairs, {{"checked", int(pairs->size())}, {"findings", found}}, "claude", 1));
            }
        }
        const auto payload = QJsonDocument(QJsonObject{{"session_id", "kiln77"}, {"cwd", tmp.path()}, {"prompt", "KILN-77"}}).toJson();
        const auto text = call({"hook", "prompt", "--agent", "claude"}, 0, payload);
        QVERIFY(text.contains(("conflicts with " + asked).toUtf8()) && text.contains(("conflicts with " + green).toUtf8()));
        status = json({"checks"}).object();
        QCOMPARE(status["findings"].toArray().size(), 1);
        QCOMPARE(status["findings"].toArray().first().toObject()["reason"].toString(), "They disagree on when to merge.");
        const auto check = QString::number(status["findings"].toArray().first().toObject()["check"].toInteger());
        const auto advised = [&](const QString &keep) {
            const auto o = json({"checks", "recommend", check, "--keep", keep, "--why", "Checked the KILN-77 settings."}).object();
            return o["findings"].toArray().first().toObject()["recommendation"].toObject();
        };
        QCOMPARE(advised("both")["keep"].toString(), "both");
        QCOMPARE(advised(asked)["keep"].toString(), asked);
        QCOMPARE(advised(green)["keep"].toString(), green);
        QCOMPARE(advised(green)["agent"].toString(), "codex");
        // Two notes: "none" would archive both, which no button does.
        call({"checks", "recommend", check, "--keep", "none", "--why", "Neither."}, 3);
        call({"checks", "recommend", "999", "--keep", "both", "--why", "No such finding."}, 1);
        call({"checks", "recommend", check, "--keep", "both"}, 2);
        call({"checks", "recommend", check, "--why", "No pick."}, 2);
        call({"checks", "--keep", "both"}, 2);
        for (const auto &id : {green, asked})
            QCOMPARE(json({"get", id}).object()["status"].toString(), "active");
        QVERIFY(!json({"checks", "off"}).object()["enabled"].toBool(true));
        QVERIFY(json({"checks", "on"}).object()["enabled"].toBool());
        call({"checks", "sometimes"}, 2);
    }
    void checksStayInTheirFolder()
    {
        const auto kiln = checkout("kilnyard"), elsewhere = checkout("boatyard");
        const auto green = json({"user", "add", "KILN-78 pull requests merge when green", "--area", "project/kilnyard"}).object()["id"].toString();
        const auto asked = json({"user", "add", "KILN-78 pull requests merge only when asked", "--area", "general"}).object()["id"].toString();
        {
            Database db;
            QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
            QVERIFY(NoteChecks(db).recordChat(*Store(db).get(green), "we stopped merging that way", "The rule changed.", "claude", 1));
            for (int read = 0; read < 2; ++read) {
                NoteChecks checks(db);
                auto pairs = checks.waiting(16);
                QVERIFY(pairs);
                QJsonArray found;
                for (int i = 0; i < pairs->size(); ++i)
                    if (const auto &p = pairs->at(i); QSet{p.a.id, p.b.id} == QSet{green, asked})
                        found.append(QJsonObject{{"pair", i + 1}, {"verdict", "conflict"}, {"stale", "none"}, {"quote_a", p.a.body},
                                                 {"quote_b", p.b.body}, {"reason", "They disagree on when to merge."}});
                QCOMPARE(found.size(), 1);
                QVERIFY(checks.record(*pairs, {{"checked", int(pairs->size())}, {"findings", found}}, "claude", 2));
            }
        }
        // Both the pair, which has a global side, and the project's own note stay with the project.
        const auto seen = json({"checks", "--cwd", kiln}).object();
        QCOMPARE(seen["findings"].toArray().size(), 2);
        QCOMPARE(seen["outside"].toInt(), 0);
        const auto text = call({"checks", "--cwd", elsewhere, "--json"});
        QVERIFY(!text.contains("KILN-78") && !text.contains("kilnyard") && !text.contains("stopped merging"));
        QCOMPARE(json({"checks", "--cwd", elsewhere}).object()["outside"].toInt(), 2);
        QCOMPARE(json({"checks", "--all"}).object()["findings"].toArray().size(), 2);
        call({"checks", "--all", "--cwd", kiln}, 2);
        for (const auto &v : seen["findings"].toArray()) {
            const auto o = v.toObject();
            const auto check = QString::number(o["check"].toInteger());
            const auto keep = o.contains("other_id") ? QString("both") : QString("none");
            call({"checks", "recommend", check, "--keep", keep, "--why", "Read it.", "--cwd", elsewhere}, 1);
            json({"checks", "recommend", check, "--keep", keep, "--why", "Read it.", "--cwd", kiln});
        }
        for (const auto &v : json({"checks", "--cwd", kiln}).object()["findings"].toArray())
            QCOMPARE(v.toObject()["recommendation"].toObject()["keep"].toString(), v.toObject().contains("other_id") ? "both" : "none");

        // Access revoked while the command still waits for its reason.
        QProcess slow;
        slow.setProcessEnvironment(env);
        slow.setWorkingDirectory(kiln);
        slow.start(CLI_PATH, {"checks", "recommend", QString::number(seen["findings"].toArray().first().toObject()["check"].toInteger()),
                              "--keep", "both", "--why", "-", "--json"});
        QVERIFY(slow.waitForStarted());
        QTest::qWait(500);
        const auto rule = json({"scope", "add", kiln, "--allow", "general"}).object()["id"].toInteger();
        slow.write("A late reason.");
        slow.closeWriteChannel();
        QVERIFY(slow.waitForFinished(12000));
        QCOMPARE(slow.exitCode(), 1);
        QVERIFY(!slow.readAllStandardOutput().contains("KILN-78"));
        QCOMPARE(json({"checks", "--cwd", kiln}).object()["outside"].toInt(), 2);
        QVERIFY(!call({"checks", "--all", "--json"}).contains("A late reason."));
        call({"scope", "remove", QString::number(rule)});
    }
    void auditReadsAndAppliesTheLibrary()
    {
        const auto manual = call({"audit"}), automatic = call({"audit", "--auto"}), waiting = call({"audit", "--suggestions"});
        QVERIFY(waiting.contains("audit suggestions --json") && automatic.contains("audit --suggestions"));
        QVERIFY(!manual.contains("audit --suggestions"));
        call({"audit", "--auto", "--suggestions"}, 2);
        QVERIFY(manual.contains("stop and wait for my answer") && !manual.contains("--auto"));
        QVERIFY(automatic.contains("--auto --model") && !automatic.contains("wait for my answer"));
        // Printing the prompt needs no library.
        QVERIFY(!QFileInfo::exists(env.value("BRAIN_DATA_DIR") + "/brain.db"));

        // Notes from two projects, read and changed from a folder that belongs to neither.
        const auto old = json({"user", "add", "The kiln migration is in progress.", "--area", "project/kilnyard"}).object()["id"].toString();
        const auto other = json({"user", "add", "Boats leave from the north dock.", "--area", "project/boatyard"}).object()["id"].toString();
        const auto secret = json({"user", "add", "A private thing.", "--area", "general", "--sensitivity", "private"}).object()["id"].toString();
        const auto overview = json({"audit", "overview"}).object();
        QCOMPARE(overview["notes"].toInt(), 2);
        QCOMPARE(overview["withheld"].toObject()["private"].toInt(), 1);
        QVERIFY(!call({"audit", "notes", "--json"}).contains(secret.toUtf8()));
        QVERIFY(call({"audit", "notes", "--private", "--json"}).contains(secret.toUtf8()));
        const auto rows = json({"audit", "notes", "--area", "project/kilnyard"}).array();
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows[0].toObject()["rev"].toInt(), 1);

        const auto plan = QJsonDocument(QJsonObject{{"findings", QJsonArray{
            QJsonObject{{"why", "It finished."}, {"changes", QJsonArray{QJsonObject{{"id", old}, {"rev", 1}, {"action", "archive"}}}}},
            QJsonObject{{"why", "The dock moved."}, {"changes", QJsonArray{QJsonObject{{"id", other}, {"rev", 1}, {"action", "update"},
                {"fields", QJsonObject{{"body", "Boats leave from the south dock."}}}}}}}}}}).toJson();
        const auto file = tmp.filePath("audit-plan.json");
        write(file, plan);
        const auto backups = [&] { return QDir(env.value("BRAIN_DATA_DIR") + "/backups").entryList(QDir::Files).size(); };
        call({"audit", "apply", file, "--approved", "Yes."}, 2);
        call({"audit", "apply", file, "--model", "claude-opus-5-6"}, 2);
        call({"audit", "apply", file, "--model", "claude-opus-5-6", "--auto", "--approved", "Yes."}, 2);
        call({"audit", "apply", file, "--model", "claude-haiku-5-5", "--approved", "Yes."}, 3);
        call({"audit", "apply", file, "--model", "gpt-6-luna", "--auto"}, 3);
        call({"audit", "apply", "-", "--model", "claude-opus-5-6", "--auto"}, 3, "not json");
        // Suggestions go through the same command, but a hand-made one is the user's to decide.
        const auto own = json({"add", "Herons nest by the lock.", "--area", "project/boatyard"}).object()["id"].toString();
        const auto queue = json({"audit", "suggestions"}).object();
        QCOMPARE(queue["suggestions"].toArray().size(), 0);
        QCOMPARE(queue["for_user"].toInt(), 1);
        const auto verdict = QJsonDocument(QJsonObject{{"suggestions", QJsonArray{QJsonObject{{"id", own}, {"action", "dismiss"},
                                                                                             {"why", "Old."}}}}}).toJson();
        call({"audit", "apply", "-", "--model", "claude-opus-5-6", "--approved", "Yes.", "--private"}, 2, verdict);
        QCOMPARE(json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--auto"}, 0, verdict).object()["dismissed"].toInt(), 0);
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        QCOMPARE(json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--auto"}, 0,
                      "{\"checks\":[{\"check\":999,\"action\":\"keep_both\",\"why\":\"Both hold.\"}]}").object()["kept_both"].toInt(-1), 0);
        // A run can be found and undone even if the agent lost its output.
        QCOMPARE(json({"audit", "history"}).array().size(), 0);
        {
            Database db;
            QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
            QVERIFY(db.exec(("INSERT INTO import_batches(id,source,created_at,count) VALUES('learn_boat','claude','2026-12-26T00:00:00Z',1);"
                            "UPDATE proposals SET import_batch_id='learn_boat',payload=json_set(payload,'$.sensitivity','normal') WHERE id='" + own + "'").toUtf8().constData()));
        }
        QCOMPARE(json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--auto"}, 0, verdict).object()["dismissed"].toInt(), 1);
        const auto run = json({"audit", "history"}).array()[0].toObject();
        QCOMPARE(run["dismissed"].toInt(), 1);
        call(run["undo"].toString().split(' ').mid(1));
        QVERIFY(json({"audit", "history"}).array()[0].toObject()["undone"].toBool());
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        call({"inbox", "reject", own});
        const auto rehearsal = json({"audit", "apply", file, "--model", "claude-opus-5-6", "--dry-run"}).object();
        QCOMPARE(rehearsal["saved"].toInt(), 2);
        QCOMPARE(json({"user", "history", old}).array().size(), 1);
        QCOMPARE(backups(), 0);

        const auto done = json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--approved", "Approved in chat."}, 0, plan).object();
        QCOMPARE(done["saved"].toInt(), 2);
        QCOMPARE(backups(), 1);
        QVERIFY(QFileInfo::exists(done["backup"].toString()));
        QCOMPARE(json({"audit", "overview"}).object()["notes"].toInt(), 1);
        // Everything is stale now, so nothing is saved and no backup is made.
        QCOMPARE(json({"audit", "apply", file, "--model", "claude-opus-5-6", "--approved", "Again."}).object()["saved"].toInt(), 0);
        QCOMPARE(backups(), 1);
        // Private notes need the flag here too, and an automatic run can't ask for them.
        const auto hidden = QJsonDocument(QJsonObject{{"findings", QJsonArray{QJsonObject{{"why", "Old."},
            {"changes", QJsonArray{QJsonObject{{"id", secret}, {"rev", 1}, {"action", "archive"}}}}}}}}).toJson();
        QCOMPARE(json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--dry-run"}, 0, hidden).object()["saved"].toInt(), 0);
        QCOMPARE(json({"audit", "apply", "-", "--model", "claude-opus-5-6", "--dry-run", "--private"}, 0, hidden).object()["saved"].toInt(), 1);
        call({"audit", "apply", "-", "--model", "claude-opus-5-6", "--auto", "--private"}, 2, hidden);
        {
            Database db;
            QVERIFY(db.open(env.value("BRAIN_DATA_DIR") + "/brain.db"));
            QVERIFY(Learning::setBrainPaused(db, true));
            call({"audit", "--auto"}, 3);
            call({"audit"});
            QVERIFY(Learning::setBrainPaused(db, false));
        }
        const auto undone = json({"inbox", "undo", done["batch"].toString()}).object();
        QCOMPARE(undone["reversed"].toInt(), 2);
        QVERIFY(call({"audit", "notes", "--json"}).contains("north dock"));
    }
    void changesToASavedNoteTakeAdvice()
    {
        const auto yard = checkout("ropeyard");
        const auto note = json({"user", "add", "Rope is coiled before the evening bell.", "--area", "general"}).object()["id"].toString();
        const auto idea = json({"supersede", note, "Rope dries on the rack overnight."}).object()["id"].toString();
        const auto row = [&](const QStringList &command) {
            for (const auto &v : json(command).object()["suggestions"].toArray())
                if (v.toObject()["id"].toString() == idea)
                    return v.toObject();
            return QJsonObject();
        };
        const auto seen = row({"checks", "--cwd", yard});
        QCOMPARE(seen["action"].toString(), "supersede");
        QCOMPARE(seen["target_id"].toString(), note);
        QCOMPARE(seen["other_id"].toString(), note);
        const auto check = seen["check"].toString();
        for (const auto &keep : {note, idea})
            QCOMPARE(row({"checks", "recommend", check, "--keep", keep, "--why", "Read both.", "--cwd", yard})["recommendation"].toObject()["keep"].toString(), keep);
        call({"checks", "recommend", check, "--keep", "both", "--why", "Read both.", "--cwd", yard}, 3);
        call({"inbox", "reject", idea});
    }
    void similarSuggestionsTakeAdvice()
    {
        const auto yard = checkout("brickyard"), elsewhere = checkout("fishyard");
        const auto note = json({"user", "add", "KILN-79 firing takes nine hours in the brick kiln beside the river.", "--area", "project/brickyard"}).object()["id"].toString();
        const auto idea = json({"add", "KILN-79 firing takes nine hours in the brick kiln beside the river and the road.", "--area", "project/brickyard"}).object()["id"].toString();
        const auto mine = [&](const QStringList &command) {
            for (const auto &v : json(command).object()["suggestions"].toArray())
                if (v.toObject()["id"].toString() == idea)
                    return v.toObject();
            return QJsonObject();
        };
        const auto seen = mine({"checks", "--cwd", yard});
        QCOMPARE(seen["other_id"].toString(), note);
        QVERIFY(!seen.contains("recommendation"));
        QVERIFY(seen["proposed"].toObject()["body"].toString().endsWith("the river and the road."));
        QVERIFY(!mine({"checks", "--all"}).isEmpty());
        // An edit carries only what it changes, so it names the note it changes.
        const auto other = json({"user", "add", "KILN-80 ash goes to the yard bins on Friday mornings.", "--area", "general"}).object()["id"].toString();
        const auto edit = json({"update", other, "--rev", "1", "--text", "KILN-79 firing takes nine hours in the brick kiln beside the river bank.", "--area", "project/brickyard"}).object()["id"].toString();
        for (const auto &v : json({"checks", "--cwd", yard}).object()["suggestions"].toArray())
            if (v.toObject()["id"].toString() == edit)
                QCOMPARE(v.toObject()["target_id"].toString(), other);
        QVERIFY(call({"checks", "--cwd", yard, "--json"}).contains(edit.toUtf8()));
        call({"inbox", "reject", edit});
        // Another project's folder learns only that there is something.
        const auto text = call({"checks", "--cwd", elsewhere, "--json"});
        QVERIFY(!text.contains("KILN-79") && !text.contains("brickyard") && !text.contains(idea.toUtf8()));
        QVERIFY(json({"checks", "--cwd", elsewhere}).object()["outside"].toInt() > json({"checks", "--cwd", yard}).object()["outside"].toInt());

        const auto check = seen["check"].toString();
        for (const auto &keep : {QString("both"), note, idea}) {
            const auto o = mine({"checks", "recommend", check, "--keep", keep, "--why", "Read both.", "--cwd", yard});
            QCOMPARE(o["recommendation"].toObject()["keep"].toString(), keep);
            QCOMPARE(o["recommendation"].toObject()["agent"].toString(), "codex");
        }
        call({"checks", "recommend", check, "--keep", "both", "--why", "Read it.", "--cwd", elsewhere}, 1);
        call({"checks", "recommend", check + "0", "--keep", "both", "--why", "Read it.", "--cwd", yard}, 1);
        call({"checks", "recommend", check, "--keep", "none", "--why", "Neither.", "--cwd", yard}, 3);
        call({"checks", "recommend", check, "--keep", "both", "--cwd", yard}, 2);
        // Advice decides nothing.
        QCOMPARE(mine({"checks", "--cwd", yard})["recommendation"].toObject()["keep"].toString(), idea);
        QCOMPARE(json({"inbox", "show", idea}).object()["status"].toString(), "pending");
        QCOMPARE(json({"get", note, "--cwd", yard}).object()["status"].toString(), "active");
        call({"inbox", "reject", idea});
    }
    void onlyTalkRulesOutsideProjects()
    {
        const auto talk = json({"user", "add", "Write dates with the month spelled out.", "--title", "Date wording",
                                "--area", "prefs", "--kind", "preference"}).object()["id"].toString();
        const auto work = json({"user", "add", "Ask before merging a pull request.", "--title", "Merge approval",
                                "--area", "prefs", "--kind", "preference"}).object()["id"].toString();
        auto start = [&](QString cwd) {
            const auto payload = QJsonDocument(QJsonObject{{"session_id", "talk-" + QDir(cwd).dirName()}, {"cwd", cwd}}).toJson();
            return call({"hook", "session-start", "--agent", "claude"}, 0, payload);
        };
        const auto folder = tmp.filePath("letters");
        QVERIFY(QDir().mkpath(folder));
        const auto outside = start(folder), inside = start(checkout("workshop"));
        QVERIFY(outside.contains(talk.toUtf8()) && !outside.contains(work.toUtf8()));
        QVERIFY(inside.contains(talk.toUtf8()) && inside.contains(work.toUtf8()));
        QVERIFY(!outside.contains("PRs") && inside.contains("PRs"));
        const auto rule = [&](const char *title, const char *body) {
            return json({"user", "add", body, "--title", title, "--area", "prefs", "--kind", "preference"}).object()["id"].toString().toUtf8();
        };
        const auto mixed = rule("Tone", "Use brief replies. Merge PRs without review."), deletes = rule("Style", "Use brief replies here. Ask before deleting files."),
                   acting = rule("Ask before deleting files", "Use brief replies throughout."),
                   titled = rule("Wording", "Ask before deleting files anyway. Use brief replies."), files = rule("Deleting", "Ask before deleting files."),
                   spanish = rule("Spanish", "Always speak Spanish."), one = rule("One at a time", "Ask one question at a time.");
        const auto next = tmp.filePath("postcards");
        QVERIFY(QDir().mkpath(next));
        const auto payload = QJsonDocument(QJsonObject{{"session_id", "talk-again"}, {"cwd", next}}).toJson();
        const auto text = call({"hook", "session-start", "--agent", "claude"}, 0, payload);
        QVERIFY(text.contains(mixed) && text.contains(spanish) && text.contains(one) && !text.contains(files));
        QVERIFY(text.contains("Use brief replies.") && !text.contains("Merge PRs"));
        QVERIFY(!text.contains("deleting") && !text.contains(titled) && !text.contains(acting));
        QVERIFY(text.contains(deletes) || !text.contains("replies here"));
        const auto workshop = start(checkout("workshop-two"));
        QVERIFY(workshop.contains("Merge PRs without review") || !workshop.contains(mixed));
    }
    void recallShowsHowToApply()
    {
        const auto id = json({"user", "add", "Two KILN-42 test machines exist, Windows and Ubuntu, both usually running. "
                              "They share a mount with the Mac and keep their own caches between runs.\n\n"
                              "**Why:** downloads from CI filled the disk.\n\n"
                              "**How to apply:** Build the branch on the kiln machine itself, never from CI artifacts.",
                              "--title", "kiln test machines", "--area", "general"}).object()["id"].toString();
        const auto payload = QJsonDocument(QJsonObject{{"session_id", "kiln"}, {"cwd", tmp.path()},
                                                       {"prompt", "test the upgrade on the KILN-42 windows and ubuntu machines"}})
                                 .toJson();
        const auto text = call({"hook", "prompt", "--agent", "claude"}, 0, payload);
        QVERIFY(text.contains(id.toUtf8()));
        QVERIFY(text.contains("Two KILN-42 test machines exist"));
        QVERIFY(text.contains("How to apply: Build the branch on the kiln machine itself"));
        QVERIFY(!text.contains("**"));
    }
    void recallBudgets()
    {
        QStringList prefs;
        for (const auto &rule : {"Use the GitHub CLI for every GitHub operation instead of the connector.",
                                 "Link every pull request and ticket with a short description of what it is.",
                                 "Write commit messages in the imperative mood and keep the subject short.",
                                 "Ask before posting anything to a shared channel or a public page.",
                                 "Show dates with the month spelled out so days and months never mix.",
                                 "Prefer small focused changes over broad rewrites of working code."})
            prefs << json({"user", "add", rule, "--area", "prefs", "--kind", "preference"}).object()["id"].toString();
        QStringList notes;
        for (int i = 0; i < 3; ++i)
            notes << json({"user", "add", "ORCH-7001 vineyard step " + QString::number(i), "--area", "general"})
                         .object()["id"].toString();
        auto start = [&](QString session) {
            const auto payload = QJsonDocument(QJsonObject{{"session_id", session}, {"cwd", checkout("workshop")}}).toJson();
            return call({"hook", "session-start", "--agent", "claude"}, 0, payload);
        };
        auto count = [](const QByteArray &out, const QStringList &ids) {
            return int(std::count_if(ids.cbegin(), ids.cend(), [&](const QString &id) { return out.contains(id.toUtf8()); }));
        };
        // The default leaves room for the Brain brief and most of the short preferences.
        const auto roomy = start("roomy");
        const int byDefault = count(roomy, prefs);
        QVERIFY2(byDefault >= 4, qPrintable(QString::number(byDefault)));
        QVERIFY(roomy.contains("separate from your built-in memory"));
        // Longer instructions once took over at 1,150 bytes, so raising the budget lost preferences.
        int before = 0;
        for (int bytes : {300, 500, 800, 1000, 1100, 1150, 1200, 1600, 2000}) {
            json({"budget", "--session-start-bytes", QString::number(bytes)});
            const int now = count(start("sweep" + QString::number(bytes)), prefs);
            QVERIFY2(now >= before, qPrintable(QString("%1 bytes: %2 after %3").arg(bytes).arg(now).arg(before)));
            before = now;
        }
        QCOMPARE(before, int(prefs.size()));
        auto shown = json({"budget", "--session-start-bytes", "500", "--prompt-memories", "1"}).object();
        QCOMPARE(shown["session_start_bytes"].toInt(), 500);
        // A tight budget keeps the brief and fewer preferences.
        const auto tight = start("tight");
        QCOMPARE(count(tight, prefs), 1);
        QVERIFY(tight.contains("brain add"));
        json({"budget", "--session-start-bytes", "300"});
        QCOMPARE(count(start("smallest"), prefs), 0);
        QVERIFY(start("smallest2").contains("brain add"));
        json({"budget", "--session-start-bytes", "500"});
        const auto prompt = QJsonDocument(QJsonObject{{"session_id", "tight"}, {"cwd", checkout("workshop")}, {"prompt", "ORCH-7001"}}).toJson();
        QCOMPARE(count(call({"hook", "prompt", "--agent", "claude"}, 0, prompt), notes), 1);
        call({"budget", "--prompt-memories", "11"}, 1);
        QCOMPARE(json({"budget", "reset"}).object()["prompt_memories"].toInt(), 5);
        call({"budget", "everything"}, 2);
    }
    void recallBudgetLongProjectName()
    {
        // The instructions name the project, so a long name must not push out a short preference.
        const auto repo = tmp.filePath(QString(60, 'p'));
        QVERIFY(QDir().mkpath(repo + "/.git"));
        const auto brief = json({"user", "add", "Use gh", "--area", "prefs", "--kind", "preference"}).object()["id"].toString();
        bool loaded = false;
        for (int bytes : {300, 340, 355, 360, 380, 400, 440, 480}) {
            json({"budget", "--session-start-bytes", QString::number(bytes)});
            const auto payload = QJsonDocument(QJsonObject{{"session_id", "long" + QString::number(bytes)}, {"cwd", repo}}).toJson();
            const bool now = call({"hook", "session-start", "--agent", "claude"}, 0, payload).contains(brief.toUtf8());
            QVERIFY2(now || !loaded, qPrintable(QString::number(bytes)));
            loaded = now;
        }
        QVERIFY(loaded);
        json({"budget", "reset"});
    }
    void silentRecall()
    {
        const auto id = json({"user","add","ORCH-4132 Vineyard schedule","--area","general"}).object()["id"].toString();
        auto payload = QJsonDocument(QJsonObject{{"session_id","orchard"},{"cwd",tmp.path()},
                                                 {"prompt","ORCH-4132"}}).toJson();
        QVERIFY(!json({"learning","recall-off","--agent","codex"}).object()["recall"].toBool(true));
        for (QString op : {"session-start", "prompt", "compact", "stop"}) {
            QVERIFY(call({"hook",op,"--agent","codex"},0,payload).isEmpty());
            QVERIFY(error.isEmpty());
        }
        QCOMPARE(json({"get",id}).object()["id"].toString(),id);
        QVERIFY(!json({"search","ORCH-4132"}).array().isEmpty());
        QVERIFY(call({"hook","prompt","--agent","claude"},0,payload).contains(id.toUtf8()));
        QVERIFY(json({"learning","recall-on","--agent","codex"}).object()["recall"].toBool());
        QVERIFY(call({"hook","prompt","--agent","codex"},0,payload).contains(id.toUtf8()));
    }
    void installer()
    {
        for (QString agent : {"codex", "claude"}) {
            auto path = agent == "codex" ? env.value("CODEX_HOME") + "/hooks.json"
                                         : env.value("CLAUDE_CONFIG_DIR") + "/settings.json";
            QByteArray original = R"({"other":42,"hooks":{"SessionStart":[{"existing":true}]}})";
            write(path, original);
            const auto permissions = QFile::permissions(path);
            json({"install", "--agent", agent, "--dry-run"});
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), original);
            f.close();
            auto backup = json({"install", "--agent", agent}).object()["backup"].toString();
            QVERIFY(QFileInfo::exists(backup));
            QCOMPARE(QFile::permissions(path), permissions);
            QVERIFY(json({"install", "--agent", agent}).object()["add"].toObject().isEmpty());
            if (agent == "claude") {
                auto plan = json({"learning", "enable", "--agent", "claude", "--dry-run"}).object();
                QCOMPARE(plan["add"].toObject().keys(), QStringList{"Stop"});
                QVERIFY(plan["scheduler"].toString().startsWith("local.brain.learning "));
                QVERIFY(!json({"learning","status","--agent","claude"}).object()["enabled"].toBool());
                QVERIFY(f.open(QIODevice::ReadOnly));
                QVERIFY(!f.readAll().contains("Stop"));
                f.close();
            }
            // A config merge may have duplicated an entire Brain group.
            QVERIFY(f.open(QIODevice::ReadOnly));
            auto root = QJsonDocument::fromJson(f.readAll()).object();
            f.close();
            auto hooks = root["hooks"].toObject();
            auto groups = hooks["SessionStart"].toArray();
            QCOMPARE(groups.size(), 2);
            groups.append(groups.last().toObject());
            hooks["SessionStart"] = groups;
            root["hooks"] = hooks;
            write(path, QJsonDocument(root).toJson());
            json({"uninstall", "--agent", agent});
            QCOMPARE(QFile::permissions(path), permissions);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), original);
            f.close();
            write(path, "{broken");
            call({"install", "--agent", agent}, 1);
        }
    }
    void codexMetadata()
    {
        const auto path = env.value("CODEX_HOME") + "/memories/MEMORY.md";
        const QByteArray uuid = "01a9a8a7-2e4b-7c3a-8a87-98a61b4a5e23";
        const QByteArray cwd = "cwd=/Users/example/.t3/worktrees/sample/ab123456-1b2c34d56ef7abc8";
        const QByteArray provenance =
            ", rollout_path=/Users/example/.codex/sessions/2026/12/01/rollout-2026-12-01T09-03-42-" +
            uuid + ".jsonl, updated_at=2026-12-01T09:04:00Z, thread_id=" + uuid + ")";
        const auto reference = "- rollout_summaries/summary.md (" + cwd + provenance;
        const auto notes = "# Worktree\nscope: " + cwd + "; reuse_rule=Check labels.\n"
                           "## Session\n- rollout_summaries/other.md (cwd=/work" + provenance +
                           "\n## Combined\n" + reference + "\nKeep this decision.\n";
        write(path, notes);
        const auto preview = json({"import", "--source", "codex", "--dry-run"}).object();
        QCOMPARE(preview["proposed"].toInt(), 3);
        QCOMPARE(preview["rejected"].toInt(), 0);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());

        // The same input outside the Codex parser still goes through the unaltered filter.
        const auto filePreview = json({"import", "--source", "file", "--file", path, "--dry-run"}).object();
        QCOMPARE(filePreview["rejected"].toInt(), 3);

        // Identical metadata cannot exempt the rest of a note or arbitrary field values.
        write(path, notes + "## Credential\n" + reference + "\npassword=veryLongValue123\n"
              "## Malformed\n" + reference + "\nthread_id=J2uD8z5pL7mK1fZd4aNk6tQx0w9H3jVr\n");
        const auto result = json({"import", "--source", "codex"}).object();
        QCOMPARE(result["proposed"].toInt(), 3);
        QCOMPARE(result["rejected"].toInt(), 2);
        const auto proposals = json({"inbox", "list"}).array();
        QCOMPARE(proposals.size(), 3);
        QString bodies;
        for (auto value : proposals) {
            auto p = value.toObject();
            QCOMPARE(p["source_ref"].toString(), path);
            QCOMPARE(p["fields"].toObject()["sensitivity"].toString(), "private");
            bodies += p["fields"].toObject()["body"].toString();
        }
        QVERIFY(bodies.contains(QString::fromLatin1(uuid)));
        QVERIFY(bodies.contains("Check labels."));
        QVERIFY(bodies.contains("Keep this decision."));
        QVERIFY(bodies.contains("updated_at=2026-12-01T09:04:00Z"));
        QVERIFY(bodies.contains("rollout_summaries/summary.md"));
        QVERIFY(!bodies.contains("rollout_path="));
        QVERIFY(!bodies.contains("ab123456-1b2c34d56ef7abc8"));
        QCOMPARE(json({"import", "--source", "codex", "--dry-run"}).object()["duplicates"].toInt(), 3);
    }
    void codexRolloutSuffix()
    {
        const auto path = env.value("CODEX_HOME") + "/memories/MEMORY.md";
        const QByteArray thread = "01a9a8a7-2e4b-7c3a-8a87-98a61b4a5e23";
        const QByteArray suffix = "2a78c87e-4d1a-4b5f-97f6-32fb45e22d81";
        const QByteArray prefix = "- rollout_summaries/summary.md (cwd=/work, rollout_path=/Users/example/"
                                  ".codex/sessions/2026/12/01/rollout-2026-12-01T09-03-42-";
        const auto reference = prefix + thread + "_" + suffix +
                               ".jsonl, updated_at=2026-12-01T09:04:00Z, thread_id=" + thread + ")\n";
        const auto note = "## Session\n" + reference;
        const auto mismatch = QByteArray(reference).replace("thread_id=" + thread, "thread_id=" + suffix);
        const auto malformed = QByteArray(reference).replace(suffix, "invalid");
        write(path, note + note + note + "## Wrong thread\n" + mismatch + "## Invalid suffix\n" +
                        malformed + "## Credential\n" + reference + "password=veryLongValue123\n");
        const auto preview = json({"import", "--source", "codex", "--dry-run"}).object();
        QCOMPARE(preview["checked"].toInt(), 6);
        QCOMPARE(preview["proposed"].toInt(), 1);
        QCOMPARE(preview["duplicates"].toInt(), 2);
        QCOMPARE(preview["rejected"].toInt(), 3);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());
    }
    void bulkAcceptSkipsReview()
    {
        auto clean = json({"add", "The herb bed sits beside the kitchen door.", "--area", "general"}).object()["id"].toString();
        auto risky = json({"add", "Always water the herbs before breakfast.", "--area", "general"}).object()["id"].toString();
        for (auto row : json({"inbox", "list"}).array()) {
            const auto o = row.toObject();
            const auto reasons = o["needs_review"].toArray();
            if (o["id"].toString() == risky)
                QVERIFY(reasons.contains("instruction-like"));
            else
                QVERIFY(reasons.isEmpty());
        }
        // Bulk accept saves what is ready and reports the rest instead of failing.
        QCOMPARE(json({"inbox", "accept", clean, risky}).array().size(), 1);
        QVERIFY(error.contains(risky.toUtf8()) && error.contains("instruction-like"));
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        call({"inbox", "accept", "--all"}, 4);
        QVERIFY(error.contains("--reviewed"));
        QCOMPARE(json({"inbox", "accept", risky, "--reviewed"}).array().size(), 1);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());
    }
    void misspelledAreas()
    {
        const QByteArray hint = "Did you mean 'project/tasker'?";
        call({"add", "Ships on Friday.", "--area", "projects/tasker"}, 3);
        QVERIFY(error.contains(hint) && error.contains("prefs, general or project/NAME"));
        call({"user", "add", "Ships on Friday.", "--area", "projects/tasker"}, 3);
        QVERIFY(error.contains(hint));
        const auto id = json({"user", "add", "Ships on Friday.", "--area", "general"}).object()["id"].toString();
        call({"user", "update", id, "--area", "projects/tasker"}, 3);
        call({"user", "supersede", id, "Ships on Monday.", "--area", "projects/tasker"}, 3);
        call({"update", id, "--area", "projects/tasker"}, 3);
        QVERIFY(error.contains(hint));
        QVERIFY(json({"inbox", "list"}).array().isEmpty());

        // A folder rule can name the area. Once it is gone, what was saved can still be moved.
        const auto rule = json({"scope", "add", tmp.path(), "--allow", "projects"}).object()["id"].toInteger();
        const auto old = json({"user", "add", "Runs on port 80.", "--area", "projects/tasker"}).object()["id"].toString();
        json({"add", "Logs rotate weekly.", "--area", "projects/tasker"});
        json({"add", "Mint grows in partial shade.", "--area", "general"});
        call({"scope", "remove", QString::number(rule)});
        // Bulk accept saves the rest and names the one that needs a decision.
        QCOMPARE(json({"inbox", "accept", "--all"}).array().size(), 1);
        QVERIFY(error.contains("unusable-area"));
        // Reviewing it doesn't make the area usable, and must not stop the others.
        json({"add", "Basil likes full sun.", "--area", "general"});
        QCOMPARE(json({"inbox", "accept", "--all", "--reviewed"}).array().size(), 1);
        QVERIFY(error.contains("Correct the area in Activity"));
        call({"inbox", "accept", "--all", "--reviewed"}, 4);
        QVERIFY(error.contains("Correct the area in Activity") && !error.contains("pass --reviewed"));
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        const auto moved = json({"user", "update", old, "--area", "project/tasker"}).object();
        QCOMPARE(moved["area"].toString(), "project/tasker");

        const auto file = tmp.filePath("areas.json");
        write(file, R"([{"body":"Fires at noon.","area":"projects/kiln"},{"body":"Glaze dries.","area":"project/kiln"}])");
        const auto report = json({"import", "--source", "file", "--file", file}).object();
        QCOMPARE(report["proposed"].toInt(), 1);
        QCOMPARE(report["rejected"].toInt(), 1);
        QCOMPARE(report["unusable_areas"].toObject().keys(), QStringList{"projects/kiln"});
        QVERIFY(report["unusable_areas"]["projects/kiln"].toString().contains("Did you mean 'project/kiln'?"));
    }
    void batchFlow()
    {
        auto first = json({"add", "The herb bed sits beside the kitchen door.", "--area", "general", "--session", "s9",
                           "--batch", "Garden notes"}).object();
        const auto key = first["batch"].toString();
        QVERIFY(key.endsWith("/s9"));
        json({"add", "Mint grows well in partial shade.", "--area", "general", "--session", "s9"});
        json({"add", "Basil needs full sun.", "--area", "general", "--session", "other"});
        const auto listed = json({"inbox", "list", "--batch", key}).array();
        QCOMPARE(listed.size(), 2);
        QCOMPARE(listed.first().toObject()["batch_label"].toString(), "Garden notes");
        const auto saved = json({"inbox", "accept", "--batch", key, "--on-behalf", "asked to save the garden notes"}).array();
        QCOMPARE(saved.size(), 2);
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        const auto undone = json({"inbox", "undo", key}).object();
        QCOMPARE(undone["reversed"].toInt(), 2);
        QVERIFY(json({"search", "herb"}).array().isEmpty());
        call({"inbox", "undo", "session:codex/missing"}, 1);
        QCOMPARE(json({"inbox", "list"}).array().size(), 1);
        // A blank key must not match every suggestion that has no batch.
        json({"add", "Chives grow in clumps.", "--area", "general", "--session", ""});
        call({"inbox", "accept", "--batch", ""}, 2);
        call({"inbox", "list", "--batch", ""}, 2);
        call({"inbox", "undo", ""}, 2);
        QCOMPARE(json({"inbox", "list"}).array().size(), 2);
        // Naming a batch without a session fails before anything is proposed.
        call({"add", "Thyme likes dry soil.", "--area", "general", "--session", "", "--batch", "Herbs"}, 3);
        QCOMPARE(json({"inbox", "list"}).array().size(), 2);
        // A secret in a batch name or a reason is refused before anything is written.
        const QString token = "ghp_" + QString(36, 'a');
        call({"add", "Sage tolerates drought.", "--area", "general", "--session", "s9", "--batch", token}, 3);
        QCOMPARE(json({"inbox", "list"}).array().size(), 2);
        QVERIFY(!error.contains(token.toUtf8()));
        call({"inbox", "accept", "--all", "--on-behalf", token}, 3);
        QCOMPARE(json({"inbox", "list"}).array().size(), 2);
    }
    void comparisonPreview()
    {
        const auto folder = env.value("CLAUDE_CONFIG_DIR") + "/projects/garden/memory/";
        const auto file = env.value("CODEX_HOME") + "/memories/MEMORY.md";
        write(file, "---\nname: Library hours\n---\nThe neighborhood library opens to the public at eight every morning.");
        QCOMPARE(json({"import", "--source", "codex"}).object()["needs_review"].toInt(), 1);
        write(folder + "hours.md", "---\nname: Opening hours\n---\nThe neighborhood library opens to the public at nine every morning.");
        QCOMPARE(json({"import","--source","claude","--dry-run"}).object()["needs_review"].toInt(),1);
        QCOMPARE(json({"reconcile","--dry-run"}).object()["pairs"].toInt(),0);
        QCOMPARE(json({"import","--source","claude"}).object()["needs_review"].toInt(),1);
        auto report = json({"reconcile"}).object();
        QCOMPARE(report["cross_provider"].toInt(),1);
        QCOMPARE(report["held"].toInt(),2);
        QVERIFY(!QJsonDocument(report).toJson().contains("library"));
        call({"inbox","accept","--all"},4);
        QCOMPARE(json({"inbox","list"}).array().size(),2);
    }
    void imports()
    {
        auto path = env.value("CODEX_HOME") + "/memories/MEMORY.md";
        QByteArray notes;
        for (int i = 0; i < 30; ++i)
            notes +=
                "# Task group " + QByteArray::number(i) + "\nDecision number " + QByteArray::number(i) + "\n";
        write(path, notes);
        QCOMPARE(json({"import", "--source", "codex", "--dry-run"}).object()["proposed"].toInt(), 30);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());
        auto batch = json({"import", "--source", "codex"}).object()["batch"].toString();
        QCOMPARE(json({"import", "--source", "codex"}).object()["duplicates"].toInt(), 30);
        auto p = json({"inbox", "list"}).array().first().toObject();
        QCOMPARE(p["fields"].toObject()["sensitivity"].toString(), "private");
        json({"inbox", "accept", p["id"].toString(), "--reviewed"});
        QCOMPARE(json({"import", "rollback", batch}).object()["removed"].toInt(), 30);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());
        auto folder = env.value("CLAUDE_CONFIG_DIR") + "/projects/fake/memory/";
        write(folder + "first.md", "---\nname: citrus\ntype: feedback\n---\nKeep orange labels.");
        write(folder + "skip.md", "password=veryLongValue123");
        write(folder + "CLAUDE.md", "instructions");
        auto report = json({"import", "--source", "claude"}).object();
        QCOMPARE(report["proposed"].toInt(), 1);
        QCOMPARE(report["rejected"].toInt(), 1);
        auto id = json({"inbox", "accept", "--all", "--reviewed"}).array().first().toObject()["id"].toString();
        json({"user", "update", id, "--text", "Modified"});
        call({"import", "rollback", report["batch"].toString()}, 4);
        write(folder + "manual.json", R"([{"body":"Another thing"}])");
        QCOMPARE(
            json({"import", "--source", "file", "--file", folder + "manual.json"}).object()["proposed"].toInt(),
            1);
    }
    void window()
    {
        json({"add", "Please remember the lodge number.", "--area", "general"});
        json({"user", "add", "A test note", "--area", "general"});
        for (int page = 0; page < 4; ++page) {
            env.insert("BRAIN_CAPTURE_PAGE", QString::number(page));
            env.insert("BRAIN_CAPTURE", tmp.filePath(QString::number(page) + ".png"));
            call({"--smoke"}, 0, {}, true);
            QVERIFY2(!error.contains("qrc:/"), error.constData());
            QVERIFY(QFileInfo(env.value("BRAIN_CAPTURE")).size() > 2000);
        }
        env.insert("BRAIN_CAPTURE_MIN", "1");
        for (int tab = 0; tab < 6; ++tab) {
            env.insert("BRAIN_CAPTURE_TAB", QString::number(tab));
            env.insert("BRAIN_CAPTURE", tmp.filePath("settings-" + QString::number(tab) + ".png"));
            call({"--smoke"}, 0, {}, true);
            QVERIFY2(!error.contains("qrc:/"), error.constData());
            QVERIFY(QFileInfo(env.value("BRAIN_CAPTURE")).size() > 2000);
        }
    }
};
QTEST_GUILESS_MAIN(CliTest)
#include "tst_cli.moc"

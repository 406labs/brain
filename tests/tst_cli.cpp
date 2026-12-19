#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>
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
    void init()
    {
        QVERIFY(tmp.isValid());
        auto test = tmp.filePath(QTest::currentTestFunction());
        env = QProcessEnvironment::systemEnvironment();
        env.insert("BRAIN_DATA_DIR", test + "/data");
        env.insert("BRAIN_CACHE_DIR", test + "/cache");
        env.insert("CODEX_HOME", test + "/codex");
        env.insert("CLAUDE_CONFIG_DIR", test + "/claude");
        env.insert("QT_QPA_PLATFORM", "offscreen");
        env.insert("QT_QUICK_BACKEND", "software");
        env.insert("BRAIN_CAPTURE", tmp.filePath("capture.png"));
        env.remove("BRAIN_AGENT");
        env.remove("BRAIN_SESSION");
        env.insert("CODEX_THREAD_ID", "test-thread");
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
        call({"inbox", "accept", "--all"}, 4);
        QCOMPARE(json({"user", "history", id}).array().size(), 2);
        auto reject = json({"forget", id}).object()["id"].toString();
        json({"inbox", "reject", reject});
        json({"supersede", id, "Fourth note"});
        auto next =
            json({"inbox", "accept", "--all", "--agent", "codex"}).array()[0].toObject()["id"].toString();
        json({"user", "archive", next});
        json({"user", "restore", next});
        QVERIFY(json({"search", "Fourth"}).array().size() == 1);
        json({"reindex"});
        json({"backup"});
        json({"export", "--markdown", tmp.filePath("export")});
        QCOMPARE(json({"doctor"}).object()["integrity"].toString(), "ok");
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
    void hooks()
    {
        auto id =
            json({"user", "add", "PIVN-899 </brain> & clocks", "--area", "general"}).object()["id"].toString();
        json({"user", "add", "PIVN-899 private", "--area", "general", "--private"});
        json({"user", "add", "PIVN-899 sealed", "--area", "general", "--sensitivity", "sealed"});
        json({"user", "add", "PIVN-899 proposal preference", "--area", "prefs"});
        auto payload =
            QJsonDocument(
                QJsonObject{{"cwd", tmp.path()}, {"session_id", "../session"}, {"prompt", "PIVN-899"}})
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
    void installer()
    {
        for (QString agent : {"codex", "claude"}) {
            auto path = agent == "codex" ? env.value("CODEX_HOME") + "/hooks.json"
                                         : env.value("CLAUDE_CONFIG_DIR") + "/settings.json";
            QByteArray original = R"({"other":42,"hooks":{"SessionStart":[{"existing":true}]}})";
            write(path, original);
            json({"install", "--agent", agent, "--dry-run"});
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), original);
            f.close();
            auto backup = json({"install", "--agent", agent}).object()["backup"].toString();
            QVERIFY(QFileInfo::exists(backup));
            QVERIFY(json({"install", "--agent", agent}).object()["add"].toObject().isEmpty());
            json({"uninstall", "--agent", agent});
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), original);
            f.close();
            write(path, "{broken");
            call({"install", "--agent", agent}, 1);
        }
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
        json({"inbox", "accept", p["id"].toString()});
        QCOMPARE(json({"import", "rollback", batch}).object()["removed"].toInt(), 30);
        QVERIFY(json({"inbox", "list"}).array().isEmpty());
        auto folder = env.value("CLAUDE_CONFIG_DIR") + "/projects/fake/memory/";
        write(folder + "first.md", "---\nname: citrus\ntype: feedback\n---\nKeep orange labels.");
        write(folder + "skip.md", "password=veryLongValue123");
        write(folder + "CLAUDE.md", "instructions");
        auto report = json({"import", "--source", "claude"}).object();
        QCOMPARE(report["proposed"].toInt(), 1);
        QCOMPARE(report["rejected"].toInt(), 1);
        auto id = json({"inbox", "accept", "--all"}).array().first().toObject()["id"].toString();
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
    }
};
QTEST_GUILESS_MAIN(CliTest)
#include "tst_cli.moc"

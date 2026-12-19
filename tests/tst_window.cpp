#include "testsupport.h"
#include "window.h"
#include <QSignalSpy>
class WindowTest : public QObject
{
    Q_OBJECT
  private slots:
    void editAndReview()
    {
        TestStore fixture;
        QVERIFY(fixture.opened);
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        QObject *root = engine.rootObjects().first();
        auto title = root->findChild<QObject *>("headline");
        auto body = root->findChild<QObject *>("body");
        QVERIFY(title && body);
        auto apply = [root](QString action) {
            return QMetaObject::invokeMethod(root, "perform", Q_ARG(QVariant, QVariant(action)));
        };
        QVERIFY(QMetaObject::invokeMethod(root, "note"));
        QVERIFY(title->setProperty("text", "House"));
        QVERIFY(body->setProperty("text", "Fence painted in April."));
        QVERIFY(apply("save"));
        auto list = fixture.store->list();
        QVERIFY(list);
        QCOMPARE(list->size(), 1);
        const auto id = list->first().id;
        QVERIFY(root->setProperty("editing", true));
        QVERIFY(body->setProperty("text", "Fence painted in May."));
        QVERIFY(apply("save"));
        QCOMPARE(fixture.store->get(id)->rev, 2);
        QVERIFY(apply("archive"));
        QCOMPARE(fixture.store->get(id)->status, MemoryStatus::Archived);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(2))));
        QVERIFY(apply("restore"));
        QCOMPARE(fixture.store->get(id)->status, MemoryStatus::Active);
        auto proposal =
            fixture.store->propose(addRequest("Bring a notebook.", "general"), Actor::forAgent("codex"));
        QVERIFY(proposal);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QCOMPARE(body->property("text").toString(), "Bring a notebook.");
        QVERIFY(root->setProperty("editing", true));
        QVERIFY(body->setProperty("text", "Bring a pencil."));
        QVERIFY(apply("accept"));
        QCOMPARE(w.pending(), 0);
        auto accepted = fixture.store->proposal(proposal->id);
        QVERIFY(accepted && accepted->resultMemoryId);
        auto note = fixture.store->get(*accepted->resultMemoryId);
        QVERIFY(note);
        QCOMPARE(note->body, "Bring a pencil.");
        QCOMPARE(note->provenance, Provenance::UserConfirmed);
    }
    void modelVerification()
    {
        TestEnv tmp;
        Window w;
        QVERIFY(w.open());
        QCOMPARE(w.active(), "keyword");
        auto m = lookup("granite");
        QVERIFY(QDir().mkpath(QFileInfo(m.path()).absolutePath()));
        QFile fake(m.path());
        QVERIFY(fake.open(QIODevice::WriteOnly));
        QVERIFY(fake.resize(m.size));
        fake.close();
        QSignalSpy errors(&w, &Window::notice);
        w.model("granite", "start");
        QCOMPARE(errors.size(), 1);
        QCOMPARE(w.active(), "keyword");
        w.model("granite", "delete");
        QVERIFY(!w.downloaded("granite"));
    }
};
QTEST_MAIN(WindowTest)
#include "tst_window.moc"

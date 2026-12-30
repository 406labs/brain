#include "testsupport.h"
#include "window.h"
#include <brain/batches.h>
#include <brain/notechecks.h>
#include <brain/proposalflags.h>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QCursor>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QPalette>
#include <QQuickItem>
#include <QMimeData>
#include <QPainter>
#include <QPdfWriter>
#include <QQuickTextDocument>
#include <QTextBlock>
#include <utility>
#include <random>
#include <brain/embedder.h>
#ifdef Q_OS_MACOS
#include <CoreServices/CoreServices.h>
#include <unistd.h>
#endif

#ifdef Q_OS_MACOS
// The event macOS sends a running app when it is opened again, sent to this process alone.
static bool sendReopen()
{
    // Addressed to this process, it reaches the handler directly instead of through a queue.
    const pid_t self = getpid();
    AEAddressDesc target{};
    if (AECreateDesc(typeKernelProcessID, &self, sizeof self, &target) != noErr)
        return false;
    AppleEvent event{}, reply{};
    const auto made = AECreateAppleEvent(kCoreEventClass, kAEReopenApplication, &target, kAutoGenerateReturnID,
                                         kAnyTransactionID, &event);
    AEDisposeDesc(&target);
    if (made != noErr)
        return false;
    const auto sent = AESendMessage(&event, &reply, kAEWaitReply, 5 * 60);
    AEDisposeDesc(&event);
    AEDisposeDesc(&reply);
    return sent == noErr;
}
#endif

// Simulate the helper without changing login items or invoking an agent.
class SettingsWindow : public Window
{
    Q_OBJECT
  public:
    QVariantMap settings{{"mode", "on"}, {"enabled", true}, {"automatic", true}, {"queued", 2},
                         {"estimate", 1.25}, {"runs", 5}, {"pending", 8}, {"saved", 2}, {"duplicates", 3}};
    QStringList commands;
    Q_INVOKABLE QVariantMap learning() {
        auto status = Window::learning();
        settings["limits"] = status["codex"].toMap()["limits"];
        status["codex"] = settings;
        return status;
    }
    Q_INVOKABLE void changeLearning(QString action, QString agent)
    {
        QCOMPARE(agent, QString("codex"));
        commands.append(action);
        if (action == "auto" || action == "review" || action == "routine") {
            settings["automatic"] = action != "review";
            settings["save_policy"] = action;
        } else {
            settings["enabled"] = action == "resume";
            settings["mode"] = action == "resume" ? "on" : "paused";
        }
        emit learningChanged();
    }
};

class AtlasWindow : public Window
{
    Q_OBJECT
  public:
    QString modelName = "keyword";
    QRect area{0, 25, 1440, 875};
    Q_INVOKABLE QString active() { return modelName; }
    QList<QRect> others; // more screens
    QRect launchArea() const override { return area; }
    QList<QRect> screenAreas() const override { return QList{area} + others; }
    int titleBarHeight() const override { return 32; }
};

// A vertical fraction of the area the map fits into, between its floating
// heading and controls.
static double frameY(const Cortex *surface, double fraction)
{
    return surface->topInset() + (surface->height()-surface->topInset()-surface->bottomInset())*fraction;
}

// The memories agents are using, shared by every view of the map.
static QObject *live(QObject *root)
{
    return root->property("live").value<QObject *>();
}

class WindowTest : public QObject
{
    Q_OBJECT
    static void openSuggestions(QObject *root)
    {
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        root->setProperty("reviewMode", 1);
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant("")),
                                          Q_ARG(QVariant, QVariant(false))));
    }

  private slots:
#ifdef Q_OS_MACOS
    void commandDelete()
    {
        TestStore f;
        QVERIFY(f.opened);
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "note"));
        auto body = visualItem(root, "body");
        auto title = visualItem(root, "headline");
        QVERIFY(body && title);
        auto cmdDelete = [root]() {
            QTest::keyClick(root, Qt::Key_Backspace, Qt::ControlModifier);
        };
        const QString original = "First line\nRemove these words, keep this.\nLast line";
        body->setProperty("text", original);
        body->setProperty("cursorPosition", original.indexOf(','));
        body->forceActiveFocus();
        cmdDelete();
        QCOMPARE(body->property("text").toString(), "First line\n, keep this.\nLast line");
        QVERIFY(QMetaObject::invokeMethod(body, "undo"));
        QCOMPARE(body->property("text").toString(), original);
        QVERIFY(QMetaObject::invokeMethod(body, "select", Q_ARG(int, 6), Q_ARG(int, 10)));
        cmdDelete();
        QCOMPARE(body->property("text").toString(), QString(original).remove(6, 4));

        const QString wrapped = QString("A line of text with several words. ").repeated(12);
        body->setProperty("text", wrapped);
        auto doc = body->property("textDocument").value<QQuickTextDocument *>();
        QVERIFY(doc);
        auto layout = doc->textDocument()->firstBlock().layout();
        QTRY_VERIFY(layout->lineCount() >= 2);
        const int start = layout->lineAt(1).textStart();
        body->setProperty("cursorPosition", start + 5);
        cmdDelete();
        QCOMPARE(body->property("text").toString(), QString(wrapped).remove(start, 5));
        title->forceActiveFocus();
        title->setProperty("text", "My new title");
        title->setProperty("cursorPosition", 7);
        cmdDelete();
        QCOMPARE(title->property("text").toString(), "title");
        title->setProperty("cursorPosition", 5);
        QTest::keyClick(root, Qt::Key_Backspace);
        QCOMPARE(title->property("text").toString(), "titl");
    }
#endif
    void closeShortcut()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        // Set after loading, which resets it: closing the last window must not end the test run.
        QGuiApplication::setQuitOnLastWindowClosed(false);
        const QKeySequence close(QKeySequence::Close);
        QVERIFY(!close.isEmpty());

        QTest::keySequence(root, close);
        QTRY_VERIFY(!root->isVisible());

        // With a note open, it asks first and closes only after discarding.
        root->show();
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "note"));
        QVERIFY(root->property("editing").toBool());
        QTest::keySequence(root, close);
        QTRY_VERIFY(visualItem(root, "acceptConfirmation"));
        auto discard = visualItem(root, "acceptConfirmation");
        QTRY_VERIFY(discard->isVisible() && discard->isEnabled());
        QVERIFY(root->isVisible());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          discard->mapToScene(discard->boundingRect().center()).toPoint());
        QTRY_VERIFY(!root->isVisible());
        QVERIFY(!root->property("editing").toBool());
    }
    void fileComposer()
    {
        TestStore f;
        QVERIFY(f.opened);
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        root->resize(990, 650);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        auto draft = w.documents();
        const auto tree = f.env.root() + "/Records";
        QVERIFY(QDir().mkpath(tree + "/Winter/Signed"));
        const auto path = tree + "/Winter/Signed/Lease summary.txt";
        const auto pdf = f.env.root() + "/Agreement.pdf";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray raw = "Orquídea amendment signed in January.";
        QCOMPARE(file.write(raw), raw.size());
        file.close();
        {
            QPdfWriter writer(pdf);
            writer.setResolution(96);
            QPainter painter(&writer);
            painter.setFont(QFont("Helvetica", 18));
            painter.drawText(50, 100, "Orchard addendum");
        }
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(tree + "/"), QUrl::fromLocalFile(pdf)});
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        const QPointF point(735, 300);
#else
        const QPoint point(735, 300);
#endif
        QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(root, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(root, &drop);
        QVERIFY(drop.isAccepted());
        QVERIFY(root->property("fresh").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!draft->busy(), 15000);
        QCOMPARE(draft->rows().size(), 2);
        const int lease = 1;
        QCOMPARE(draft->rows()[lease].toMap()["name"].toString(), "Records/Winter/Signed/Lease summary.txt");
        QCOMPARE(draft->rows()[lease].toMap()["basename"].toString(), "Lease summary.txt");
        QCOMPARE(draft->preview(lease), QString::fromUtf8(raw));
        auto chooseFolder = visualItem(root, "attachFolder");
        QVERIFY(chooseFolder && chooseFolder->isVisible());
#ifdef Q_OS_MACOS
        QVERIFY(draft->preview(1 - lease).contains("Orchard"));
#endif
        QVERIFY(f.store->list()->isEmpty());
        QVERIFY(file.remove());
        auto body = visualItem(root, "body");
        auto button = visualItem(root, "bullets");
        QVERIFY(body && button);
        body->setProperty("text", "Lease renewal\nInspection date");
        QVERIFY(QMetaObject::invokeMethod(body, "selectAll"));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          button->mapToScene(button->boundingRect().center()).toPoint());
        QCOMPARE(body->property("text").toString(), "• Lease renewal\n• Inspection date");
        QVERIFY(QMetaObject::invokeMethod(body, "undo"));
        QCOMPARE(body->property("text").toString(), "Lease renewal\nInspection date");
        body->setProperty("text", "• Lease renewal");
        body->setProperty("cursorPosition", body->property("length"));
        body->forceActiveFocus();
        QTest::keyClick(root, Qt::Key_Return);
        QCOMPARE(body->property("text").toString(), "• Lease renewal\n• ");
        QTest::keyClick(root, Qt::Key_Return);
        QCOMPARE(body->property("text").toString(), "• Lease renewal\n");
        QTest::keyClick(root, Qt::Key_Return);
        QCOMPARE(body->property("text").toString(), "• Lease renewal\n\n");
        body->setProperty("text", "");
        root->setProperty("optionsOpen", true);
        QTest::qWait(100);
        const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!dir.isEmpty())
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("composer.png")));
        auto view = visualItem(root, "previewAttachment" + QString::number(lease));
        QVERIFY(view && view->isVisible());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          view->mapToScene(view->boundingRect().center()).toPoint());
        auto preview = root->findChild<QObject *>("filePreview");
        QVERIFY(preview);
        QTRY_VERIFY(preview->property("visible").toBool());
        QCOMPARE(preview->property("extracted").toString(), QString::fromUtf8(raw));
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!preview->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root, "perform", Q_ARG(QVariant, QVariant("save"))));
        QVERIFY(!root->property("editing").toBool());
        auto saved = f.store->list();
        VERIFY_OK(saved);
        QCOMPARE(saved->size(), 1);
        auto memory = saved->first();
        QCOMPARE(memory.sensitivity, Sensitivity::Sealed);
        QVERIFY(!memory.body.contains("amendment"));
        QCOMPARE(w.browse(false, "active", "orquidea").size(), 1);
        QCOMPARE(w.browse(false, "active", "winter signed orquidea").size(), 1);
        QVERIFY(!memory.body.contains("Winter"));
        QCOMPARE(w.browse(false, "active", "orquidea unrelated").size(), 0);
        QCOMPARE(w.browse(false, "active", "Agreement").size(), 1);
        SearchRequest request;
        request.scope = ScopeDecision::everything();
        request.includePrivate = request.includeSealed = true;
        request.query = "orquidea";
        auto normal = Search(f.db).run(request);
        VERIFY_OK(normal);
        QVERIFY(normal->isEmpty());
        draft->reset(memory.id);
        QCOMPARE(draft->preview(lease), QString::fromUtf8(raw));
        draft->saveCopy(lease, QUrl::fromLocalFile(path));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), raw);
        file.close();
        draft->add({QUrl::fromLocalFile(path)});
        QTRY_VERIFY(!draft->busy());
        QCOMPARE(draft->rows().size(), 2);
        QVERIFY(draft->message().contains("already attached"));
        DocumentDraft other(f.db);
        other.reset(memory.id);
        draft->remove(lease);
        MemoryFields fields;
        fields.body = memory.body;
        QVERIFY(!draft->save(memory.id, 99, fields));
        QCOMPARE(w.browse(false, "active", "orquidea").size(), 1);
        VERIFY_OK(draft->save(memory.id, memory.rev, fields));
        QCOMPARE(w.browse(false, "active", "orquidea").size(), 0);
        QVERIFY(!other.save(memory.id, memory.rev, fields));
        VERIFY_OK(f.store->archive(memory.id, memory.rev, theUser()));
        QVERIFY(Documents(f.db).search("Agreement")->isEmpty());
        VERIFY_OK(f.store->restore(memory.id, theUser()));
        QCOMPARE(Documents(f.db).search("Agreement")->size(), 1);
        draft->reset("");
        draft->add({QUrl("https://example.invalid/file.pdf"), QUrl::fromLocalFile(tree + "/missing")});
        QTRY_VERIFY(!draft->busy());
        QVERIFY(!draft->message().isEmpty());
        QVERIFY(draft->rows().isEmpty());
        draft->add({QUrl::fromLocalFile(path)});
        draft->stopReading();
        QTest::qWait(100);
        QVERIFY(draft->rows().isEmpty());
        const auto html = f.env.root() + "/Notes.html";
        QFile page(html);
        QVERIFY(page.open(QIODevice::WriteOnly));
        page.write("<p>Garden <strong>schedule</strong></p>");
        page.close();
        draft->add({QUrl::fromLocalFile(html)});
        QTRY_VERIFY(!draft->busy());
        QCOMPARE(draft->preview(0), "Garden schedule");
    }
    void folderComposer()
    {
        TestStore f;
        QVERIFY(f.opened);
        const auto tree = f.env.root() + "/Papers";
        const auto folder = QUrl::fromLocalFile(tree);
        QVERIFY(QDir().mkpath(tree + "/One/Notes"));
        QVERIFY(QDir().mkpath(tree + "/Two"));
        QVERIFY(QDir().mkpath(tree + "/.hidden"));
        auto write = [](const QString &path, const QByteArray &data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        auto flat = tree + "/One/Notes/record.TXT";
        write(flat, "Evergreen");
        write(tree + "/Two/record.TXT", "Daffodil");
        write(tree + "/Two/copy.txt", "Evergreen");
        write(tree + "/.hidden/secret.txt", "Hidden");
        write(tree + "/.secret.txt", "Hidden too");
        write(tree + "/skip.bin", "Unknown");
        write(tree + "/empty.csv", "");
#ifdef Q_OS_UNIX
        write(f.env.root() + "/outside.txt", "External");
        QVERIFY(QFile::link(f.env.root() + "/outside.txt", tree + "/link.txt"));
        QVERIFY(QFile::link(f.env.root(), tree + "/cycle"));
#endif
        DocumentDraft draft(f.db);
        draft.add({QUrl::fromLocalFile(flat)});
        QTRY_VERIFY(!draft.busy());
        MemoryFields fields;
        fields.body = "My records";
        fields.area = "general";
        auto saved = draft.save("", 0, fields);
        VERIFY_OK(saved);
        draft.reset(saved->id);
        draft.add({folder});
        QVERIFY(draft.busy());
        QVERIFY(!draft.save(saved->id, saved->rev, fields));
        draft.stopReading();
        draft.reset(saved->id);
        QTest::qWait(80);
        QCOMPARE(draft.rows().size(), 1);
        QCOMPARE(draft.rows().first().toMap()["name"].toString(), "record.TXT");
        draft.add({folder});
        QTRY_VERIFY(!draft.busy());
        QCOMPARE(draft.rows().size(), 2);
        QVERIFY(draft.message().contains("already attached"));
        QVERIFY(draft.message().contains("unreadable"));
        QVERIFY(draft.message().contains("unsupported"));
        QCOMPARE(draft.rows().first().toMap()["name"].toString(), "Papers/One/Notes/record.TXT");
        QCOMPARE(draft.rows().last().toMap()["name"].toString(), "Papers/Two/record.TXT");
        QVERIFY(Documents(f.db).search("Papers")->isEmpty());
        VERIFY_OK(draft.save(saved->id, saved->rev, fields));
        draft.reset(saved->id);
        QCOMPARE(draft.preview(0), "Evergreen");
        QCOMPARE(draft.preview(1), "Daffodil");
        QCOMPARE(Documents(f.db).search("Papers notes evergreen")->size(), 1);
        QCOMPARE(Documents(f.db).search("Two daffodil")->size(), 1);
        draft.add({folder});
        QTRY_VERIFY(!draft.busy());
        QCOMPARE(draft.rows().size(), 2);
        draft.reset("");
        draft.add({QUrl::fromLocalFile(tree + "/.hidden")});
        QTRY_VERIFY(!draft.busy());
        QVERIFY(draft.rows().isEmpty());
    }
    void folderNames()
    {
        const QStringList names{"Legal/Contracts/Lease.pdf", "Legal/Old/Taxes/2019.pdf", "Legal/Taxes/2026.pdf", "Loose.pdf"};
        QCOMPARE(folders::all(names), QStringList({"Legal", "Legal/Contracts", "Legal/Old", "Legal/Old/Taxes", "Legal/Taxes"}));
        QCOMPARE(folders::top(names), "Legal");
        QCOMPARE(folders::top(names + QStringList{"Other/a.txt"}), "");
        const auto find = [&](QString wanted, bool create = false) { return folders::resolve(names, wanted, create); };
        QCOMPARE(*find("Legal/Contracts"), "Legal/Contracts");
        QCOMPARE(*find(" contracts/ "), "Legal/Contracts");
        QCOMPARE(*find("Legal/Taxes"), "Legal/Taxes");
        QCOMPARE(*find("/"), "");
        QVERIFY(find("Taxes").outcome().isConflict());
        QCOMPARE(find("Permits").code(), ResultCode::NotFound);
        QCOMPARE(find("Contracts/2026").code(), ResultCode::NotFound);
        QCOMPARE(*find("Permits", true), "Legal/Permits");
        QCOMPARE(*find("Contracts/2026", true), "Legal/Contracts/2026");
        QCOMPARE(*folders::resolve({"Loose.pdf"}, "Permits", true), "Permits");
        for (auto bad : {"../up", "Legal/..", ".hidden", "a\x01" "b"})
            QVERIFY(!find(bad, true));
    }
    void moveToFolder()
    {
        TestStore f;
        QVERIFY(f.opened);
        Documents documents(f.db);
        const auto file = [](QString name) {
            Document d;
            d.name = name;
            d.text = name;
            d.bytes = name.toUtf8();
            d.digest = QCryptographicHash::hash(d.bytes, QCryptographicHash::Sha256).toHex();
            return d;
        };
        auto fields = draft("Papers for the garden.", "general");
        fields.title = "Garden papers";
        fields.sensitivity = Sensitivity::Private;
        const auto note = documents.save("", 0, fields, {}, {file("Garden/Permits/Fence.txt"), file("Garden/Water.txt"),
                                                             file("Lease.txt"), file("Addendum.txt")});
        VERIFY_OK(note);
        QCOMPARE(documents.collections()->value(note->id).root, "");
        const auto id = [&](int row) { return documents.list(note->id)->at(row).id; };
        const auto name = [&](int row) { return documents.list(note->id)->at(row).name; };

        // The note, its revision and the privacy its owner chose stay as they were.
        VERIFY_OK(documents.move(note->id, {id(2)}, "Garden/Permits"));
        QCOMPARE(name(2), "Garden/Permits/Lease.txt");
        QCOMPARE(f.store->get(note->id)->rev, note->rev);
        QCOMPARE(f.store->get(note->id)->sensitivity, Sensitivity::Private);
        QCOMPARE(documents.search("permits lease")->size(), 1);
        QVERIFY(!documents.move(note->id, {id(3), 9999}, "Garden"));
        QCOMPARE(name(3), "Addendum.txt");

        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        root->resize(990, 650);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "openMemory", Q_ARG(QVariant, QVariant(note->id))));
        root->setProperty("editing", true);
        const auto click = [&](const QString &object) {
            QTRY_VERIFY(visualItem(root, object) && visualItem(root, object)->isVisible());
            auto item = visualItem(root, object);
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, item->mapToScene(item->boundingRect().center()).toPoint());
        };
        auto list = visualItem(root, "attachmentList");
        QVERIFY(list);
        QTRY_COMPARE(list->property("count").toInt(), 4);
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        QTest::qWait(50);
        auto chooser = root->findChild<QObject *>("folderChooser");
        QVERIFY(chooser);
        click("moveAttachment3");
        QTRY_VERIFY(chooser->property("opened").toBool());
        const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!dir.isEmpty()) {
            QTest::qWait(200);
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("folderChooser.png")));
        }
        click("chooseFolder1");
        QTRY_VERIFY(!chooser->property("visible").toBool());
        QCOMPARE(w.documents()->rows()[3].toMap()["name"].toString(), "Garden/Permits/Addendum.txt");
        QCOMPARE(name(3), "Addendum.txt"); // nothing changes until Save

        QVERIFY(list->property("contentY").toReal() > 0); // still where the file was
        click("moveAttachment3");
        QTRY_VERIFY(chooser->property("opened").toBool());
        auto field = visualItem(root, "newFolder");
        QVERIFY(field);
        field->setProperty("text", "../up");
        click("createFolder");
        QVERIFY(!chooser->property("problem").toString().isEmpty());
        field->setProperty("text", "Leases/2026");
        click("createFolder");
        QTRY_VERIFY(!chooser->property("visible").toBool());
        if (!dir.isEmpty()) {
            QTest::qWait(200);
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("folderMoved.png")));
        }
        QVERIFY(QMetaObject::invokeMethod(root, "perform", Q_ARG(QVariant, QVariant("save"))));
        QCOMPARE(name(3), "Garden/Leases/2026/Addendum.txt");
        QCOMPARE(documents.collections()->value(note->id).root, "Garden");

        // A loose file added to a saved collection joins its top folder.
        const auto path = f.env.root() + "/Receipt.txt";
        QFile receipt(path);
        QVERIFY(receipt.open(QIODevice::WriteOnly));
        receipt.write("Paid");
        receipt.close();
        DocumentDraft draft(f.db);
        draft.reset(note->id);
        draft.add({QUrl::fromLocalFile(path)});
        QTRY_VERIFY(!draft.busy());
        QCOMPARE(draft.rows().last().toMap()["name"].toString(), "Garden/Receipt.txt");
    }
    void documentCollections()
    {
        TestStore f;
        QVERIFY(f.opened);
        Documents files(f.db);
        auto file = [](QString path, QString text) {
            Document d;
            d.name = path;
            d.bytes = text.toUtf8();
            d.digest = QCryptographicHash::hash(d.bytes, QCryptographicHash::Sha256).toHex();
            d.text = text;
            return d;
        };
        auto fields = draft("Reference material for our garden.", "general");
        fields.title = "Garden records";
        fields.sensitivity = Sensitivity::Sealed;
        auto note = files.save("", 0, fields, {}, {
            file("Garden/Planting/Spring/Plan.txt", "Daffodil planting. Grow bulbs near the gate."),
            file("Garden/Receipts/Plan.txt", "Daffodil bulbs from the orchard. Supply invoice."),
            file("Garden/Receipts/Water.txt", "Water meter reading and utility payment."),
            file("Garden/Equipment/Tools.txt", "Scissors and tree clippers."),
            file("Garden/Equipment/Repairs.txt", "The mower has a new belt.")});
        VERIFY_OK(note);
        auto info = files.collections();
        VERIFY_OK(info);
        QCOMPARE(info->value(note->id).count, 5);
        QCOMPARE(info->value(note->id).root, "Garden");
        auto matches = files.search("daffodil");
        VERIFY_OK(matches);
        QCOMPARE(matches->size(), 2);
        QVERIFY(matches->first().fileId != matches->last().fileId);
        auto rows = files.list(note->id);
        VERIFY_OK(rows);
        auto links = files.related(note->id);
        VERIFY_OK(links);
        QVERIFY(links->value(rows->at(0).id).contains(rows->at(1).id));
        QVERIFY(!links->value(rows->at(0).id).contains(rows->at(3).id));
        QVERIFY(links->value(rows->at(3).id).contains(rows->at(4).id));
        Window w;
        QVERIFY(w.open());
        auto hits = w.browse(false, "active", "daffodil");
        QCOMPARE(hits.size(), 2);
        for (const auto &hit : hits) {
            const auto m = hit.toMap();
            QCOMPARE(m["id"].toString(), note->id);
            QCOMPARE(m["sensitivity"].toString(), "sealed");
            QVERIFY(m["filePath"].toString().endsWith("Plan.txt"));
        }
        QCOMPARE(w.browse(false,"active","").size(), 1);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        root->resize(990,650);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        auto capture = [&](QString name) {
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty()) {
                QTest::qWait(100);
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(name+".png")));
            }
        };
        QVERIFY(QMetaObject::invokeMethod(root,"openMemory",Q_ARG(QVariant,QVariant(note->id))));
        QTRY_VERIFY(root->property("collectionOpen").toBool());
        auto view = visualItem(root, "collectionView");
        auto map = visualItem(root, "collectionMap");
        auto surface = qobject_cast<Cortex *>(visualItem(root, "documentCortex"));
        QVERIFY(view && map && surface);
        QTRY_COMPARE(surface->pinCount(), 5);
        QTRY_VERIFY(surface->width() > 400 && surface->height() > 200);
        QCOMPARE(view->property("folder").toString(), "Garden/");
        capture("collection");
        QVERIFY(QMetaObject::invokeMethod(map,"switchView",Q_ARG(QVariant,QVariant(true))));
        auto first = QString::number(rows->first().id);
        QVERIFY(surface->neighborhood(first).contains(QString::number(rows->at(1).id)));
        // Titles stay hidden on a sealed map, so the line under the heading says how to see them.
        QCOMPARE(map->findChild<QQuickItem *>("mapLegend")->property("text").toString(), "Color shows folder · Hover to see filenames");
        capture("collectionFlat");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, surface->mapToScene(surface->position(first)).toPoint());
        QTRY_COMPARE(view->property("openedId").toString(), first);
        QCOMPARE(view->property("folder").toString(), "Garden/Planting/Spring/");
        capture("collectionFile");
        auto content = visualItem(root, "documentContent");
        QVERIFY(content && content->property("text").toString().contains("gate"));
        QVERIFY(QMetaObject::invokeMethod(view, "back"));
        QTRY_COMPARE(surface->pinCount(), 5);
        auto folder = visualItem(root, "folder-Planting");
        QVERIFY(folder);
        QTRY_VERIFY(folder->width() > 100 && folder->isVisible());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, folder->mapToScene(folder->boundingRect().center()).toPoint());
        QTRY_COMPARE(surface->pinCount(), 1);
        QCOMPARE(view->property("folder").toString(), "Garden/Planting/");
        QVERIFY(QMetaObject::invokeMethod(view, "back"));
        QCOMPARE(view->property("folder").toString(), "Garden/");
        root->setProperty("detailOpen",false);
        auto query = visualItem(root, "query");
        QVERIFY(query);
        query->setProperty("text","daffodil");
        QVERIFY(QMetaObject::invokeMethod(root,"refresh",Q_ARG(QVariant,QVariant("")),Q_ARG(QVariant,QVariant(false))));
        auto list = visualItem(root,"results");
        QVERIFY(list);
        QTRY_COMPARE(list->property("count").toInt(), 2);
        capture("collectionSearch");
        list->setProperty("currentIndex",1);
        list->forceActiveFocus();
        QTest::keyClick(root,Qt::Key_Return);
        QTRY_VERIFY(root->property("collectionOpen").toBool());
        auto result = visualItem(root,"collectionView");
        QVERIFY(result);
        QCOMPARE(result->property("openedId").toString(), hits.last().toMap()["fileId"].toString());
        QCOMPARE(visualItem(root,"documentContent")->property("text").toString(),
                 *files.text(note->id,matches->last().fileId));
        QVERIFY(f.store->get(note->id)->sensitivity == Sensitivity::Sealed);
        QCOMPARE(f.store->get(note->id)->rev, note->rev);
        QCOMPARE(files.list(note->id)->size(), 5);
        VERIFY_OK(f.store->archive(note->id, note->rev, theUser()));
        QVERIFY(files.search("daffodil")->isEmpty());
    }
    void collectionTopics()
    {
        TestStore f;
        QVERIFY(f.opened);
        Documents files(f.db);
        auto fields = draft("Records for the archive.", "general");
        fields.title = "Confidential receipts";
        fields.sensitivity = Sensitivity::Sealed;
        QList<Document> docs;
        for (int i = 0; i < 56; ++i) {
            Document file;
            file.name = QString("Archive/Year %1/Entry %2.txt").arg(i%8).arg(i);
            file.bytes = QByteArray("Receipt ") + QByteArray::number(i);
            file.digest = QCryptographicHash::hash(file.bytes, QCryptographicHash::Sha256).toHex();
            docs << file;
        }
        auto note = files.save("", 0, fields, {}, docs);
        VERIFY_OK(note);
        const QStringList projects{"studio","books","player","garden","travel","home","music",
                                   "reader","tools","tasker","widget","design","notes"};
        for (int i = 0; i < projects.size(); ++i) {
            for (int j = 0; j < std::max(1,10-i); ++j) {
                auto entry = draft(QString("Project %1 sample %2.").arg(i).arg(j), "project/"+projects[i]);
                VERIFY_OK(f.store->create(entry,theUser()));
            }
        }
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        root->resize(990,650);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        auto surface = root->findChild<Cortex *>("cortex");
        auto map = visualItem(root,"memoryMap");
        auto heading = visualItem(root,"mapHeading");
        QVERIFY(surface && map && heading);
        QTRY_VERIFY(surface->height() > 350);
        const auto groups = [&] { return root->property("clusters").toList(); };
        const auto capture = [&](QString name) {
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (dir.isEmpty()) return;
            QTest::qWait(100);
            QVERIFY(root->grabWindow().save(QDir(dir).filePath(name+".png")));
        };
        // Every topic is its own group, whatever the window size, and no group shares a color.
        QTRY_COMPARE(groups().size(),14);
        QCOMPARE(groups()[4].toMap()["name"].toString(),"Archive");
        QCOMPARE(groups()[4].toMap()["ids"].toStringList(),QStringList{note->id});
        QCOMPARE(groups()[4].toMap()["files"].toInt(),56);
        QSet<QString> colors;
        for (const auto &group : groups()) colors.insert(group.toMap()["color"].toString());
        QCOMPARE(colors.size(),14);
        QCOMPARE(surface->pinCount(),root->property("library").toList().size());
        const auto noLabels = [&] {
            for (int x = 0; x < surface->width(); x += 6)
                for (int y = 0; y < surface->height(); y += 6)
                    QVERIFY(!surface->hit(x, y).startsWith("group:"));
        };
        noLabels();
        capture("topicSmall");
        map->setProperty("zoom",2.7);
        QVERIFY(heading->mapToItem(map,{0,heading->height()}).y() < surface->y() + surface->topInset());
        capture("topicZoom");
        QVERIFY(QMetaObject::invokeMethod(map,"centerMap"));
        QVERIFY(QMetaObject::invokeMethod(map,"switchView",Q_ARG(QVariant,QVariant(true))));
        noLabels();
        // Hovering a memory names its topic in a badge, one at a time.
        QString homeId;
        for (const auto &group : groups())
            if (group.toMap()["name"] == "Home") homeId = group.toMap()["ids"].toStringList().first();
        QVERIFY(!homeId.isEmpty());
        auto badge = visualItem(root,"mapTopicBadge");
        QVERIFY(badge && !badge->isVisible());
        const auto spot = surface->position(homeId);
        QTest::mouseMove(root,surface->mapToScene(spot).toPoint());
        QTRY_COMPARE(map->property("hoverId").toString(),homeId);
        QTRY_VERIFY(badge->isVisible());
        QCOMPARE(visualItem(root,"mapTopicBadgeText")->property("text").toString(),"Home");
        capture("topicBadge");
        // The topic filter opens from the memory's topic line instead of a map label.
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, surface->mapToScene(spot).toPoint());
        QTRY_VERIFY(root->property("detailOpen").toBool());
        auto topicLine = visualItem(root,"detailTopic");
        QTRY_VERIFY(topicLine && topicLine->isVisible() && topicLine->width() > 0);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          topicLine->mapToScene({4,topicLine->height()/2}).toPoint());
        QTRY_COMPARE(root->property("topic").toString(),"Home");
        QCOMPARE(root->property("filtered").toList().size(),5);
        root->resize(1500,980);
        QTest::qWait(50);
        QCOMPARE(groups().size(),14);
        QCOMPARE(root->property("filtered").toList().size(),5);
        QVERIFY(QMetaObject::invokeMethod(root,"clearSearch"));
        QTRY_COMPARE(surface->width(),root->width());
        QCOMPARE(surface->pinCount(),root->property("library").toList().size());
        // The topics panel lists every topic, makes room for itself and filters by topic.
        auto topicsToggle = visualItem(root,"topicsToggle");
        QVERIFY(topicsToggle && topicsToggle->isVisible());
        QCOMPARE(surface->leftInset(),0.);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, topicsToggle->mapToScene(topicsToggle->boundingRect().center()).toPoint());
        auto panel = visualItem(root,"topicsPanel");
        QTRY_VERIFY(panel && panel->isVisible());
        QVERIFY(surface->leftInset() > panel->x() + panel->width());
        auto topicList = visualItem(root,"topicList");
        QTRY_COMPARE(topicList->property("count").toInt(),15);
        QTRY_VERIFY(!surface->settling());
        for (const auto &row : root->property("library").toList())
            QVERIFY(surface->position(row.toMap()["id"].toString()).x() > panel->x() + panel->width());
        QTRY_VERIFY(visualItem(root,"topic-Home"));
        auto homeRow = visualItem(root,"topic-Home");
        QTRY_VERIFY(homeRow->width() > 100);
        QTest::mouseMove(root,homeRow->mapToScene(homeRow->boundingRect().center()).toPoint());
        QTRY_COMPARE(map->property("topicHover").toString(),"group:Home");
        QCOMPARE(surface->neighborhood("group:Home").size(),5);
        capture("topicsPanel");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, homeRow->mapToScene(homeRow->boundingRect().center()).toPoint());
        QTRY_COMPARE(root->property("topic").toString(),"Home");
        QCOMPARE(root->property("filtered").toList().size(),5);
        QVERIFY(panel->isVisible());
        auto all = visualItem(root,"topicAll");
        QVERIFY(all);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, all->mapToScene(all->boundingRect().center()).toPoint());
        QTRY_COMPARE(root->property("topic").toString(),QString());
        auto search = visualItem(root,"topicSearch");
        QVERIFY(search && search->isVisible());
        search->setProperty("text","hom");
        QTRY_COMPARE(topicList->property("count").toInt(),1);
        search->setProperty("text","");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, topicsToggle->mapToScene(topicsToggle->boundingRect().center()).toPoint());
        QTRY_VERIFY(!panel->isVisible());
        QCOMPARE(surface->leftInset(),0.);
        QCOMPARE(map->property("topicHover").toString(),QString());
        capture("topicLarge");
        QSignalSpy frames(root, &QQuickWindow::frameSwapped);
        QVERIFY(QMetaObject::invokeMethod(root,"navigate",Q_ARG(QVariant,QVariant(3))));
        root->setProperty("settingsTab",4);
        QTRY_VERIFY(!frames.isEmpty());
        auto toggle = visualItem(root,"hideSealedFolders");
        QVERIFY(toggle);
        QTRY_VERIFY(toggle->isVisible() && toggle->mapToScene({0,0}).x()>root->width()/2);
        capture("topicPrivacy");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,toggle->mapToScene(toggle->boundingRect().center()).toPoint());
        QTRY_VERIFY(w.hideSealedFolders());
        QVERIFY(QMetaObject::invokeMethod(root,"navigate",Q_ARG(QVariant,QVariant(0))));
        QTRY_COMPARE(groups()[4].toMap()["name"].toString(),"Sealed collection");
        map->setProperty("hoverId",note->id);
        QCOMPARE(visualItem(root,"mapTooltipText")->property("text").toString(),"Sealed collection · 56 files");
        QVERIFY(!visualItem(root,"mapTopicBadge")->isVisible());
        QCOMPARE(f.store->get(note->id)->rev,note->rev);
    }
    void projectColorsStay()
    {
        TestStore f;
        QVERIFY(f.opened);
        int made = 0;
        const auto add = [&](const QString &project, int count) {
            QStringList ids;
            for (int i = 0; i < count; ++i) {
                auto note = f.store->create(draft(QString("Sample %1 for the map.").arg(made++), "project/" + project), theUser());
                if (note) ids << note->id;
            }
            return ids;
        };
        const auto bookIds = add("books", 3);
        QCOMPARE(bookIds.size(), 3);
        QCOMPARE(add("garden", 2).size(), 2);
        // Opens a new window each time, as after a restart.
        const auto colors = [&] {
            Window w;
            QHash<QString, QString> result;
            if (!w.open()) return result;
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("brain", &w);
            engine.load(QUrl("qrc:/Main.qml"));
            if (engine.rootObjects().isEmpty()) return result;
            for (const auto &group : engine.rootObjects().first()->property("clusters").toList())
                result.insert(group.toMap()["name"].toString(), group.toMap()["color"].toString());
            return result;
        };
        const auto first = colors();
        QCOMPARE(first.size(), 2);
        QVERIFY(first["Books"] != first["Garden"]);
        // Another project outgrows it, and a new one becomes the largest.
        QCOMPARE(add("garden", 4).size(), 4);
        QCOMPARE(add("travel", 9).size(), 9);
        const auto grown = colors();
        QCOMPARE(grown.size(), 3);
        QCOMPARE(grown["Books"], first["Books"]);
        QCOMPARE(grown["Garden"], first["Garden"]);
        QCOMPARE(QSet<QString>(grown.begin(), grown.end()).size(), 3);
        // A project with nothing left keeps its color for when it returns.
        for (const auto &id : bookIds) VERIFY_OK(f.store->archive(id, 1, theUser()));
        QCOMPARE(add("music", 1).size(), 1);
        const auto without = colors();
        QVERIFY(!without.contains("Books"));
        QVERIFY(without["Music"] != first["Books"]);
        QCOMPARE(add("books", 1).size(), 1);
        QCOMPARE(colors()["Books"], first["Books"]);
        // A second window with an older view can't take a saved color or move one.
        VERIFY_OK(f.store->setSetting("map_colors", R"({"topic:Books":0})"));
        Window other;
        QVERIFY(other.open());
        QVERIFY(other.addMapSlots({{"topic:Garden", 0}, {"topic:Books", 1}, {"topic:Music", 2}}));
        QCOMPARE(other.mapSlots(), (QVariantMap{{"topic:Books", 0}, {"topic:Music", 2}}));
        const auto shared = colors();
        QCOMPARE(shared["Books"], first["Books"]);
        QCOMPARE(QSet<QString>(shared.begin(), shared.end()).size(), 4);
        // Unusable saved values are ignored instead of breaking the map.
        VERIFY_OK(f.store->setSetting("map_colors", "not json"));
        const auto reset = colors();
        QCOMPARE(QSet<QString>(reset.begin(), reset.end()).size(), 4);
    }
    void largeCollection()
    {
        TestStore f;
        QVERIFY(f.opened);
        Documents files(f.db);
        auto fields = draft("Travel records and schedules.", "general");
        fields.title = "Travel records";
        fields.sensitivity = Sensitivity::Private;
        QList<Document> docs;
        for (int i = 0; i < 56; ++i) {
            Document file;
            file.name = QString("Travel/Trip %1/Receipt %2.txt").arg(i%8 + 1).arg(i+1);
            file.text = QString("Expense report for ticket %1.\n").arg(i).repeated(160);
            if (i == 43) file.text += "Visit to the botanical garden.\n";
            file.bytes = file.text.toUtf8();
            file.digest = QCryptographicHash::hash(file.bytes, QCryptographicHash::Sha256).toHex();
            docs << file;
        }
        auto note = files.save("", 0, fields, {}, docs);
        VERIFY_OK(note);
        Window w;
        QVERIFY(w.open());
        auto all = w.browse(false, "active", "receipt");
        QCOMPARE(all.size(), 56);
        QSet<QString> ids;
        for (const auto &hit : all) ids.insert(hit.toMap()["fileId"].toString());
        QCOMPARE(ids.size(), 56);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "openMemory", Q_ARG(QVariant, QVariant(note->id))));
        auto surface = qobject_cast<Cortex *>(visualItem(root, "documentCortex"));
        QVERIFY(surface);
        QTRY_COMPARE(surface->pinCount(), 56);
        const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!dir.isEmpty()) {
            QTest::qWait(100);
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("collectionLarge.png")));
        }
        root->setProperty("detailOpen", false);
        auto query = visualItem(root, "query");
        query->setProperty("text","botanical");
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant,QVariant("")), Q_ARG(QVariant,QVariant(false))));
        QVERIFY(QMetaObject::invokeMethod(root, "openMemory", Q_ARG(QVariant, QVariant(note->id))));
        QTRY_VERIFY(root->property("collectionOpen").toBool());
        QTest::qWait(120);
        auto reader = visualItem(root, "documentContent");
        QVERIFY(reader && reader->isVisible());
        QTRY_VERIFY(reader->property("selectedText").toString().contains("botanical"));
        auto scrolling = visualItem(root, "documentReader")->property("contentItem").value<QQuickItem *>();
        QVERIFY(scrolling);
        QTRY_VERIFY(scrolling->property("contentY").toDouble() > 500);
        if (!dir.isEmpty()) QVERIFY(root->grabWindow().save(QDir(dir).filePath("collectionPassage.png")));
        auto edit = visualItem(root, "editCollection");
        QVERIFY(edit && edit->isVisible());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, edit->mapToScene(edit->boundingRect().center()).toPoint());
        QTRY_VERIFY(root->property("editing").toBool());
        QCOMPARE(w.documents()->rows().size(), 56);
        QCOMPARE(f.store->get(note->id)->sensitivity, Sensitivity::Private);
    }
    void folderLimits()
    {
        TestStore f;
        const auto path = f.env.root() + "/Archive";
        QVERIFY(QDir().mkpath(path));
        DocumentDraft draft(f.db);
        auto folder = QUrl::fromLocalFile(path);
        draft.add({folder});
        QTRY_VERIFY(!draft.busy());
        QVERIFY(draft.message().contains("No supported files"));
        QFile huge(path + "/000.txt");
        QVERIFY(huge.open(QIODevice::WriteOnly));
        QVERIFY(huge.resize(21 * 1024 * 1024));
        huge.close();
        for (int i = 0; i < 66; ++i) {
            QFile file(path + "/" + QString::number(i + 100) + ".txt");
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write(QByteArray::number(i)) > 0);
        }
        draft.add({folder});
        QTRY_VERIFY(!draft.busy());
        QCOMPARE(draft.rows().size(), 64);
        QVERIFY(draft.message().contains("too large"));
        QVERIFY(draft.message().contains("2 over the 64-file limit"));
        QVERIFY(f.store->list()->isEmpty());
    }
#ifdef Q_OS_MACOS
    void scanComposer()
    {
        TestStore f;
        QVERIFY(f.opened);
        DocumentDraft draft(f.db);
        QImage image(1250, 360, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        QFont font("Helvetica");
        font.setPixelSize(78);
        painter.setFont(font);
        painter.drawText(60, 180, "Orchard renewal");
        painter.end();
        auto path = f.env.root() + "/Scan.png";
        QVERIFY(image.save(path));
        auto pdf = f.env.root() + "/Scan.pdf";
        {
            QPdfWriter writer(pdf);
            writer.setResolution(150);
            QPainter page(&writer);
            page.drawImage(0, 120, image);
        }
        draft.add({QUrl::fromLocalFile(path), QUrl::fromLocalFile(pdf)});
        // Vision compiles its recognition model on first use.
        QTRY_VERIFY_WITH_TIMEOUT(!draft.busy(), 120000);
        QCOMPARE(draft.rows().size(), 2);
        for (int i = 0; i < 2; ++i)
            QVERIFY2(draft.preview(i).contains("Orchard", Qt::CaseInsensitive), qPrintable(draft.preview(i)));
    }
#endif
    void appearanceFollowsSystem()
    {
        TestStore f;
        VERIFY_OK(f.opened);
        VERIFY_OK(f.store->create(draft("Orchard", "general"), theUser()));
        Window w;
        QVERIFY(w.open());
        const auto original = QGuiApplication::palette();
        const auto restore = qScopeGuard([&] { QGuiApplication::setPalette(original); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto cortex = root->findChild<Cortex *>("cortex");
        QVERIFY(cortex);
        for (bool dark : {false, true, false}) {
            auto palette = original;
            palette.setColor(QPalette::Window, dark ? Qt::black : Qt::white);
            palette.setColor(QPalette::WindowText, dark ? Qt::white : Qt::black);
            QGuiApplication::setPalette(palette);
            QTRY_COMPARE(root->property("dark").toBool(), dark);
            QTRY_COMPARE(cortex->dark(), dark);
            QCOMPARE(root->property("paper").value<QColor>().lightness() < 128, dark);
            QCOMPARE(root->property("ink").value<QColor>().lightness() > 128, dark);
            QCOMPARE(root->property("accentInk").value<QColor>().lightness() < 128, dark);
            QTRY_COMPARE(cortex->pinCount(), 1);
        }
    }
    void rememberMapView()
    {
        TestStore f;
        QVERIFY(f.opened);
        {
            Window initial;
            QVERIFY(initial.open());
            QVERIFY(!initial.flatMap());
            QVERIFY(initial.saveFlatMap(true));
        }
        Window next;
        QVERIFY(next.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &next);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto map = visualItem(root, "memoryMap");
        QVERIFY(map && map->property("flat").toBool());
        QVERIFY(!visualItem(root, "memoryPanel")->isVisible());
        auto surface = root->findChild<Cortex *>("cortex");
        QVERIFY(surface);
        QVariantMap row{{"id","first"},{"topic","Home"},{"title","Garden plan"},{"sensitivity","normal"}};
        root->setProperty("library",QVariantList{row});
        map->setProperty("flatZoom",2.);
        QTRY_COMPARE(surface->titleLabels().size(),1);
        row["sensitivity"] = "sealed";
        root->setProperty("library",QVariantList{row});
        QTRY_VERIFY(surface->titleLabels().isEmpty());
    }
    void rememberTopicsPanel()
    {
        TestStore f;
        QVERIFY(f.opened);
        const auto launch = [&](const std::function<void(QQuickWindow *, const std::function<bool()> &)> &use) {
            AtlasWindow w;
            QVERIFY(w.open());
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("brain", &w);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(root && QTest::qWaitForWindowExposed(root));
            use(root, [&] { return w.topicsOpen(); });
        };
        const auto click = [](QQuickWindow *root, QQuickItem *item) {
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, item->mapToScene(item->boundingRect().center()).toPoint());
        };
        // An empty library has no topics to list, but says what the map is for.
        VERIFY_OK(f.store->setSetting("map_topics", "open"));
        launch([&](QQuickWindow *root, const auto &) {
            QVERIFY(!visualItem(root, "topicsPanel")->isVisible());
            QVERIFY(visualItem(root, "mapLegend")->isVisible());
        });
        VERIFY_OK(f.store->setSetting("map_topics", ""));
        VERIFY_OK(f.store->create(draft("Water the orchids on Friday.", "Home"), theUser()));

        launch([&](QQuickWindow *root, const auto &saved) {
            auto toggle = visualItem(root, "topicsToggle");
            QTRY_VERIFY(toggle->isVisible());
            QVERIFY(!visualItem(root, "topicsPanel")->isVisible());
            // Nothing is left under the heading once there are notes.
            QVERIFY(!visualItem(root, "mapLegend")->isVisible());
            click(root, toggle);
            QTRY_VERIFY(visualItem(root, "topicsPanel")->isVisible());
            QVERIFY(saved());
        });
        launch([&](QQuickWindow *root, const auto &saved) {
            auto panel = visualItem(root, "topicsPanel");
            QTRY_VERIFY(panel->isVisible());
            QVERIFY(visualItem(root, "topicsToggle")->property("checked").toBool());
            QTRY_VERIFY(root->findChild<Cortex *>("cortex")->leftInset() > panel->x() + panel->width());
            // Its own close button counts too.
            auto close = visualItem(root, "closeTopics");
            QTRY_VERIFY(close->width() > 0);
            click(root, close);
            QTRY_VERIFY(!panel->isVisible());
            QVERIFY(!saved());
        });
        launch([&](QQuickWindow *root, const auto &) {
            QTRY_VERIFY(visualItem(root, "topicsToggle")->isVisible());
            QVERIFY(!visualItem(root, "topicsPanel")->isVisible());
        });
    }
    void windowReopensInPlace()
    {
        const QRect laptop(0, 25, 1440, 875), monitor(1440, 0, 2560, 1415);
        const QSize size(1200, 700);
        const auto open = [&](QPoint at, const QList<QRect> &screens, QSize size = {1200, 700}) {
            return desktop::reopened(size, at, screens, laptop);
        };
        // Exactly where it was, also partly off screen or on another monitor.
        QCOMPARE(open({80, 120}, {laptop}), QRect({80, 120}, size));
        QCOMPARE(open({-900, 600}, {laptop}), QRect({-900, 600}, size));
        QCOMPARE(open({2000, 300}, {laptop, monitor}), QRect({2000, 300}, size));
        // Centred when that monitor is gone, or when the title bar would be out of reach.
        QCOMPARE(open({2000, 300}, {laptop}), QRect({120, 128}, size));
        QCOMPARE(open({-1170, 300}, {laptop}), QRect({120, 128}, size));
        QCOMPARE(open({80, 920}, {laptop}), QRect({120, 128}, size));
        QCOMPARE(open({80, 20}, {laptop}), QRect({120, 128}, size));
        // It shrinks and shifts only when it's too large for the screen it's on.
        QCOMPARE(open({200, 120}, {laptop}, {2200, 800}), QRect(0, 100, 1440, 800));
        QCOMPARE(open({200, 120}, {laptop}, {1200, 1200}), QRect(200, 57, 1200, 843));
        QCOMPARE(open({1300, 120}, {laptop, monitor}, {2200, 1200}), QRect(1300, 120, 2200, 1200));
        // A window as large as the screen stays that large.
        QCOMPARE(open({0, 57}, {laptop}, {1440, 843}), QRect(0, 57, 1440, 843));
        // Nothing saved yet.
        QCOMPARE(desktop::reopened(size, {}, {laptop, monitor}, laptop), QRect({120, 128}, size));
    }
    void windowRemembersItsSize()
    {
        // Centred below the title bar, and never larger than the screen.
        QCOMPARE(desktop::centred(QSize(1240, 700), QRect(0, 25, 1440, 875)), QRect(100, 128, 1240, 700));
        QCOMPARE(desktop::centred(QSize(1400, 840), QRect(0, 25, 1440, 875)), QRect(20, 58, 1400, 840));
        QCOMPARE(desktop::centred(QSize(2400, 1300), QRect(1440, 0, 1512, 944)), QRect(1440, 32, 1512, 912));

        TestStore f;
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        const auto launch = [&](const QRect &area, const std::function<void(QQuickWindow *)> &use) {
            AtlasWindow w;
            w.area = area;
            QVERIFY(w.open());
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("brain", &w);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            QGuiApplication::setQuitOnLastWindowClosed(false);
            auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(root && QTest::qWaitForWindowExposed(root));
            use(root);
        };
        const auto saved = [&] { return *f.store->setting("window_size"); };
        const QRect laptop(0, 25, 1440, 875), monitor(0, 25, 2560, 1415);

        // Nothing to remember until it has been resized.
        launch(laptop, [&](QQuickWindow *root) {
            QCOMPARE(root->size(), QSize(1150, 742));
            root->close();
            QCOMPARE(saved(), QString());
        });
        launch(laptop, [&](QQuickWindow *root) {
            root->resize(1240, 700);
            QVERIFY(root->close());
            QCOMPARE(saved(), QString("1240x700"));
        });
        launch(laptop, [&](QQuickWindow *root) {
            QCOMPARE(root->geometry(), QRect(100, 128, 1240, 700));
            // Hiding it for the floating map saves too, also when it goes back to an earlier size.
            root->resize(1300, 760);
            root->hide();
            QCOMPARE(saved(), QString("1300x760"));
            root->showNormal();
            root->resize(1240, 700);
            root->showMinimized();
            QCOMPARE(saved(), QString("1240x700"));
            // Full screen isn't a size to come back to.
            root->showFullScreen();
            root->resize(1440, 900);
            root->close();
            QCOMPARE(saved(), QString("1240x700"));
        });
        // A size from a larger screen fits the smaller one, and is still there on the larger one.
        launch(monitor, [&](QQuickWindow *root) {
            root->resize(2200, 1200);
            root->close();
        });
        launch(laptop, [&](QQuickWindow *root) {
            QCOMPARE(root->size(), QSize(1440, 843));
            root->close();
        });
        launch(monitor, [&](QQuickWindow *root) { QCOMPARE(root->size(), QSize(2200, 1200)); });

        VERIFY_OK(f.store->setSetting("window_size", "wide"));
        launch(laptop, [&](QQuickWindow *root) { QCOMPARE(root->size(), QSize(1150, 742)); });
    }
    void windowRemembersItsPosition()
    {
        TestStore f;
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        const QRect laptop(0, 25, 1440, 875), monitor(1440, 0, 2560, 1415);
        const auto launch = [&](const QList<QRect> &others, const std::function<void(QQuickWindow *)> &use) {
            AtlasWindow w;
            w.area = laptop;
            w.others = others;
            QVERIFY(w.open());
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("brain", &w);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            QGuiApplication::setQuitOnLastWindowClosed(false);
            auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(root);
            use(root);
        };
        const auto saved = [&] { return *f.store->setting("window_position"); };

        // Moved but never resized.
        launch({}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            root->setPosition(120, 90);
            QVERIFY(root->close());
            QCOMPARE(saved(), QString("120,90"));
            QCOMPARE(*f.store->setting("window_size"), QString());
        });
        launch({monitor}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->geometry(), QRect(120, 90, 1150, 742));
            // Full screen isn't a place to come back to.
            root->showFullScreen();
            root->hide();
            QCOMPARE(saved(), QString("120,90"));
            root->showNormal();
            root->setPosition(1700, 200);
            root->showMinimized();
            QCOMPARE(saved(), QString("1700,200"));
        });
        // Without the monitor it opens on the laptop, and goes back once the monitor does.
        launch({}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->geometry(), QRect(145, 107, 1150, 742));
            root->close();
            QCOMPARE(saved(), QString("1700,200"));
        });
        launch({monitor}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->position(), QPoint(1700, 200));
        });
        // A window that starts hidden behind the floating map opens in place too.
        VERIFY_OK(f.store->setSetting("floating_map", "on"));
        launch({monitor}, [&](QQuickWindow *root) {
            QVERIFY(!root->isVisible());
            QVERIFY(QMetaObject::invokeMethod(root, "showMap"));
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->position(), QPoint(1700, 200));
            root->setPosition(300, 160);
            root->close();
            QCOMPARE(saved(), QString("300,160"));
        });
        VERIFY_OK(f.store->setSetting("floating_map", "off"));
        VERIFY_OK(f.store->setSetting("window_position", "left,top"));
        launch({}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->size(), QSize(1150, 742));
        });
        // A window zoomed to fill the screen is kept like any other.
        VERIFY_OK(f.store->setSetting("window_position", "300,160"));
        launch({}, [&](QQuickWindow *root) {
            QVERIFY(QTest::qWaitForWindowExposed(root));
            QCOMPARE(root->position(), QPoint(300, 160));
            root->showMaximized();
            const auto zoomed = root->geometry();
            QVERIFY(zoomed.topLeft() != QPoint(300, 160) && zoomed.size() != QSize(1150, 742));
            root->close();
            QCOMPARE(saved(), QString("%1,%2").arg(zoomed.x()).arg(zoomed.y()));
            QCOMPARE(*f.store->setting("window_size"), QString("%1x%2").arg(zoomed.width()).arg(zoomed.height()));
        });
    }
    void liveAgentChanges()
    {
        TestStore f;
        auto create = [&](const QString &text, Sensitivity level) -> Result<AcceptResult> {
            auto request = addRequest(text, "project/orchard");
            request.fields.sensitivity = level;
            auto proposal = f.store->propose(request, Actor::forAgent("claude"));
            if (!proposal)
                return proposal.outcome();
            return f.store->accept(proposal->id, theUser());
        };
        VERIFY_OK(create("Citrus matures in winter.", Sensitivity::Normal));
        Window w;
        QVERIFY(w.open());
        QSignalSpy events(&w, &Window::agentWrite);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto map = root->findChild<QQuickItem *>("memoryMap");
        auto status = root->findChild<QQuickItem *>("mapLearningStatus");
        QVERIFY(map && status);
        auto refresh = [&] {
            QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant("")),
                                              Q_ARG(QVariant, QVariant(false))));
        };
        VERIFY_OK(create("Contact details are personal.", Sensitivity::Private));
        VERIFY_OK(f.store->create(draft("Handwritten instructions.", "general"), theUser()));
        refresh();
        QCOMPARE(events.size(), 0);
        auto saved = create("The shed door faces east.", Sensitivity::Normal);
        VERIFY_OK(saved);
        refresh();
        QTRY_COMPARE(status->property("text").toString(), "Claude learned 1 memory");
        QCOMPARE(map->property("liveIds").toStringList(), QStringList{saved->memory.id});
        QVERIFY(!live(root)->property("automatic").toBool());
        live(root)->setProperty("ids", QStringList{});
        ProposalRequest change;
        change.action = ProposalAction::Update;
        change.fields.body = "The shed door faces west.";
        change.targetId = saved->memory.id;
        change.targetRev = 1;
        auto p = f.store->propose(change, Actor::forAgent("codex"));
        VERIFY_OK(p);
        refresh();
        QCOMPARE(events.size(), 1);
        VERIFY_OK(f.store->accept(p->id, theUser()));
        refresh();
        QTRY_COMPARE(status->property("text").toString(), "Codex updated 1 memory");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          status->mapToScene(status->boundingRect().center()).toPoint());
        QTRY_VERIFY(root->property("detailOpen").toBool());
        QCOMPARE(root->property("current").toMap()["id"].toString(), saved->memory.id);
        VERIFY_OK(f.store->update(saved->memory.id, 2, draft("The shed is painted green.", ""), theUser()));
        refresh();
        QCOMPARE(events.size(), 2);
    }
    void sharedLiveAccess()
    {
        TestStore f;
        auto normal = f.store->create(draft("Citrus matures in winter.", "general"), theUser());
        auto other = f.store->create(draft("The shed door faces east.", "general"), theUser());
        auto personal = draft("Contact details are personal.", "general");
        personal.sensitivity = Sensitivity::Private;
        auto hidden = f.store->create(personal, theUser());
        VERIFY_OK(normal);
        VERIFY_OK(other);
        VERIFY_OK(hidden);
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto access = live(root);
        auto map = root->findChild<QQuickItem *>("memoryMap");
        auto status = root->findChild<QQuickItem *>("mapLearningStatus");
        QVERIFY(access && map && status);
        QTRY_COMPARE(root->property("library").toList().size(), 3);
        access->setProperty("holdTime", 150);
        QSignalSpy accessed(access, SIGNAL(accessed()));

        emit w.recalled("claude", {normal->id});
        QCOMPARE(access->property("ids").toStringList(), QStringList{normal->id});
        QCOMPARE(map->property("liveIds").toStringList(), QStringList{normal->id});
        QVERIFY(access->property("automatic").toBool());
        QCOMPARE(status->property("text").toString(), "Claude recalled 1 memory");

        // A write waits for the recall to fade, and private notes never light up.
        emit w.agentWrite("codex", {hidden->id}, false);
        emit w.agentWrite("codex", {other->id}, true);
        QTest::qWait(30);
        QCOMPARE(access->property("ids").toStringList(), QStringList{normal->id});
        QTRY_COMPARE(access->property("ids").toStringList(), QStringList{other->id});
        QCOMPARE(access->property("kind").toString(), "updated");
        QCOMPARE(status->property("text").toString(), "Codex updated 1 memory");
        QTRY_VERIFY(access->property("ids").toStringList().isEmpty());
        QTest::qWait(200);
        QVERIFY(access->property("ids").toStringList().isEmpty());
        QCOMPARE(accessed.size(), 2);

        // Access is tracked while the map is out of view, so other views stay current.
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QVERIFY(!map->isVisible());
        emit w.lookedUp("cli", {other->id});
        QCOMPARE(accessed.size(), 3);
        QCOMPARE(access->property("summary").toString(), "CLI looked up 1 memory");
        QCOMPARE(map->property("liveIds").toStringList(), QStringList{other->id});
    }
    void floatingMapStaysOnOneSpace()
    {
#ifdef Q_OS_MACOS
        // NSWindowCollectionBehavior bits; AppKit isn't available to this C++ test.
        const unsigned long canJoinAllSpaces = 1 << 0, moveToActiveSpace = 1 << 1, managed = 1 << 2,
                            transient = 1 << 3, fullScreenAuxiliary = 1 << 8;
        const auto behavior = desktop::floatingPanelBehavior();
        QVERIFY(behavior & managed);
        QVERIFY(!(behavior & (canJoinAllSpaces | moveToActiveSpace | transient | fullScreenAuxiliary)));
#else
        QSKIP("Spaces are macOS only");
#endif
    }
    void floatingMapPlacement()
    {
        const QRect screen(0, 25, 1440, 875);
        QCOMPARE(desktop::nearestCorner(QRect(1100, 40, 240, 240), screen), QString("top-right"));
        QCOMPARE(desktop::nearestCorner(QRect(20, 600, 240, 240), screen), QString("bottom-left"));
        QCOMPARE(desktop::nearestCorner(QRect(900, 500, 240, 240), screen), QString("bottom-right"));
        QCOMPARE(desktop::cornerPosition("top-right", QSize(240, 240), screen), QPoint(1184, 41));
        QCOMPARE(desktop::cornerPosition("bottom-left", QSize(240, 240), screen), QPoint(16, 644));
        QCOMPARE(desktop::cornerPosition("middle", QSize(240, 240), screen), QPoint(1184, 41));

        // Anywhere, even mostly past an edge, while a grab-sized piece stays on a screen.
        const QSize size(240, 240);
        const QList<QRect> one{screen};
        QCOMPARE(desktop::keepReachable(QRect(QPoint(600, 300), size), one), QPoint(600, 300));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(-192, 300), size), one), QPoint(-192, 300));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(1392, 852), size), one), QPoint(1392, 852));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(-5000, 300), size), one), QPoint(-192, 300));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(5000, 5000), size), one), QPoint(1392, 852));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(600, -5000), size), one), QPoint(600, -167));
        // Across a second screen it moves freely, and a lost one brings it back to the nearest.
        const QList<QRect> two{screen, QRect(1440, 0, 1920, 1080)};
        QCOMPARE(desktop::keepReachable(QRect(QPoint(1300, 500), size), two), QPoint(1300, 500));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(3000, 900), size), two), QPoint(3000, 900));
        QCOMPARE(desktop::keepReachable(QRect(QPoint(9000, 500), size), two), QPoint(3312, 500));

        TestStore f;
        Window w;
        QVERIFY(w.open());
        QCOMPARE(w.floatingMap(), (QVariantMap{{"enabled", false}, {"corner", "top-right"}, {"size", 240}}));
        QVERIFY(w.saveFloatingMap(true, 300, QPointF(-120, 455)));
        QCOMPARE(w.floatingMap(), (QVariantMap{{"enabled", true}, {"corner", "top-right"}, {"size", 300}, {"position", QPoint(-120, 455)}}));
        // Turning it off or on keeps where it was left.
        QVERIFY(w.saveFloatingMap(false, 9000));
        QCOMPARE(w.floatingMap(), (QVariantMap{{"enabled", false}, {"corner", "top-right"}, {"size", 420}, {"position", QPoint(-120, 455)}}));
    }
    void floatingMapFocus()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const auto cursor = QCursor::pos();
        auto restore = qScopeGuard([cursor] {
            QCursor::setPos(cursor);
            QGuiApplication::setQuitOnLastWindowClosed(true);
        });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        QVERIFY(root->setProperty("floating", true));
        auto pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        auto frame = qobject_cast<QWindow *>(pip->property("placement").value<QObject *>());
        QVERIFY(frame);
        if (QGuiApplication::platformName() == "cocoa") {
            QVERIFY(frame != pip);
            QCOMPARE(pip->parent(), frame);
        }
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QWindow foreground;
        foreground.show();
        foreground.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &foreground);
        const auto start = frame->position();
        const QPoint center(120, 120), delta(-40, 30);
        QCursor::setPos(pip->mapToGlobal(center));
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, center);
        QCursor::setPos(pip->mapToGlobal(center + delta));
        QTest::mouseMove(pip, center + delta);
        QTRY_COMPARE(frame->position(), start + delta);
        QCOMPARE(QGuiApplication::focusWindow(), &foreground);
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, center);
        QTRY_COMPARE(w.floatingMap()["position"].toPoint(), start + delta);
        QVERIFY(root->isVisible());
        QCOMPARE(root->property("page").toInt(), 3);
        QCOMPARE(QGuiApplication::focusWindow(), &foreground);
        QTest::mouseClick(pip, Qt::LeftButton, Qt::NoModifier, center);
        QTRY_COMPARE(QGuiApplication::focusWindow(), root);
        QCOMPARE(root->property("page").toInt(), 0);
    }
    void floatingMapAtLaunch()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QVERIFY(w.saveFloatingMap(true, 240));
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        auto pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        // Only the floating map comes up, and Brain keeps running without its main window.
        QVERIFY(!root->isVisible());
        QVERIFY(!QGuiApplication::quitOnLastWindowClosed());

#ifdef Q_OS_MACOS
        // Opening Brain again while it runs brings the main window back.
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QSignalSpy reopened(&w, &Window::reopened);
        desktop::receiveReopen([&w] { emit w.reopened(); });
        QVERIFY(sendReopen());
        QCOMPARE(reopened.size(), 1);
        QTRY_VERIFY(root->isVisible());
        // Where it was left, unlike a click on the map, which opens the map.
        QCOMPARE(root->property("page").toInt(), 3);
        QVERIFY(pip->isVisible());
        root->showMinimized();
        QVERIFY(sendReopen());
        QTRY_COMPARE(root->visibility(), QWindow::Windowed);
        root->hide();
#endif
        // Turning floating on or off later doesn't move the main window by itself.
        QTest::mouseClick(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
        QTRY_VERIFY(root->isVisible());
        QCOMPARE(root->property("page").toInt(), 0);
        QVERIFY(root->setProperty("floating", false));
        QVERIFY(root->setProperty("floating", true));
        QTest::qWait(50);
        QVERIFY(root->isVisible());
        QVERIFY(QMetaObject::invokeMethod(root, "setFloating", Q_ARG(QVariant, QVariant(false))));
        QTRY_VERIFY(!root->property("floatingMap").value<QObject *>());
        QVERIFY(root->isVisible());
    }
    void mapLayoutToggle()
    {
        TestStore f;
        AtlasWindow w;
        QVERIFY(w.open());
        const auto key = lookup("gemma").embeddingKey();
        // Pairs share two distinctive words and are close in meaning, so they connect.
        const QStringList first{"lantern", "harbor", "violet", "copper", "meadow", "glacier", "saffron", "quartz", "falcon", "willow"};
        const QStringList second{"ferry", "orchard", "beacon", "thimble", "canyon", "marble", "juniper", "pebble", "tundra", "velvet"};
        for (int i = 0; i < 20; ++i) {
            f.clock.advanceSecs(-1);
            auto note = draft(QString("Sample entry about the %1 and the %2.").arg(first[i / 2], second[i / 2]),
                              i % 2 ? "project/one" : "project/two");
            // Shared words outside the titles connect only through meaning.
            note.title = QString("Entry %1").arg(i);
            auto m = f.store->create(note, theUser());
            VERIFY_OK(m);
            std::vector<float> vector(768);
            vector[(i / 2) % 4] = 1;
            vector[4 + i / 2] = .3f;
            vector[14 + i] = .05f;
            VERIFY_OK(f.store->putEmbedding(m->id, key, m->contentHash, vector));
        }
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto surface = root->findChild<Cortex *>("cortex");
        auto choice = root->findChild<QQuickItem *>("mapLayout");
        QVERIFY(surface && choice);
        // Without a model there is only the topic layout, so no choice.
        QVERIFY(!choice->isVisible());
        QVERIFY(w.mapByMeaning());

        w.modelName = "gemma";
        emit w.modelChanged();
        QTRY_VERIFY(choice->isVisible());
        QTRY_COMPARE(surface->semanticCount(), 20);
        QTRY_VERIFY(!surface->moving());
        const auto click = [&](const char *name) {
            auto button = visualItem(root, name);
            QVERIFY(button && button->isVisible());
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, button->mapToScene(button->boundingRect().center()).toPoint());
        };
        const auto capture = [&](const QString &name) {
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (dir.isEmpty()) return;
            QTest::qWait(100);
            QVERIFY(root->grabWindow().save(QDir(dir).filePath(name + ".png")));
        };
        capture("mapLayoutMeaning");

        QHash<QString, QPointF> meaning;
        for (const auto &row : root->property("library").toList()) {
            const auto id = row.toMap()["id"].toString();
            meaning[id] = surface->position(id);
        }
        // Which notes are connected, independent of where they sit.
        const auto lines = [&] {
            QStringList pairs;
            for (auto it = meaning.cbegin(); it != meaning.cend(); ++it)
                for (const auto &link : surface->connections(it.key()))
                    pairs << it.key() + ">" + link.toMap()["id"].toString();
            pairs.sort();
            return pairs;
        };
        const auto connected = lines();
        QVERIFY(connected.size() >= 10);

        // By topic: notes glide from their places by meaning, and the choice is remembered.
        click("mapByTopic");
        QVERIFY(!w.mapByMeaning());
        // Notes wait for their final places by topic, then glide there once.
        QVERIFY(surface->settling());
        for (auto it = meaning.cbegin(); it != meaning.cend(); ++it) QCOMPARE(surface->position(it.key()), it.value());
        QTRY_VERIFY(surface->moving());
        QTRY_VERIFY(!surface->settling());
        QCOMPARE(surface->semanticCount(), 0);
        // Only the places change: both layouts draw the same lines.
        QCOMPARE(lines(), connected);
        capture("mapLayoutTopic");

        // The floating map follows.
        QVERIFY(QMetaObject::invokeMethod(root, "setFloating", Q_ARG(QVariant, QVariant(true))));
        auto pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        auto floating = pip->findChild<Cortex *>("floatingCortex");
        QVERIFY(floating && !floating->meaning());
        QVERIFY(QMetaObject::invokeMethod(root, "showMap"));
        QTRY_VERIFY(root->isVisible());

        // And back by meaning, for both.
        click("mapByMeaning");
        QVERIFY(w.mapByMeaning());
        QTRY_COMPARE(surface->semanticCount(), 20);
        QTRY_COMPARE(floating->semanticCount(), 20);
        QTRY_VERIFY(!surface->moving());
        for (auto it = meaning.cbegin(); it != meaning.cend(); ++it) QCOMPARE(surface->position(it.key()), it.value());
        QVERIFY(QMetaObject::invokeMethod(root, "setFloating", Q_ARG(QVariant, QVariant(false))));
        root->resize(root->minimumSize());
        capture("mapLayoutMeaningNarrow");

        // The learning status sits at the bottom left, in line with the switches.
        auto map = root->findChild<QQuickItem *>("memoryMap");
        auto status = root->findChild<QQuickItem *>("mapLearningStatus");
        auto topics = visualItem(root, "topicsToggle");
        QVERIFY(map && status && topics && topics->isVisible());
        const auto place = [&](QQuickItem *item) { return item->mapRectToItem(map, item->boundingRect()); };
        QCOMPARE(place(status).x(), 20.);
        QCOMPARE(place(status).center().y(), place(topics).center().y());
        QVERIFY(place(status).right() < place(topics).left());
        // The open list leaves too little room, so it moves above them. A long message still fits.
        root->setProperty("browseAll", true);
        auto access = live(root);
        access->setProperty("agent", "Claude");
        access->setProperty("kind", "looked up");
        access->setProperty("ids", QStringList(meaning.keys()).mid(0, 12));
        auto message = visualItem(root, "mapLearningText");
        QVERIFY(message);
        QTRY_COMPARE(message->property("text").toString(), "Claude looked up 12 memories");
        QTRY_VERIFY(place(status).bottom() < place(topics).top());
        QTRY_VERIFY(!message->property("truncated").toBool());
        QCOMPARE(place(status).x(), 20.);
        // The dots and the topics panel stay clear of it.
        QVERIFY(surface->height() - surface->property("bottomInset").toReal() < place(status).top());
        capture("mapStatusBesideList");
        click("topicsToggle");
        auto panel = visualItem(root, "topicsPanel");
        QTRY_VERIFY(panel->isVisible());
        QVERIFY(place(panel).bottom() < place(status).top());
        capture("mapStatusBesideTopics");
        click("topicsToggle");
        // With enough room, it sits beside them again and the longest message fits.
        root->resize(1240, 742);
        access->setProperty("ids", QStringList(meaning.keys()).mid(0, 12));
        QTRY_COMPARE(message->property("text").toString(), "Claude looked up 12 memories");
        QTRY_COMPARE(place(status).center().y(), place(topics).center().y());
        QVERIFY(place(status).right() < place(topics).left());
        QVERIFY(!message->property("truncated").toBool());
    }
    // Grouped by topic, linked notes trade places within their topic to sit close together.
    void topicLayoutShortensLines()
    {
        // Two topics of eight places in a row. Linked notes start at opposite ends.
        QList<MapPin> pins;
        for (int i = 0; i < 16; ++i) pins.append({QString("n%1").arg(i), QVector3D(i, 0, 0), i / 8, i % 8 ? i - 1 : -1});
        const QList<QPair<int, int>> links{{0, 7}, {1, 6}, {2, 5}, {8, 15}, {3, 12}};
        const auto length = [&](const QList<QPair<int, int>> &lines) {
            float sum = 0;
            for (const auto &[a, b] : lines) sum += (pins[a].point - pins[b].point).length();
            return sum;
        };
        const auto before = pins;
        const float start = length(links);
        const auto moved = shortenLinks(pins, links);
        QList<QPair<int, int>> after;
        for (const auto &[a, b] : links) after.append({moved[a], moved[b]});
        QVERIFY2(length(after) < start * .5, qPrintable(QString("%1 -> %2").arg(start).arg(length(after))));
        for (int i = 0; i < pins.size(); ++i) {
            // Places, topics and springs stay; only who sits where changes.
            QCOMPARE(pins[i].point, before[i].point);
            QCOMPARE(pins[i].group, before[i].group);
            QCOMPARE(pins[i].parent, before[i].parent);
            QCOMPARE(pins[moved[i]].id, before[i].id);
        }
        // The link across topics pulls both ends toward the border.
        QVERIFY(pins[moved[3]].point.x() > 4 && pins[moved[12]].point.x() < 11);
    }
    // A new layout glides in from where the notes were, instead of jumping.
    void mapGlidesToNewLayout()
    {
        TestStore f;
        Cortex surface;
        surface.setSize(QSizeF(420, 320));
        const auto topic = [](int count) {
            QStringList ids;
            for (int i = 0; i < count; ++i) ids << QString("m_%1").arg(i, 8, 10, QChar('0'));
            return QVariantList{QVariantMap{{"name", "Garden"}, {"ids", ids}, {"color", "#2f80ed"}}};
        };
        surface.populate(topic(6), "keyword", true);
        QTRY_VERIFY(!surface.moving());
        QHash<QString, QPointF> before;
        for (const auto &id : topic(6).first().toMap()["ids"].toStringList()) before[id] = surface.position(id);

        surface.populate(topic(7), "keyword", true);
        QVERIFY(surface.moving());
        QCOMPARE(surface.pinCount(), 7);
        for (auto it = before.cbegin(); it != before.cend(); ++it) QCOMPARE(surface.position(it.key()), it.value());
        QTRY_VERIFY(!surface.moving());
        int moved = 0;
        for (auto it = before.cbegin(); it != before.cend(); ++it) moved += surface.position(it.key()) != it.value();
        QVERIFY(moved > 0);

        // 2D and 3D places don't correspond, so switching doesn't glide.
        surface.populate(topic(7), "keyword", false);
        QVERIFY(!surface.moving());
    }
    // Agents write to the database often. The library reloads after each
    // write, and the map must not blink when nothing on it changed.
    void mapRefreshKeepsView()
    {
        TestStore f;
        AtlasWindow w;
        QVERIFY(w.open());
        const auto key = lookup("gemma").embeddingKey();
        for (int i = 0; i < 30; ++i) {
            f.clock.advanceSecs(-1);
            auto note = draft(QString("Follows on from [[Step %1]].").arg((i + 1) % 30), i < 15 ? "project/one" : "project/two");
            note.title = QString("Step %1").arg(i);
            auto m = f.store->create(note, theUser());
            VERIFY_OK(m);
            std::vector<float> vector(768);
            vector[i % 5] = 1;
            vector[5 + i] = .05f;
            VERIFY_OK(f.store->putEmbedding(m->id, key, m->contentHash, vector));
        }
        w.modelName = "gemma";
        QVERIFY(w.saveFloatingMap(true, 240));
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        auto pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        auto surface = pip->findChild<Cortex *>("floatingCortex");
        QVERIFY(surface);
        QTRY_COMPARE(surface->semanticCount(), 30);
        QTRY_COMPARE(surface->connectionCount(), 30);
        QTRY_VERIFY(!surface->moving());
        const auto settled = pip->grabWindow();
        QSignalSpy replaced(surface, &Cortex::layoutChanged);
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(QString())), Q_ARG(QVariant, QVariant(false))));
        // Before and after the replacement layout arrives.
        QCOMPARE(surface->connectionCount(), 30);
        QCOMPARE(pip->grabWindow(), settled);
        QTRY_COMPARE(replaced.size(), 1);
        QCOMPARE(surface->connectionCount(), 30);
        QCOMPARE(pip->grabWindow(), settled);

        // A new note: the others stay put until their places by meaning
        // arrive, rather than jumping to a layout by topic first.
        QHash<QString, QPointF> before;
        for (const auto &row : root->property("library").toList()) {
            const auto id = row.toMap()["id"].toString();
            before[id] = surface->position(id);
        }
        auto note = draft("Follows on from [[Step 0]].", "project/one");
        note.title = "Step 30";
        auto added = f.store->create(note, theUser());
        VERIFY_OK(added);
        std::vector<float> vector(768);
        vector[0] = 1;
        VERIFY_OK(f.store->putEmbedding(added->id, key, added->contentHash, vector));
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(QString())), Q_ARG(QVariant, QVariant(false))));
        QCOMPARE(surface->pinCount(), 30);
        for (auto it = before.cbegin(); it != before.cend(); ++it) QCOMPARE(surface->position(it.key()), it.value());
        QTRY_COMPARE(surface->pinCount(), 31);
        QTRY_COMPARE(surface->semanticCount(), 31);
        QTRY_VERIFY(!surface->moving());
        QVERIFY(surface->connectionCount() >= 30);
    }
    void floatingMap()
    {
        TestStore f;
        auto fields = draft("Seed potatoes go in after the last frost.", "project/orchard");
        fields.title = "Planting window";
        auto note = f.store->create(fields, theUser());
        VERIFY_OK(note);
        auto pear = f.store->create(draft("Prune the pear tree in February.", "general"), theUser());
        VERIFY_OK(pear);
        Window w;
        QVERIFY(w.open());
        auto restore = qScopeGuard([] { QGuiApplication::setQuitOnLastWindowClosed(true); });
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        QTRY_COMPARE(root->property("library").toList().size(), 2);
        QVERIFY(!root->property("floatingMap").value<QObject *>());
        QVERIFY(QGuiApplication::quitOnLastWindowClosed());

        auto toggle = root->findChild<QQuickItem *>("floatMap");
        QVERIFY(toggle && toggle->isVisible());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, toggle->mapToScene(toggle->boundingRect().center()).toPoint());
        QTRY_VERIFY(root->property("floatingMap").value<QObject *>());
        auto pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        QVERIFY(w.floatingMap()["enabled"].toBool());
        QVERIFY(!QGuiApplication::quitOnLastWindowClosed());
        // The floating map takes the main window's place, and Brain keeps running without it.
        QTRY_VERIFY(!root->isVisible());
        QVERIFY(pip->isVisible());
        const auto available = [&] { return pip->screen()->availableGeometry(); };
        QCOMPARE(pip->position(), desktop::cornerPosition("top-right", pip->size(), available()));

        // Dots only: no topic labels, titles or memory text anywhere in the window.
        auto surface = pip->findChild<Cortex *>("floatingCortex");
        QVERIFY(surface && !surface->topicLabels());
        QTRY_COMPARE(surface->pinCount(), 2);
        QVERIFY(surface->titleLabels().isEmpty());
        for (int x = 0; x < surface->width(); x += 5)
            for (int y = 0; y < surface->height(); y += 5)
                QVERIFY(!surface->hit(x, y).startsWith("group:"));
        auto shown = [&] {
            QStringList text;
            for (auto item : pip->contentItem()->findChildren<QQuickItem *>())
                if (auto value = item->property("text"); value.isValid())
                    text << value.toString();
            return text.join('\n');
        };
        const auto capture = [&](QQuickWindow *window, const QString &name) {
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (dir.isEmpty()) return;
            QTest::qWait(150);
            QVERIFY(window->grabWindow().save(QDir(dir).filePath(name + ".png")));
        };
        QCOMPARE(pip->findChild<QQuickItem *>("floatingStatus")->property("text").toString(), "Waiting for agents");
        // Just the map: a see-through background and no status until there is something to show.
        auto pill = pip->findChild<QQuickItem *>("floatingStatusPill");
        QVERIFY(pill && !pill->property("shown").toBool());
        QTRY_VERIFY(!pill->isVisible());
        const auto idle = pip->grabWindow();
        for (const auto &corner : {QPoint(2, 2), QPoint(idle.width() - 3, 2), QPoint(2, idle.height() - 3)})
            QCOMPARE(idle.pixelColor(corner).alpha(), 0);
        capture(pip, "floatingIdle");
        // Faint until pointed at, and faint again once the pointer leaves, even after
        // a press, which also counts as pointing at it.
        const auto closeMap = pip->findChild<QQuickItem *>("closeFloatingMap");
        QVERIFY(closeMap && !closeMap->isVisible());
        QTRY_COMPARE(pip->opacity(), .62);
        const QPointF inside(120, 120);
        QEnterEvent enter(inside, inside, pip->mapToGlobal(inside));
        QCoreApplication::sendEvent(pip, &enter);
        QTRY_COMPARE(pip->opacity(), 1.0);
        QVERIFY(closeMap->isVisible());
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, inside.toPoint());
        QTest::qWait(400);
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, inside.toPoint());
        QCOMPARE(pip->opacity(), 1.0);
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(pip, &leave);
        QTRY_COMPARE(pip->opacity(), .62);
        QVERIFY(!closeMap->isVisible());
        QTRY_VERIFY(!pill->isVisible());
        emit w.recalled("claude", {note->id});
        QCOMPARE(pip->findChild<QQuickItem *>("floatingStatus")->property("text").toString(), "Claude recalled 1 memory");
        QTRY_COMPARE(pip->opacity(), 1.0);
        QVERIFY(pill->property("shown").toBool());
        QTRY_VERIFY(pill->isVisible());
        capture(pip, "floatingRecall");
        root->setProperty("dark", true);
        capture(pip, "floatingRecallDark");
        root->setProperty("dark", false);
        for (const auto &secret : {"Planting", "potatoes", "orchard", "Prune", "General", "Orchard"})
            QVERIFY2(!shown().contains(secret, Qt::CaseInsensitive), secret);

        // It follows the main map into 2D. With no topic labels it drops their
        // side margins, which at this width would squeeze every dot into one column.
        auto mainMap = root->findChild<QQuickItem *>("memoryMap");
        QVERIFY(QMetaObject::invokeMethod(mainMap, "switchView", Q_ARG(QVariant, QVariant(true))));
        QTRY_VERIFY(pip->property("flat").toBool());
        QTRY_COMPARE(surface->pinCount(), 2);
        const auto seed = surface->position(note->id), tree = surface->position(pear->id);
        QVERIFY2(std::abs(seed.x() - tree.x()) > 15, qPrintable(QString::number(seed.x() - tree.x())));
        for (const auto &point : {seed, tree})
            QVERIFY(QRectF(0, 0, surface->width(), surface->height()).contains(point));
        for (int x = 0; x < surface->width(); x += 5)
            for (int y = 0; y < surface->height(); y += 5)
                QVERIFY(!surface->hit(x, y).startsWith("group:"));
        QVERIFY(surface->titleLabels().isEmpty());
        emit w.recalled("codex", {pear->id});
        QCOMPARE(pip->findChild<QQuickItem *>("floatingStatus")->property("text").toString(), "Codex recalled 1 memory");
        QVERIFY2(!shown().contains("Prune", Qt::CaseInsensitive), "Prune");
        capture(pip, "floatingFlat");
        root->setProperty("dark", true);
        capture(pip, "floatingFlatDark");
        root->setProperty("dark", false);
        QVERIFY(QMetaObject::invokeMethod(mainMap, "switchView", Q_ARG(QVariant, QVariant(false))));
        QTRY_VERIFY(!pip->property("flat").toBool());

        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QVERIFY(!root->isVisible());

        // Holding picks it up: letting go without moving opens nothing.
        auto drag = pip->findChild<QQuickItem *>("floatingDrag");
        QVERIFY(drag);
        // The drag follows the real cursor, which the offscreen platform only moves when told.
        const auto pointer = [&](QPoint local) { QCursor::setPos(pip->mapToGlobal(local)); };
        pointer(QPoint(120, 120));
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
        QTRY_VERIFY(drag->property("held").toBool());
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
        QTest::qWait(50);
        QVERIFY(!root->isVisible());

        // It stays where it is dropped, opens nothing, and remembers the spot.
        const auto start = pip->position();
        pointer(QPoint(120, 120));
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
        pointer(QPoint(120 - 300, 120 + 200));
        QTest::mouseMove(pip, QPoint(120 - 300, 120 + 200));
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120 - 300, 120 + 200));
        QCOMPARE(pip->position(), start + QPoint(-300, 200));
        QCOMPARE(pip->property("corner").toString(), desktop::nearestCorner(pip->geometry(), available()));
        QCOMPARE(w.floatingMap()["position"].toPoint(), pip->position());
        QTest::qWait(50);
        QVERIFY(!root->isVisible());

        // Mostly past the left edge is fine, as long as some of it stays on screen to grab.
        pointer(QPoint(120, 120));
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120, 120));
        pointer(QPoint(120 - 5000, 120));
        QTest::mouseMove(pip, QPoint(120 - 5000, 120));
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, QPoint(120 - 5000, 120));
        QCOMPARE(pip->x(), available().left() + 48 - pip->width());
        QCOMPARE(pip->y(), start.y() + 200);
        const auto nearest = pip->property("corner").toString();
        QVERIFY(nearest.endsWith("left"));
        QCOMPARE(w.floatingMap()["position"].toPoint(), pip->position());

        // The grip faces the middle of the screen and keeps the outer corner in place.
        auto grip = pip->findChild<QQuickItem *>("floatingResize");
        QVERIFY(grip);
        const bool top = nearest.startsWith("top");
        const auto outer = [&] { return top ? pip->geometry().topLeft() : pip->geometry().bottomLeft(); };
        const auto kept = outer();
        const auto handle = grip->mapToScene(grip->boundingRect().center()).toPoint();
        QVERIFY(QRect(QPoint(pip->width() / 2, top ? pip->height() / 2 : 0), pip->size() / 2).contains(handle));
        const auto outward = handle + QPoint(60, top ? 60 : -60);
        QTest::mouseMove(pip, handle);
        QTRY_VERIFY(grip->isVisible());
        QTest::mousePress(pip, Qt::LeftButton, Qt::NoModifier, handle);
        QTest::mouseMove(pip, outward);
        QTest::mouseRelease(pip, Qt::LeftButton, Qt::NoModifier, outward);
        QCOMPARE(pip->width(), 300);
        QCOMPARE(outer(), kept);
        QCOMPARE(w.floatingMap()["size"].toInt(), 300);
        QCOMPARE(w.floatingMap()["position"].toPoint(), pip->position());
        const auto dropped = pip->position();

        // A quick click brings the full map back.
        QTest::mouseClick(pip, Qt::LeftButton, Qt::NoModifier, QPoint(150, 150));
        QTRY_VERIFY(root->isVisible());
        QCOMPARE(root->property("page").toInt(), 0);
        QTRY_VERIFY(root->findChild<QQuickItem *>("memoryMap")->isVisible());
        capture(root, "floatingToggle");

        auto closer = pip->findChild<QQuickItem *>("closeFloatingMap");
        QVERIFY(closer);
        const auto corner = closer->mapToScene(closer->boundingRect().center()).toPoint();
        QTest::mouseMove(pip, corner);
        QTRY_VERIFY(closer->isVisible());
        QTest::mouseClick(pip, Qt::LeftButton, Qt::NoModifier, corner);
        QTRY_VERIFY(!root->property("floatingMap").value<QObject *>());
        QVERIFY(!w.floatingMap()["enabled"].toBool());
        QCOMPARE(w.floatingMap()["size"].toInt(), 300);
        QVERIFY(QGuiApplication::quitOnLastWindowClosed());
        QVERIFY(root->isVisible());

        // Opened again, it comes back where it was left.
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, toggle->mapToScene(toggle->boundingRect().center()).toPoint());
        QTRY_VERIFY(root->property("floatingMap").value<QObject *>());
        pip = qobject_cast<QQuickWindow *>(root->property("floatingMap").value<QObject *>());
        QVERIFY(pip && QTest::qWaitForWindowExposed(pip));
        QCOMPARE(pip->position(), dropped);
        QCOMPARE(pip->width(), 300);
        QCOMPARE(pip->property("corner").toString(), nearest);
        QTRY_VERIFY(!root->isVisible());
        // Closed from the main window rather than the map, so Brain stays open.
        QVERIFY(QMetaObject::invokeMethod(root, "showMap"));
        QTRY_VERIFY(root->isVisible());
        QVERIFY(QMetaObject::invokeMethod(root, "setFloating", Q_ARG(QVariant, QVariant(false))));
        QTRY_VERIFY(!root->property("floatingMap").value<QObject *>());
    }
    void maintenanceFromDetail()
    {
        TestStore f;
        auto fields = draft("The public garden visitor entrance opens at eight every morning.", "general");
        fields.title = "Garden hours";
        auto note = f.store->create(fields, theUser());
        VERIFY_OK(note);
        fields.body = "The public garden visitor entrance opens at nine every morning.";
        VERIFY_OK(f.store->create(fields, theUser()));
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto hint = root->findChild<QQuickItem *>("maintenanceHint");
        auto compare = root->findChild<QQuickItem *>("compareMemory");
        QVERIFY(hint && compare && !hint->isVisible());
        QVERIFY(QMetaObject::invokeMethod(root, "openMemory", Q_ARG(QVariant, QVariant(note->id))));
        QTRY_VERIFY(hint->isVisible() && compare->isVisible());
        QVERIFY(hint->property("text").toString().contains("contradict"));
        QCOMPARE(compare->property("text").toString(), "Open the other note");
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                          compare->mapToScene(compare->boundingRect().center()).toPoint());
        // Housekeeping stays in the library: the other note opens in place of a compare screen.
        QTRY_VERIFY(root->property("current").toMap()["id"].toString() != note->id);
        QCOMPARE(root->property("page").toInt(), 0);
        QVERIFY(root->property("current").toMap()["body"].toString().contains("nine"));
    }
    void mapFirstNavigation()
    {
        TestStore f;
        QVERIFY(f.opened);
        VERIFY_OK(f.store->create(draft("Orchard pruning schedule", "general"), theUser()));
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto panel = visualItem(root, "memoryPanel");
        auto map = visualItem(root, "memoryMap");
        auto query = visualItem(root, "query");
        auto browse = visualItem(root, "browseMemories");
        auto list = visualItem(root, "results");
        QVERIFY(panel && map && query && browse && list);
        QVERIFY(query->hasActiveFocus());
        QVERIFY(!panel->isVisible());
        QTRY_COMPARE(map->width(), root->width());
        auto toggle = [&] {
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                              browse->mapToScene(browse->boundingRect().center()).toPoint());
        };
        toggle();
        QTRY_VERIFY(list->isVisible());
        QTRY_VERIFY(map->width() < root->width());
        toggle();
        QTRY_VERIFY(!panel->isVisible());
        QTest::keyClick(root, Qt::Key_Down);
        QTRY_VERIFY(list->hasActiveFocus());
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
        QVERIFY(query->hasActiveFocus());
        QTest::keyClick(root, Qt::Key_Z);
        QTRY_VERIFY(panel->isVisible());
        QTRY_COMPARE(list->property("count").toInt(), 0);
        QTest::keyClick(root, Qt::Key_Backspace);
        QTRY_VERIFY(!panel->isVisible());
        for (auto key : {Qt::Key_O, Qt::Key_R, Qt::Key_C, Qt::Key_H, Qt::Key_A, Qt::Key_R, Qt::Key_D})
            QTest::keyClick(root, key);
        QTest::keyClick(root, Qt::Key_Return);
        QTRY_VERIFY(root->property("detailOpen").toBool());
        QVERIFY(panel->isVisible());
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(map->isVisible());
        QVERIFY(panel->isVisible());
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!panel->isVisible());
        QTRY_COMPARE(map->width(), root->width());
        for (int page : {1, 2, 0}) {
            QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(page))));
            QCOMPARE(panel->isVisible(), page != 0);
        }
    }

    void cortexSkipsHiddenFaces()
    {
        // Rotating redraws the cortex every frame. Skipping the triangles that face
        // away must not change a pixel, from any side, in either theme.
        for (const auto &[yaw, pitch] : {std::pair{0.f, 0.f}, {1.2f, .3f}, {2.5f, -1.f}, {4.f, .9f}, {-2.f, -2.05f}}) {
            for (bool dark : {false, true}) {
                const auto fast = cortexImage(yaw, pitch, 384, dark);
                const auto full = cortexImage(yaw, pitch, 384, dark, true);
                QCOMPARE(fast, full);
                int drawn = 0;
                for (int y = 0; y < fast.height(); y += 4)
                    for (int x = 0; x < fast.width(); x += 4)
                        drawn += qAlpha(fast.pixel(x, y)) > 0;
                QVERIFY2(drawn > 1000, qPrintable(QString::number(drawn)));
            }
        }
    }
    void atlasAndCopy()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto map = root->findChild<QQuickItem *>("memoryMap");
        auto surface = root->findChild<Cortex *>("cortex");
        QVERIFY(map && map->isVisible() && surface);
        auto capture = [&](QString name) {
            QTest::qWait(120);
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(name + ".png")));
        };
        capture("empty");
        const QStringList topics{"project/player", "prefs", "project/garden", "travel", "project/brain", "home"};
        const QStringList titles{"Subtitle timing", "GitHub CLI preference", "Orchid watering schedule",
                                 "Lisbon train connections", "Local search model", "Guest room lighting"};
        const QStringList bodies{"Adjust subtitle timing in the playback panel. Positive offsets delay subtitles.",
            "Use the GitHub CLI for issues and pull requests.", "Water orchids when the bark feels dry, usually every nine days.",
            "Take the train from Oriente station for connections to Porto.", "Local search works offline in English and Spanish.",
            "The dimmer next to the bookshelf controls the guest room lamps."};
        QStringList ids;
        QVariantList items;
        for (int i=0; i<119; ++i) {
            const int j=i%topics.size();
            f.clock.advanceSecs(-1);
            auto fields=draft(bodies[j]+(i<6 ? QString() : QString(" Reference %1.").arg(i)), topics[j]);
            fields.title=titles[j]+(i<6 ? QString() : QString(" %1").arg(i));
            auto m=f.store->create(fields,theUser());
            VERIFY_OK(m);
            ids << m->id;
            if (i<2) items << m->toJson().toVariantMap();
        }
        VERIFY_OK(f.store->setSetting("learning","on"));
        emit w.learningChanged();
        QVERIFY(QMetaObject::invokeMethod(root,"navigate",Q_ARG(QVariant,QVariant(0))));
        capture("desktop");
        auto changeMap = [&](bool flat) {
            auto button = visualItem(root, flat ? "map2D" : "map3D");
            QVERIFY(button && button->isVisible());
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,
                              button->mapToScene(button->boundingRect().center()).toPoint());
            QTRY_COMPARE(map->property("flat").toBool(),flat);
            QCOMPARE(w.flatMap(),flat);
            QVERIFY(button->property("checked").toBool());
        };
        QTRY_VERIFY(!surface->settling());
        const auto original = surface->position(ids.first());
        changeMap(true);
        QTRY_VERIFY(!surface->settling());
        capture("flat");
        const auto flatPoint = surface->position(ids.first());
        QVERIFY(flatPoint != original);
        // The map runs under the floating controls instead of stopping above
        // them, but the graph itself still fits clear of them.
        auto reset = visualItem(root,"resetMap");
        QVERIFY(reset);
        const double mapBottom = map->mapToScene(QPointF(0,map->height())).y();
        const double controlsTop = reset->parentItem()->parentItem()->mapToScene(QPointF(0,0)).y();
        const double mapTop = map->mapToScene(QPointF(0,0)).y();
        auto heading = visualItem(root,"mapHeading");
        QVERIFY(heading);
        const double headingBottom = heading->mapToScene(QPointF(0,heading->height())).y();
        QCOMPARE(surface->mapToScene(QPointF(0,surface->height())).y(), mapBottom);
        QCOMPARE(surface->mapToScene(QPointF(0,0)).y(), mapTop);
        QVERIFY(surface->bottomInset() >= mapBottom - controlsTop);
        QVERIFY(surface->topInset() >= headingBottom - mapTop);
        for (const auto &id : ids) {
            const double y = surface->mapToScene(surface->position(id)).y();
            QVERIFY(y > headingBottom && y < controlsTop);
        }
        double within = 0, across = 0;
        for (const auto &id : ids) {
            const auto point = surface->position(id);
            QVERIFY(surface->boundingRect().contains(point));
            QVERIFY(!surface->behind(id));
            QCOMPARE(surface->hit(point.x(),point.y()),id);
            double same = 1e6, other = 1e6;
            const int group = ids.indexOf(id)%6;
            for (int i=0; i<ids.size(); ++i) {
                if (ids[i]==id) continue;
                auto &closest = i%6==group ? same : other;
                closest = std::min(closest,QLineF(point,surface->position(ids[i])).length());
            }
            within += same;
            across += other;
        }
        QVERIFY(across > within*1.6);
        const QPoint from = surface->mapToScene(flatPoint).toPoint();
        QVERIFY(surface->titleLabels().isEmpty());
        QTest::mouseMove(root,from);
        QTRY_COMPARE(map->property("hoverId").toString(),ids.first());
        const auto nearby = surface->neighborhood(ids.first());
        QVERIFY(nearby.size()>1 && nearby.size()<20);
        for (const auto &id : nearby) QCOMPARE(ids.indexOf(id)%6,0);
        capture("flatHover");
        QTest::mouseMove(root,QPoint(35,35));
        QTRY_VERIFY(map->property("hoverId").toString().isEmpty());
        QTest::mousePress(root,Qt::LeftButton,Qt::NoModifier,from);
        QTest::mouseMove(root,from+QPoint(41,27));
        QTest::mouseRelease(root,Qt::LeftButton,Qt::NoModifier,from+QPoint(41,27));
        QCOMPARE(surface->position(ids.first()),flatPoint+QPointF(41,27));
        auto movedPoint = surface->position(ids.first());
        QVERIFY(QMetaObject::invokeMethod(map,"adjust",Q_ARG(QVariant,QVariant(.25)),
                                         Q_ARG(QVariant,QVariant(movedPoint.x())),Q_ARG(QVariant,QVariant(movedPoint.y()))));
        QCOMPARE(map->property("flatZoom").toDouble(),1.25);
        QVERIFY(QLineF(movedPoint,surface->position(ids.first())).length() < .01);
        QVERIFY(!surface->titleLabels().isEmpty());
        map->setProperty("flatZoom",2.);
        capture("flatTitles");
        const auto labels = surface->titleLabels();
        QVERIFY(!labels.isEmpty());
        for (const auto &label : labels) {
            const auto mid = label.box.center();
            QVERIFY(surface->boundingRect().contains(label.box));
            QCOMPARE(surface->hit(mid.x(),mid.y()),label.id);
            for (const auto &other : labels)
                if (other.id!=label.id) QVERIFY(!label.box.intersects(other.box));
            for (const auto &id : ids) QVERIFY(!label.box.contains(surface->position(id)));
        }
        QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,surface->mapToScene(labels.first().box.center()).toPoint());
        QTRY_VERIFY(root->property("detailOpen").toBool());
        QCOMPARE(root->property("current").toMap()["id"].toString(),labels.first().id);
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(map->isVisible());
        QVERIFY(QMetaObject::invokeMethod(map,"centerMap"));
        QCOMPARE(surface->position(ids.first()),flatPoint);
        changeMap(false);
        QTRY_VERIFY(!surface->settling());
        QCOMPARE(surface->position(ids.first()),original);
        QVERIFY(QMetaObject::invokeMethod(root, "filterTopic", Q_ARG(QVariant,QVariant("Player"))));
        QCOMPARE(root->property("filtered").toList().size(),20);
        QVERIFY(visualItem(root, "results")->isVisible());
        QVERIFY(QMetaObject::invokeMethod(root, "filterTopic", Q_ARG(QVariant,QVariant("Player"))));
        QVERIFY(!visualItem(root, "results")->isVisible());
        QCOMPARE(root->property("library").toList().size(),119);
        const auto pos=surface->position(ids.first());
        QVERIFY(pos.x()>0 && pos.y()>0);
        QCOMPARE(surface->hit(pos.x(),pos.y()),ids.first());
        map->setProperty("yaw",1.2);
        QVERIFY(surface->position(ids.first())!=pos);
        capture("rotated");
        QVERIFY(QMetaObject::invokeMethod(map,"centerMap"));
        root->resize(990,650);
        capture("compact");
        for (const auto &id : ids) {
            const auto point = surface->position(id);
            QCOMPARE(surface->hit(point.x(),point.y()),id);
        }
        root->resize(1150,742);
        emit w.recalled("claude",{ids.first()});
        capture("recall");
        QVERIFY(live(root)->property("automatic").toBool());
        auto preview = root->findChild<QObject *>("deliveryPreview");
        QVERIFY(preview);
        const auto sent = preview->property("text").toString();
        QVERIFY(sent.contains(titles.first()));
        emit w.lookedUp("codex", {ids.last()});
        QVERIFY(!live(root)->property("automatic").toBool());
        QCOMPARE(preview->property("text").toString(), sent);
        emit w.recalled("claude", {ids.first()});
        QCOMPARE(map->property("liveIds").toStringList(),QStringList{ids.first()});
        // Recall may rotate the map after the resize. Click the current position.
        QVERIFY(QMetaObject::invokeMethod(map, "takeControl"));
        const auto target = surface->position(ids.first());
        QCOMPARE(surface->hit(target.x(), target.y()), ids.first());
        QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,surface->mapToScene(target).toPoint());
        QTRY_VERIFY(root->property("detailOpen").toBool());
        QVERIFY(!visualItem(root, "results")->isVisible());
        capture("detail");
        QVERIFY(QMetaObject::invokeMethod(root,"navigate",Q_ARG(QVariant,QVariant(0))));
        QTest::mouseMove(root,QPoint(41,32));
        QVERIFY(QMetaObject::invokeMethod(root, "note"));
        QVERIFY(!visualItem(root, "results")->isVisible());
        capture("new");
        auto cancel = root->findChild<QQuickItem *>("cancelEdit");
        QVERIFY(cancel && cancel->isVisible());
        QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,cancel->mapToScene(cancel->boundingRect().center()).toPoint());
        QVERIFY(!root->property("editing").toBool());
        auto query=root->findChild<QObject *>("query");
        query->setProperty("text","subtitle timing");
        QVERIFY(QMetaObject::invokeMethod(query,"textEdited"));
        QTRY_COMPARE(root->property("filtered").toList().size(),20);
        for (const auto &id : ids.mid(0,2))
            QVERIFY(QMetaObject::invokeMethod(root,"togglePick",Q_ARG(QVariant,QVariant(id))));
        capture("results");
        changeMap(true);
        capture("flatResults");
        QCOMPARE(root->property("filtered").toList().size(),20);
        QCOMPARE(root->property("picked").toList().size(),2);
        const auto match = surface->position(ids.first());
        QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,surface->mapToScene(match).toPoint());
        QTRY_VERIFY(root->property("detailOpen").toBool());
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(map->isVisible());
        changeMap(false);
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!visualItem(root, "results")->isVisible());
        QCOMPARE(root->property("picked").toList().size(), 2);
        QVERIFY(visualItem(root, "browseMemories")->property("text").toString().contains("2 selected"));
        QVERIFY(w.copyContext(items,false));
        const auto contents=QGuiApplication::clipboard()->text();
        QVERIFY(contents.contains(bodies[0]) && contents.contains(bodies[1]));
        auto fields = draft("Protected clipboard test","general");
        fields.sensitivity=Sensitivity::Private;
        auto priv=f.store->create(fields,theUser());
        VERIFY_OK(priv);
        QVariantList restricted{priv->toJson().toVariantMap()};
        QVERIFY(!w.copyContext(restricted,false));
        QCOMPARE(QGuiApplication::clipboard()->text(),contents);
        QVERIFY(w.copyContext(restricted,true));
        VERIFY_OK(f.store->archive(priv->id,priv->rev,theUser()));
        QVERIFY(!w.copyContext(restricted,true));
        fields.body="Sealed clipboard test";
        fields.sensitivity=Sensitivity::Sealed;
        auto sealed=f.store->create(fields,theUser());
        VERIFY_OK(sealed);
        QVERIFY(!w.copyContext({sealed->toJson().toVariantMap()},true));
    }

    void projectSearch()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        VERIFY_OK(f.store->create(draft("Use gh pr checks", "project/player"), theUser()));
        VERIFY_OK(f.store->create(draft("Use GitHub CLI by default", "prefs"), theUser()));
        VERIFY_OK(f.store->create(draft("Use gh pr merge", "project/reader"), theUser()));
        VERIFY_OK(f.store->create(draft("Player repo setup", "project/player"), theUser()));
        VERIFY_OK(f.store->create(draft("Brain supports the CLI and desktop app", "general"), theUser()));
        VERIFY_OK(f.store->create(draft("Brain main view", "project/brain"), theUser()));
        VERIFY_OK(f.store->create(draft("Brain feature ideas", "project/brain"), theUser()));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = engine.rootObjects().first();
        auto query = root->findChild<QObject *>("query");
        QVERIFY(query);
        auto checkCount = [&](QString text, int count) {
            query->setProperty("text", text);
            QVERIFY(QMetaObject::invokeMethod(query, "textEdited"));
            QTRY_COMPARE(root->property("filtered").toList().size(), count);
        };
        checkCount("brain", 3);
        checkCount("brain cli", 1);
        QCOMPARE(root->property("filtered").toList().first().toMap()["matchLabel"].toString(), "Matched brain, cli");
        checkCount("gh cli usage on player repo", 2);
        checkCount("gh cli usage", 3);
        checkCount("gh cli usage in player", 2);
        for (const auto &row : root->property("filtered").toList())
            QVERIFY(row.toMap()["area"] != "project/reader");
    }

    void mapConnectionHover()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto forum = f.store->create(draft("Media holder forum for TV shows.", "project/library"),theUser());
        auto topics = f.store->create(draft("Media holder topic list.", "project/downloads"),theUser());
        VERIFY_OK(forum);
        VERIFY_OK(topics);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto surface = root->findChild<Cortex *>("cortex");
        auto map = visualItem(root,"memoryMap");
        auto reason = visualItem(root,"mapConnectionReason");
        auto title = visualItem(root,"mapTooltipText");
        QVERIFY(surface && map && reason && title);
        for (bool flat : {true,false}) {
            QSignalSpy laid(surface,&Cortex::layoutChanged);
            QVERIFY(QMetaObject::invokeMethod(map,"switchView",Q_ARG(QVariant,QVariant(flat))));
            // Once when the view switches, again when its connections arrive.
            QTRY_COMPARE(laid.size(),2);
            QCOMPARE(surface->connectionCount(),1);
            const auto a = surface->position(forum->id), b = surface->position(topics->id);
            const auto from = surface->connections(forum->id);
            QCOMPARE(from.size(),1);
            QCOMPARE(from.first().toMap()["id"].toString(),topics->id);
            QTest::mouseMove(root,surface->mapToScene(a).toPoint());
            QTRY_VERIFY(reason->isVisible() && reason->property("text").toString().contains("holder"));
            // The bend follows the order of the two topics on the map.
            const auto delta = a-b;
            const auto bend = QPointF(-delta.y(),delta.x())*(flat ? .04 : .09);
            auto mid = (a+b)*.5 + bend;
            if (surface->edgeAt(mid.x(),mid.y()).isEmpty()) mid = (a+b)*.5 - bend;
            const auto hit = surface->edgeAt(mid.x(),mid.y());
            QVERIFY(!hit.isEmpty());
            QTest::mouseMove(root,surface->mapToScene(mid).toPoint());
            QTRY_VERIFY(title->property("text").toString().contains("↔"));
            QCOMPARE(reason->property("text").toString(),hit["reason"].toString());
            surface->setTopicLabels(false);
            QVERIFY(surface->connections(forum->id).isEmpty());
            QVERIFY(surface->edgeAt(mid.x(),mid.y()).isEmpty());
            surface->setTopicLabels(true);
        }
    }

    void semanticAtlas()
    {
        TestStore f;
        AtlasWindow w;
        QVERIFY(w.open());
        const auto key = lookup("gemma").embeddingKey();
        QStringList ids;
        const QStringList projects{"player", "brain", "books", "garden", "travel", "home"};
        const QStringList subjects{"Release checklist", "Offline search", "Design review",
                                   "Reading list", "Calendar reminders", "Keyboard shortcuts",
                                   "Screen layout", "Weekly summary", "Account settings", "Storage limits"};
        // Each subject appears in all six projects. Topic layout alone
        // would put each of the six near-identical vectors far apart.
        for (int i=0; i<120; ++i) {
            f.clock.advanceSecs(-1);
            auto note = draft(QString("Sample entry %1 for the atlas.").arg(i), "project/"+projects[i/20]);
            note.title = subjects[i%10];
            auto m = f.store->create(note,theUser());
            VERIFY_OK(m);
            ids << m->id;
            std::vector<float> vector(768);
            vector[i%10] = 1;
            vector[10+i/20] = .1f;
            vector[20+i] = .05f;
            VERIFY_OK(f.store->putEmbedding(m->id,key,m->contentHash,vector));
        }
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto surface = root->findChild<Cortex *>("cortex");
        auto map = root->findChild<QQuickItem *>("memoryMap");
        QVERIFY(surface && map);
        const auto groups = root->property("clusters").toList();
        QCOMPARE(groups.size(),6);
        auto distance = [&](int offset) {
            double sum = 0;
            for (int i=0; i<ids.size(); ++i)
                sum += (surface->location(ids[i]) - surface->location(ids[(i+offset)%ids.size()])).length();
            return sum / ids.size();
        };
        QTRY_VERIFY(!surface->settling());
        const double baseline = distance(20);
        w.modelName = "gemma";
        emit w.modelChanged();
        QTRY_COMPARE(surface->semanticCount(),120);
        qInfo() << "Across projects, mean same-subject distance before/after and unrelated"
                << baseline << distance(20) << distance(1);
        QVERIFY(distance(20)<baseline*.65);
        QVERIFY(distance(20)<distance(1)*.65);
        int left=0, rear=0;
        QString far;
        for (const auto &id : ids) {
            const auto point = surface->location(id);
            QVERIFY(!point.isNull());
            if (point.x()<0) ++left;
            if (surface->behind(id)) { ++rear; far=id; }
        }
        QCOMPARE(left,60);
        QVERIFY(rear>40 && rear<80);
        auto capture = [&](QString name) {
            QTest::qWait(60);
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(name+".png")));
        };
        capture("meaning");
        QVERIFY(QMetaObject::invokeMethod(map, "switchView", Q_ARG(QVariant, QVariant(true))));
        QTRY_COMPARE(surface->semanticCount(),120);
        // Notes glide from their topic places to their places by meaning.
        QTRY_VERIFY(!surface->moving());
        auto planarDistance = [&](int offset) {
            double sum = 0;
            for (int i=0; i<ids.size(); ++i)
                sum += QLineF(surface->position(ids[i]), surface->position(ids[(i+offset)%ids.size()])).length();
            return sum / ids.size();
        };
        QVERIFY(planarDistance(20) < planarDistance(1)*.65);
        capture("flatMeaning");
        const auto first = surface->position(ids.first());
        QTest::mouseMove(root,surface->mapToScene(first).toPoint());
        QTRY_COMPARE(map->property("hoverId").toString(),ids.first());
        const auto nearby = surface->neighborhood(ids.first());
        QVERIFY(nearby.size()>1);
        for (const auto &id : nearby) QCOMPARE(ids.indexOf(id)%10,0);
        capture("flatMeaningHover");
        auto tip = visualItem(root,"mapTooltip");
        QVERIFY(tip && tip->isVisible());
        for (const auto &id : nearby)
            QVERIFY(!tip->boundingRect().contains(tip->mapFromItem(surface,surface->position(id))));
        QTest::mouseMove(root,QPoint(35,35));
        QVERIFY(QMetaObject::invokeMethod(map, "switchView", Q_ARG(QVariant, QVariant(false))));
        QTRY_COMPARE(surface->semanticCount(),120);
        emit w.recalled("codex",{far});
        QTRY_VERIFY(map->property("yaw").toDouble()!=0);
        const QPoint start=surface->mapToScene(QPointF(60,95)).toPoint();
        QTest::mousePress(root,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(root,start+QPoint(40,0));
        QTest::mouseRelease(root,Qt::LeftButton,Qt::NoModifier,start+QPoint(40,0));
        const auto dragged = map->property("yaw").toDouble();
        QVERIFY(map->property("manualView").toBool());
        QTest::qWait(120);
        QCOMPARE(map->property("yaw").toDouble(),dragged);
        QVERIFY(QMetaObject::invokeMethod(map,"centerMap"));
        emit w.recalled("codex",{far});
        const QPointF center(surface->width()/2,frameY(surface,.5));
        QTRY_VERIFY(QLineF(surface->position(far),center).length()<1.);
        QVERIFY(!surface->behind(far));
        capture("meaningRecall");
        QVERIFY(QMetaObject::invokeMethod(map,"centerMap"));
        QVERIFY(surface->behind(far));
        live(root)->setProperty("ids",QStringList{});
        const auto farRow = root->property("library").toList().at(ids.indexOf(far));
        root->setProperty("dataRows",QVariantList{farRow});
        root->findChild<QObject *>("query")->setProperty("text","keyboard");
        root->setProperty("searchApplied", true);
        // Before the periodic refresh can run the real search and replace the single result.
        QTRY_COMPARE(root->property("filtered").toList().size(), 1);
        QTRY_VERIFY(surface->width() < center.x() * 2);
        // The periodic refresh can rerun the real search and put another note first. The map
        // then keeps that one in view instead; it only turns for a match it can't show.
        const auto revealed = [&] {
            const auto id = map->property("firstMatch").toString();
            const auto point = surface->position(id);
            if (id == far) return !surface->behind(far) && QLineF(point, QPointF(surface->width()/2, frameY(surface,.5))).length()<1.;
            return !id.isEmpty() && !surface->behind(id) && point.x() > 0 && point.x() < surface->width()
                && point.y() > surface->topInset() && point.y() < surface->height() - surface->bottomInset();
        };
        QTRY_VERIFY(revealed());
        surface->populate(groups,"gemma");
        surface->populate(groups,"keyword");
        QTRY_VERIFY(!surface->settling());
        QCOMPARE(surface->semanticCount(),0);
        QCOMPARE(distance(20),baseline);
    }

    void projectNotesFollowMeaning()
    {
        // Issue #5: one project's install, release and workflow notes (cosine about .83,
        // .77 and .66), while other projects' workflow notes are closer still to its
        // workflow note. Placement follows meaning, not project. See docs/map-layout.md.
        std::mt19937 rng(7);
        std::normal_distribution<float> gauss;
        QHash<QString, std::vector<float>> tags, vectors;
        QHash<QString, QStringList> projects;
        auto vector = [&](QList<QPair<QString, float>> parts) {
            std::vector<float> v(384);
            parts.prepend({"common", .69f});
            parts.append({QString("own%1").arg(vectors.size()), .42f});
            for (const auto &[name, weight] : parts) {
                if (!tags.contains(name)) {
                    std::vector<float> t(384);
                    for (auto &x : t) x = gauss(rng);
                    tags.insert(name, t);
                }
                for (int i = 0; i < 384; ++i) v[i] += weight * tags[name][i];
            }
            return v;
        };
        auto add = [&](const QString &project, const QList<QPair<QString, float>> &parts, QString id = {}) {
            if (id.isEmpty()) id = QString("n%1").arg(vectors.size());
            vectors.insert(id, vector(parts));
            projects[project] << id;
        };
        add("target", {{"dev", .4f}, {"shipping", .62f}, {"install", .12f}}, "install");
        add("target", {{"dev", .4f}, {"shipping", .62f}, {"release", .12f}, {"workflow", .2f}}, "release");
        add("target", {{"dev", .4f}, {"shipping", .3f}, {"workflow", .55f}}, "workflow");
        const QStringList repos{"alpha", "beta", "gamma", "delta", "epsilon", "zeta"};
        const QStringList themes{"build", "tests", "architecture", "database", "ui", "api"};
        QStringList workflows;
        for (int r = 0; r < repos.size(); ++r) {
            for (int k = 0; k < 14; ++k)
                add(repos[r], {{"dev", .4f}, {themes[(k + r) % 6], .5f}, {repos[r], .25f}});
            workflows << QString("n%1").arg(vectors.size());
            add(repos[r], {{"dev", .4f}, {"workflow", .55f}, {repos[r], .15f}});
        }
        const QStringList life{"travel", "food", "health", "money", "books"};
        while (vectors.size() < 118) add("personal", {{life[vectors.size() % 5], .55f}});
        auto similarity = [&](const QString &a, const QString &b) {
            return *brain::embedding::cosine(vectors[a], vectors[b]);
        };
        for (const auto &id : workflows)
            QVERIFY(similarity("workflow", id) > similarity("workflow", "release"));

        QStringList order = projects.keys();
        std::sort(order.begin(), order.end());
        for (int seed = 1; seed <= 4; ++seed) {
            // Start from the app's own topic layout on the real surface sites.
            std::shuffle(order.begin(), order.end(), std::mt19937(seed));
            QVariantList clusters;
            for (const auto &name : order)
                clusters << QVariantMap{{"name", name}, {"ids", projects[name]}, {"color", "#888888"}};
            Cortex cortex;
            cortex.populate(clusters, "keyword");
            QList<MapPin> pins;
            for (const auto &name : order)
                for (const auto &id : projects[name]) pins.append({id, cortex.location(id), 0, -1});
            QCOMPARE(arrangeByMeaning(pins, vectors), 118);
            auto at = [&](const QString &id) {
                return std::find_if(pins.cbegin(), pins.cend(), [&](const MapPin &p) { return p.id == id; })->point;
            };
            // How many dots sit closer to a than b does.
            auto rank = [&](const QString &a, const QString &b) {
                const float d = (at(a) - at(b)).length();
                return std::count_if(pins.cbegin(), pins.cend(), [&](const MapPin &p) {
                    return p.id != a && p.id != b && (p.point - at(a)).length() < d;
                }) + 1;
            };
            // Mutual nearest neighbors stay together: the optimizer is not the cause.
            QList<int> mutual;
            for (const auto &a : vectors.keys()) {
                QString best;
                for (const auto &b : vectors.keys())
                    if (b != a && (best.isEmpty() || similarity(a, b) > similarity(a, best))) best = b;
                QString back;
                for (const auto &b : vectors.keys())
                    if (b != best && (back.isEmpty() || similarity(best, b) > similarity(best, back))) back = b;
                if (back == a && a < best) mutual << rank(a, best);
            }
            std::sort(mutual.begin(), mutual.end());
            QVERIFY2(mutual.size() > 30 && mutual[mutual.size() / 2] <= 3 && mutual.last() <= 20,
                     qPrintable(QString("seed %1 median %2 worst %3").arg(seed)
                                .arg(mutual[mutual.size() / 2]).arg(mutual.last())));
            // The workflow note is pulled about equally toward its project's release note and
            // toward other projects' workflow notes. The starting topic order decides which
            // neighbors win, so either is fine, but it must sit beside one of them.
            int closest = rank("workflow", "release");
            for (const auto &id : workflows) closest = std::min<int>(closest, rank("workflow", id));
            QVERIFY2(closest <= 3, qPrintable(QString("seed %1 rank %2").arg(seed).arg(closest)));
            QVERIFY(rank("install", "release") <= 8);
        }
    }

    void mapVectorValidity()
    {
        TestStore f;
        QStringList ids;
        for (int i=0;i<5;++i) {
            auto m=f.store->create(draft(QString("Vector validity %1").arg(i),"general"),theUser());
            VERIFY_OK(m);
            ids << m->id;
            VERIFY_OK(f.store->putEmbedding(m->id,i==1 ? "other" : "model",m->contentHash,{1,2,3}));
        }
        MemoryPatch patch;
        patch.body = "Edited after indexing";
        VERIFY_OK(f.store->update(ids[2],1,patch,theUser()));
        VERIFY_OK(f.store->archive(ids[3],1,theUser()));
        auto current = f.store->mapEmbeddings(ids.mid(0,4),"model");
        VERIFY_OK(current);
        QCOMPARE(current->keys(),QStringList{ids.first()});
    }

    void projectTaskLabels()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const QString task = "project/player-fullscreen-resume-history-startup-and-beta-release";
        const QString full = "Player fullscreen resume history startup and beta release";
        const QString area = "project/garden-sensor-calibration-and-greenhouse-ventilation-settings";
        const QString garden = "Garden sensor calibration and greenhouse ventilation settings";
        auto add = [&](QString area, QString title, QString agent) {
            auto request = addRequest(title + " in the example library.", area);
            request.fields.title = title;
            request.fields.sensitivity = Sensitivity::Private;
            auto ref = agent == "claude" ? f.env.root()+"/projects/player/memory/volume.md" : "example";
            auto proposal = f.store->propose(request,Actor::forImport(ref, agent));
            VERIFY_OK(proposal);
            VERIFY_OK(f.store->accept(proposal->id,theUser()));
        };
        add("general","Volume controls","claude");
        add(task,"Fullscreen keyboard shortcut","codex");
        add("project/player-tools","Standalone utility","codex");
        add(area,"Greenhouse automation","codex");
        const auto rootPath = f.env.root() + "/player";
        QVERIFY(QDir().mkpath(rootPath + "/.git"));
        const auto access = w.folderAccess(QUrl::fromLocalFile(rootPath));
        QCOMPARE(access["eligible"].toInt(), 0);
        QCOMPARE(access["privateImports"].toInt(), 1);
        const auto rows = w.browse(false,"active","");
        QCOMPARE(rows.size(),4);
        QString id;
        for (const auto &item : rows) {
            const auto row = item.toMap();
            if (row["area"] == task) {
                QCOMPARE(row["mapTopic"].toString(),"Player");
                QCOMPARE(row["topic"].toString(),full);
                id = row["id"].toString();
            } else {
                QVERIFY(!row.contains("mapTopic"));
            }
        }
        QVERIFY(!id.isEmpty());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto surface = root->findChild<Cortex *>("cortex");
        auto tip = root->findChild<QQuickItem *>("mapTooltipText");
        QVERIFY(surface && tip);
        // A long topic name wraps in the hover badge instead of being cut off.
        auto badge = root->findChild<QQuickItem *>("mapTopicBadgeText");
        QVERIFY(badge);
        QString gardenId;
        for (const auto &item : rows)
            if (item.toMap()["area"] == area) gardenId = item.toMap()["id"].toString();
        QVERIFY(!gardenId.isEmpty());
        for (QSize size : {QSize(990,650),QSize(1500,880)}) {
            root->resize(size);
            QTest::qWait(50);
            QTRY_VERIFY(surface->position(gardenId).x() > 0);
            QTest::mouseMove(root,surface->mapToScene(surface->position(gardenId)).toPoint());
            QTRY_VERIFY(tip->isVisible() && badge->isVisible());
            QCOMPARE(badge->property("text").toString(),garden);
            QVERIFY(!badge->property("truncated").toBool());
            QVERIFY(badge->mapToScene({badge->width(),0}).x() <= root->width());
            const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(QString("topics%1.png").arg(size.width()))));
            QTest::mouseMove(root,{2,2});
        }
        QVERIFY(QMetaObject::invokeMethod(root,"filterTopic",Q_ARG(QVariant,QVariant("Player"))));
        QCOMPARE(root->property("filtered").toList().size(),2);
        auto query=root->findChild<QObject *>("query");
        query->setProperty("text","fullscreen");
        QVERIFY(QMetaObject::invokeMethod(query,"textEdited"));
        QTRY_COMPARE(root->property("filtered").toList().size(),1);
        QVERIFY(QMetaObject::invokeMethod(root,"openMemory",Q_ARG(QVariant,QVariant(id))));
        QVERIFY(root->property("detailOpen").toBool());
        QCOMPARE(root->findChild<QObject *>("detailTopic")->property("text").toString(),full);
    }

    void largeTopicPrioritizesRecall()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = engine.rootObjects().first();
        auto surface = root->findChild<Cortex *>("cortex");
        QVERIFY(surface);
        QVariantList rows;
        for (int i=0; i<702; ++i)
            rows << QVariantMap{{"id",QString::number(i)},{"topic","Garden"},{"title","Orchids"},
                                {"body","Water on Friday."},{"updated_at","2026-12-19T12:00:00Z"}};
        root->setProperty("library",rows);
        root->setProperty("dataRows",rows);
        root->setProperty("topic","Garden");
        QCOMPARE(surface->position("701"),QPointF(-1,-1));
        root->setProperty("topic","");
        QTRY_COMPARE(visualItem(qobject_cast<QQuickWindow *>(root),"mapCount")->property("text").toString(), "700 of 702 shown");
        root->setProperty("topic","Garden");
        emit w.recalled("codex",{"701"});
        QVERIFY(surface->position("701")!=QPointF(-1,-1));
        QCOMPARE(surface->position("699"),QPointF(-1,-1));
    }

    void searchFindsTopicByName()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto cli = f.store->create(draft("Use the GitHub CLI for GitHub operations.", "prefs"), theUser());
        VERIFY_OK(cli);
        auto general = draft("Reply in short sentences.", "general");
        general.kind = Kind::Preference;
        auto tone = f.store->create(general, theUser());
        VERIFY_OK(tone);
        auto mention = f.store->create(draft("The Preferences sheet opens from the menu.", "project/reader"), theUser());
        VERIFY_OK(mention);

        for (const QString query : {"preferences", "Preference", "prefs"}) {
            const auto rows = w.browse(false, "active", query);
            QStringList ids;
            for (const auto &row : rows)
                ids << row.toMap()["id"].toString();
            // Singular and plural both match the note that mentions the word; the abbreviation does not.
            const bool word = query != "prefs";
            QCOMPARE(ids.size(), word ? 3 : 2);
            QCOMPARE(QSet<QString>(ids.cbegin(), ids.cbegin() + 2), (QSet<QString>{cli->id, tone->id}));
            if (word)
                QCOMPARE(ids.last(), mention->id);
            QCOMPARE(rows.first().toMap()["matchLabel"].toString(), "In topic · Preferences");
        }
        // Text matches inside a topic are not enough to pull in the whole topic.
        QCOMPARE(w.browse(false, "active", "sheet").size(), 1);
    }

    void librarySearchAndOptionalSuggestions()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto pending = f.store->propose(addRequest("Private wording about a sundial.", "general"),
                                        Actor::forAgent("codex"));
        VERIFY_OK(pending);
        const QString prefix = QString("Indoor plants. ").repeated(40);
        auto note = f.store->create(draft(prefix + "Connect the Samsung phone with adb.", "general"), theUser());
        VERIFY_OK(note);
        auto rows = w.browse(false, "active", "adb access to samsung phone fe23");
        QCOMPARE(rows.size(), 1);
        auto row = rows.first().toMap();
        QCOMPARE(row["matchLabel"].toString(), "Matched adb, samsung, phone");
        QVERIFY(row["snippet"].toString().contains("Samsung phone"));
        QVERIFY(!row["snippet"].toString().startsWith("Indoor"));
        QVERIFY(row["body"].toString().startsWith(prefix));
        SearchResult semantic;
        semantic.evidence.cosine = 0.9;
        QCOMPARE(Window::searchRow(*note, semantic, {})["matchLabel"].toString(), "Related by meaning");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = engine.rootObjects().first();
        QCOMPARE(root->property("page").toInt(), 0);
        QCOMPARE(root->property("dataRows").toList().size(), 1);
        QCOMPARE(root->property("current").toMap()["id"].toString(), note->id);
        auto query = root->findChild<QObject *>("query");
        auto match = root->findChild<QObject *>("searchMatch");
        QVERIFY(query && match);
        QVERIFY(query->setProperty("text", "adb access to samsung phone fe23"));
        QVERIFY(QMetaObject::invokeMethod(query, "textEdited"));
        QTRY_COMPARE(match->property("text").toString(), "Matched adb, samsung, phone");
        QVERIFY(match->property("visible").toBool());
        QVariantList ranked;
        for (int i = 0; i < 9; ++i) {
            auto entry = row;
            entry["rankScore"] = i < 6 ? 1.0 : 0.2;
            ranked << entry;
        }
        emit w.ranked(ranked);
        auto expand = root->findChild<QQuickItem *>("showRelated");
        QTRY_VERIFY(expand && expand->isVisible());
        QCOMPARE(root->property("filtered").toList().size(), 6);
        QVERIFY(QMetaObject::invokeMethod(expand, "clicked"));
        QCOMPARE(root->property("filtered").toList().size(), 9);
        QVERIFY(QMetaObject::invokeMethod(expand, "clicked"));
        QCOMPARE(root->property("filtered").toList().size(), 6);
        emit w.ranked(rows);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // Activity is one view: the waiting suggestion is counted and listed, with no saves yet.
        QCOMPARE(root->property("reviewMode").toInt(), 1);
        QCOMPARE(root->property("suggestionCount").toInt(), 1);
        QCOMPARE(root->property("dataRows").toList().size(), 1);
        QCOMPARE(root->property("session").toMap()["section"].toString(), "ready");
        openSuggestions(root);
        QCOMPARE(root->property("current").toMap()["id"].toString(), pending->id);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(0))));
        QCOMPARE(w.pending(), 1);
        for (auto mode : {SearchMode::Explicit, SearchMode::Injection}) {
            SearchRequest r;
            r.query = "sundial";
            r.mode = mode;
            r.includePrivate = r.includeSealed = true;
            r.scope = ScopeDecision::everything();
            Search search(f.db);
            SearchTuning tuning;
            tuning.bm25Threshold = {0, 0};
            search.setTuning(tuning);
            auto found = search.run(r);
            VERIFY_OK(found);
            QVERIFY(found->isEmpty());
        }
    }

  private:
    static QQuickItem *visualItem(QQuickWindow *root, const QString &name)
    {
        // Repeater delegates belong to the visual tree.
        QList<QQuickItem *> items{root->contentItem()};
        while (!items.isEmpty()) {
            auto child = items.takeLast();
            if (child->objectName() == name)
                return child;
            items.append(child->childItems());
        }
        return nullptr;
    }

  private slots:
    void filterMenu()
    {
        TestStore f;
        QVERIFY(f.opened);
        VERIFY_OK(f.store->create(draft("Orchard", "general"), theUser()));
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        root->setProperty("filtersOpen", true);
        auto pick = visualItem(root, "levelFilter");
        QTRY_VERIFY(pick && pick->isVisible());
        auto popup = pick->property("popup").value<QObject *>();
        QVERIFY(popup);
        // The filter row is still settling into place right after it appears.
        QPointF centre(-1, -1);
        QTRY_VERIFY([&] {
            const auto now = pick->mapToScene(pick->boundingRect().center());
            return std::exchange(centre, now) == now;
        }());
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
        QTRY_VERIFY(popup->property("opened").toBool());
        auto menu = popup->property("contentItem").value<QQuickItem *>();
        QVERIFY(menu);
        const auto box = pick->mapRectToScene(pick->boundingRect());
        const auto list = menu->parentItem()->mapRectToScene(menu->parentItem()->boundingRect());
        // The menu opens beneath the field at its width, never over it.
        QVERIFY(list.top() > box.bottom());
        QCOMPARE(list.width(), box.width());
        int checks = 0;
        QList<QQuickItem *> items{menu};
        while (!items.isEmpty()) {
            auto item = items.takeLast();
            if (item->objectName() == "pickCheck" && item->isVisible()) ++checks;
            items.append(item->childItems());
        }
        QCOMPARE(checks, 1);
        const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!dir.isEmpty())
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("filterMenu.png")));
        QTest::keyClick(root, Qt::Key_Down);
        QTest::keyClick(root, Qt::Key_Return);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QCOMPARE(pick->property("currentIndex").toInt(), 1);
    }
    void automationControls()
    {
        TestStore f;
        QVERIFY(f.opened);
        Learning codex(f.db), claude(f.db, "claude");
        VERIFY_OK(codex.configure("enable"));
        VERIFY_OK(codex.configure("routine"));
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        root->resize(990, 650);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QVERIFY(QTest::qWaitForWindowExposed(root));
        auto item = [root](const QString &name) { return visualItem(root, name); };
        auto click = [&](QString name) {
            auto control = item(name);
            QVERIFY(control && control->isVisible() && control->isEnabled());
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        const auto capture = [root](const QString &name) {
            QTest::qWait(80);
            auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(name + ".png")));
        };
        QCOMPARE(root->property("settingsTab").toInt(), 5);
        capture("controls");
        click("learn-claude");
        QTRY_VERIFY(item("confirmationHeading") && item("confirmationHeading")->isVisible());
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!item("confirmationHeading") || !item("confirmationHeading")->isVisible());
        QVERIFY(!claude.enabled());
        QVERIFY(!item("learn-claude")->property("checked").toBool());
        click("recall-codex");
        QVERIFY(!codex.recallConfigured());
        QVERIFY(claude.recallConfigured());
        click("autoSave-codex");
        QCOMPARE(codex.status(0)["save_policy"].toString(), "review");
        click("autoSave-codex");
        QCOMPARE(codex.status(0)["save_policy"].toString(), "routine");
        click("learn-codex");
        QCOMPARE(codex.status(0)["mode"].toString(), "paused");
        QVERIFY(!item("autoSave-codex")->isEnabled());
        click("learn-codex");
        QVERIFY(codex.enabled());
        click("pauseBrain");
        QVERIFY(Learning::brainPaused(f.db));
        QVERIFY(!codex.enabled());
        QVERIFY(!item("learn-codex")->isEnabled());
        QVERIFY(!item("recall-claude")->isEnabled());
        capture("controlsPaused");
        click("settingsButton");
        QTest::qWait(100);
        QCOMPARE(item("mapLearningStatus")->property("text").toString(), "Brain paused");
        click("mapLearningStatus");
        QCOMPARE(root->property("settingsTab").toInt(), 5);
        QTest::qWait(60);
        click("pauseBrain");
        QVERIFY(codex.enabled());
        QVERIFY(!codex.recallConfigured());
        QVERIFY(claude.recallConfigured());
        QVERIFY(!claude.enabled());
        QCOMPARE(codex.status(0)["save_policy"].toString(), "routine");
        click("settingsNav2");
        QCOMPARE(root->property("settingsTab").toInt(), 2);
        click("settingsButton");
        click("settingsButton");
        QCOMPARE(root->property("settingsTab").toInt(), 5);
    }

    void suggestionNotifications()
    {
        TestStore f;
        QVERIFY(f.opened);
        auto propose = [&](QString body, QString area, QString batch) {
            auto request = addRequest(body, area);
            request.importBatchId = batch;
            return f.store->propose(request, Actor::forAgent("codex", batch));
        };
        auto alpha = propose("Alpha builds run on the shared runner.", "project/alpha", "learn_alpha");
        auto zeta = propose("Zeta releases are tagged from main.", "project/zeta", "learn_zeta");
        auto zeta2 = propose("Zeta keeps a changelog per package.", "project/zeta", "learn_zeta");
        QVERIFY(alpha && zeta && zeta2);
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        root->resize(1000, 1400);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QCOMPARE(root->property("page").toInt(), 0);

        // A click opens the suggestions with the notified group selected, not the first one.
        emit w.openSuggestion(zeta2->id);
        QTRY_COMPARE(root->property("page").toInt(), 1);
        QCOMPARE(root->property("reviewMode").toInt(), 1);
        QCOMPARE(root->property("current").toMap()["id"].toString(), zeta2->id);
        // Each agent suggestion is its own row in the queue.
        const auto group = root->property("session").toMap();
        QCOMPARE(group["project"].toString(), "Zeta");
        QCOMPARE(group["items"].toList().size(), 1);
        QCOMPARE(root->property("groups").toList().size(), 3);
        QCOMPARE(root->property("groups").toList().first().toMap()["project"].toString(), "Alpha");
        for (const auto &p : {alpha, zeta, zeta2})
            QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);

        // A suggestion decided since the notification still lands on the suggestions.
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(0))));
        VERIFY_OK(f.store->reject(alpha->id, theUser()));
        emit w.openSuggestion(alpha->id);
        QTRY_COMPARE(root->property("page").toInt(), 1);
        QCOMPARE(root->property("reviewMode").toInt(), 1);
        QCOMPARE(root->property("current").toMap()["id"].toString(), zeta->id);

        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        QCOMPARE(root->property("settingsTab").toInt(), 5);
        auto click = [&](QString name) {
            auto control = visualItem(root, name);
            QVERIFY(control && control->isVisible() && control->isEnabled());
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        Notifications settings(f.db);
        QTest::qWait(80);
        QVERIFY(visualItem(root, "notifySuggestions")->property("checked").toBool());
        QVERIFY(!visualItem(root, "notifyPreviews")->property("checked").toBool());
        click("notifySuggestions");
        QVERIFY(!settings.enabled());
        QVERIFY(!visualItem(root, "notifySuggestions")->property("checked").toBool());
        QVERIFY(!visualItem(root, "notifyPreviews")->isEnabled());
        click("notifySuggestions");
        QVERIFY(settings.enabled());
        click("notifyPreviews");
        QVERIFY(settings.previews());
        QVERIFY(visualItem(root, "notifyPreviews")->property("checked").toBool());
    }

    void recallStatistics()
    {
        TestStore f;
        QVERIFY(f.opened);
        auto save = [&](QString body, QString area, Sensitivity level = Sensitivity::Normal) {
            auto fields = draft(body, area);
            fields.sensitivity = level;
            auto m = f.store->create(fields, theUser());
            return m ? m->id : QString();
        };
        const auto pref = save("Prefer the GitHub CLI for repositories.", "prefs");
        const auto release = save("Sign the orchard build before upload.", "project/orchard");
        save("Water the seedlings weekly.", "project/orchard");
        save("Supplier phone list.", "general", Sensitivity::Private);
        const auto at = QDateTime::currentSecsSinceEpoch();
        for (const auto &[trigger, ids] : {std::pair{RecallTrigger::Session, QStringList{pref}},
                                           std::pair{RecallTrigger::Prompt, QStringList{release}},
                                           std::pair{RecallTrigger::Prompt, QStringList{release}},
                                           std::pair{RecallTrigger::Prompt, QStringList{}}})
            QVERIFY(RecallStats::enqueue(f.env.paths(), {at, "claude", trigger, ids}));
        Window w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        root->resize(1150, 1300);
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        auto item = [root](const QString &name) { return visualItem(root, name); };
        auto click = [&](QString name) {
            auto control = item(name);
            QVERIFY(control && control->isVisible() && control->isEnabled());
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        QTest::qWait(60);
        click("settingsNav7");
        QTRY_VERIFY(item("recallStatsPanel") && item("recallStatsPanel")->isVisible());
        QVERIFY(item("keepRecallStats")->property("checked").toBool());
        QVERIFY(item("top_promptList")->isVisible());
        QVERIFY(item("top_sessionList")->isVisible());
        QVERIFY(!item("top_explicitList")->isVisible());
        QVERIFY(item("recallTimeline")->isVisible());
        // Two of the three Normal memories were used. The private one is out of reach.
        QCOMPARE(item("neverRecalledCount")->property("text").toString(), "1 of 3");
        QVERIFY(item("libraryReach")->property("text").toString().contains("1 Private"));
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!shots.isEmpty()) {
            QTest::qWait(100);
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("recallStats.png")));
        }
        // Recall budgets live in Controls.
        click("settingsNav5");
        click("budgetToggle");
        QTRY_VERIFY(item("session_start_bytesBudget") && item("session_start_bytesBudget")->isVisible());
        QCOMPARE(item("session_start_bytesBudget")->property("value").toInt(), 1200);
        QVERIFY(w.setRecallBudget("prompt_memories", 3));
        QVERIFY(!w.setRecallBudget("prompt_memories", 30));
        click("resetBudget");
        QCOMPARE(RecallBudget::load(f.db).promptMemories, 5);
        QCOMPARE(item("prompt_memoriesBudget")->property("value").toInt(), 5);
        if (!shots.isEmpty()) {
            QTest::qWait(100);
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("recallBudget.png")));
        }
        click("settingsNav7");
        // Switching tabs resets the scroll position. Let the layout settle before clicking.
        QTest::qWait(60);
        click("statsDays7");
        QCOMPARE(item("settingsView")->property("statsDays").toInt(), 7);
        QTest::qWait(60);
        click("keepRecallStats");
        QTRY_VERIFY(!RecallStats::enabled(f.db));
        QVERIFY(!item("top_promptList")->isVisible());
        QVERIFY(!item("statsEmpty")->isVisible());
        click("keepRecallStats");
        QTRY_VERIFY(RecallStats::enabled(f.db));
        QVERIFY(item("statsEmpty")->isVisible());
        // Learning costs tokens even in a week without recall.
        auto run = f.db.prepare("INSERT INTO learning_runs(started,resets,before_pct,charge,state,provider,tokens) "
                                "VALUES(?1,0,-1,0,'Checked saved notes','claude',1200)");
        QVERIFY(run.bind(1, QDateTime::currentSecsSinceEpoch()).run());
        click("statsDays30");
        QTRY_VERIFY(!item("statsEmpty")->isVisible());
        QVERIFY(item("tokenNote")->isVisible());
    }
    void settingsNavigation()
    {
        TestStore fixture;
        QVERIFY(fixture.opened);
        SettingsWindow w;
        QVERIFY(w.open());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(3))));
        auto item = [root](const QString &name) { return visualItem(root, name); };
        auto click = [&](QString name) {
            auto control = item(name);
            QVERIFY(control && control->isVisible() && control->isEnabled());
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier,
                              control->mapToScene(control->boundingRect().center()).toPoint());
        };
        QVERIFY(QTest::qWaitForWindowExposed(root));
        QCOMPARE(root->property("settingsTab").toInt(), 5);
        click("settingsNav0");
        QTest::qWait(60);
        QCOMPARE(root->property("settingsTab").toInt(), 0);
        QVERIFY(item("status-codex")->property("text").toString().startsWith("On"));
        QCOMPARE(item("status-claude")->property("text").toString(), "Off");
        QVERIFY(!item("savePreferences-codex")->isVisible());
        QVERIFY(item("learningAction-codex")->isVisible());
        QCOMPARE(item("learningAction-claude")->property("text").toString(), "Set up learning");
        const auto capture = [root](const QString &name) {
            QTest::qWait(80);
            auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if (!dir.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(dir).filePath(name + ".png")));
        };
        capture("learning");
        click("learningAction-claude");
        QTRY_VERIFY(item("confirmationHeading") && item("confirmationHeading")->isVisible());
        QVERIFY(item("confirmationHeading")->property("text").toString().contains("Claude"));
        QTest::keyClick(root, Qt::Key_Escape);
        QTRY_VERIFY(!item("confirmationHeading") || !item("confirmationHeading")->isVisible());
        QVERIFY(w.commands.isEmpty());
        click("saving-claude");
        QTRY_VERIFY(item("reviewAll-claude")->isVisible());
        capture("claudeLearning");
        click("saving-codex");
        QTRY_VERIFY(!item("reviewAll-claude")->isVisible());
        QVERIFY(item("savePreferences-codex")->property("checked").toBool());
        QVERIFY(item("copyAuditPrompt")->isVisible() && item("copyAutomaticAuditPrompt")->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("copyAuditPrompt"), "clicked"));
        QVERIFY(QGuiApplication::clipboard()->text().contains("/brain-cli' audit and") &&
                QGuiApplication::clipboard()->text().contains("until I approve"));
        if (!qEnvironmentVariable("BRAIN_SETTINGS_SHOTS").isEmpty()) {
            QTest::qWait(80);
            for (auto up = item("copyAuditPrompt"); up; up = up->parentItem())
                if (up->property("contentY").isValid())
                    up->setProperty("contentY", up->property("contentHeight").toReal() - up->height());
            capture("audit");
        }
        QVERIFY(QMetaObject::invokeMethod(item("copyAutomaticAuditPrompt"), "clicked"));
        QVERIFY(QGuiApplication::clipboard()->text().contains("audit --auto"));
        click("settingsNav3");
        capture("connections");
        QVERIFY(item("prompt-install")->isVisible());
        QVERIFY(!item("hookInstructions")->isVisible());
        item("hookHelp")->forceActiveFocus();
        QTest::keyClick(root, Qt::Key_Space);
        QTRY_VERIFY(item("hookInstructions")->isVisible());
        capture("setupHelp");
        click("settingsNav2");
        QCOMPARE(root->property("settingsTab").toInt(), 2);
        QVERIFY(w.commands.isEmpty());
        click("settingsNav1");
        QCOMPARE(root->property("settingsTab").toInt(), 1);
        QTest::qWait(50);
        capture("unlimited");
        click("chooseClaude");
        capture("claudeUsage");
        QVERIFY(!item("percentageHelp")->isVisible());
        QVERIFY(!item("percentageHelp")->property("text").toString().contains("Codex"));
        QVERIFY(!item("weeklyLimit")->isVisible());
        QVERIFY(item("weekly_runsLimit")->isVisible());
        click("weekly_runsLimit");
        auto claudeLimits = w.Window::learning()["claude"].toMap()["limits"].toMap();
        QVERIFY(claudeLimits["weekly_runs_enabled"].toBool());
        QVERIFY(!w.Window::learning()["codex"].toMap()["limits"].toMap().contains("weekly_runs"));
        click("weekly_runsLimit");
        click("chooseCodex");
        QTest::qWait(60);
        for (QString key : {"daily", "weekly", "reserve"}) {
            auto name = key + "Limit";
            auto amount = item(key + "Amount");
            QVERIFY(amount && !amount->isEnabled());
            QVERIFY(!amount->isVisible());
            click(name);
            QVERIFY(amount->isEnabled());
            QVERIFY(amount->isVisible());
            const auto before = amount->property("value").toInt();
            amount->forceActiveFocus();
            QTest::keyClick(root, Qt::Key_Up);
            QCOMPARE(amount->property("value").toInt(), before + 1);
            auto current = w.Window::learning()["codex"].toMap()["limits"].toMap();
            QVERIFY(current[key + "_enabled"].toBool());
            QCOMPARE(current[key].toDouble(), (before+1) / (key=="weekly" ? 4. : 1.));
            click(name);
            QVERIFY(!amount->isEnabled());
            click(name);
            QCOMPARE(amount->property("value").toInt(), before + 1);
        }
        capture("limited");
        for (QString key : {"daily", "weekly", "reserve"})
            click(key + "Limit");
        QVariantList runs;
        for (int i = 0; i < 8; ++i)
            runs << QVariantMap{{"time", QDateTime::currentSecsSinceEpoch() - i * 3600},
                                {"state", i == 0 ? "Usage uncertain. Waiting for reset." : "Completed"},
                                {"saved", i}, {"pending", 2}, {"input_tokens", 1340}, {"output_tokens", 57}, {"import", i==1}};
        w.settings["history"] = runs;
        emit w.learningChanged();
        QVERIFY(!item("runUsage0"));
        QTest::qWait(80);
        click("historyToggle");
        capture("activity");
        QVERIFY(item("runUsage0") && item("runUsage0")->property("text").toString().contains("1340 tokens in"));
        QVERIFY(item("runUsage0")->mapToScene({0,item("runUsage0")->height()}).y() < root->height());
        QVERIFY(item("runUsage1") && item("runUsage1")->property("text").toString().contains("Import preview"));
        click("chooseClaude");
        QTRY_VERIFY(item("dailyLimit")->mapToScene({0,0}).y() > 150);
        click("chooseCodex");
        const QStringList panels{"learningPanel", "usagePanel", "searchPanel", "agentsPanel", "privacyPanel"};
        for (int i = 4; i >= 0; --i) {
            click("settingsNav" + QString::number(i));
            QCOMPARE(root->property("settingsTab").toInt(), i);
            if (i==2) capture("searchSettings");
            if (i == 4) {
                capture("privacy");
                QVERIFY(item("recallAvailability")->property("text").toString().contains("utomatic recall"));
                const auto path = QDir(fixture.env.root()).canonicalPath() + "/orchard";
                QVERIFY(QDir().mkpath(path + "/.git"));
                auto fields = draft("Irrigation schedule", "project/orchard");
                VERIFY_OK(fixture.store->create(fields, theUser()));
                fields.body = "Private orchard phone";
                fields.sensitivity = Sensitivity::Private;
                VERIFY_OK(fixture.store->create(fields, theUser()));
                auto settings = item("settingsView");
                QVERIFY(settings && settings->setProperty("checkedFolder", QUrl::fromLocalFile(path)));
                root->resize(990, 650);
                capture("access");
                auto access = w.folderAccess(QUrl::fromLocalFile(path));
                QCOMPARE(access["eligible"].toInt(), 1);
                QCOMPARE(access["protectedCount"].toInt(), 1);
                QCOMPARE(item("toggleProject")->property("text").toString(), "Turn off");
                click("toggleProject");
                QTRY_COMPARE(w.excludedProjects(), QStringList{path});
                QCOMPARE(w.folderAccess(QUrl::fromLocalFile(path))["eligible"].toInt(), 0);
                QCOMPARE(item("toggleProject")->property("text").toString(), "Turn on");
                QVERIFY(settings->setProperty("checkedFolder", QUrl()));
                capture("excluded");
                click("restoreProject");
                QTRY_VERIFY(w.excludedProjects().isEmpty());
                QCOMPARE(w.folderAccess(QUrl::fromLocalFile(path))["eligible"].toInt(), 1);
                root->resize(1150, 742);
            }
            for (int j = 0; j < panels.size(); ++j) {
                QVERIFY(item(panels[j]));
                QCOMPARE(item(panels[j])->isVisible(), i == j);
            }
        }
        QVERIFY(w.commands.isEmpty());
        QTest::qWait(60);
        click("saving-codex");
        QTest::qWait(60);
        click("reviewAll-codex");
        QVERIFY(item("reviewAll-codex")->property("checked").toBool());
        QVERIFY(!item("savePreferences-codex")->property("checked").toBool());
        click("savePreferences-codex");
        QVERIFY(item("savePreferences-codex")->property("checked").toBool());
        click("saveRoutine-codex");
        QVERIFY(item("saveRoutine-codex")->property("checked").toBool());
        QVERIFY(!item("savePreferences-codex")->property("checked").toBool());
        capture("routine");
        click("learningAction-codex");
        QCOMPARE(item("learningAction-codex")->property("text").toString(), "Resume");
        capture("paused");
        click("settingsNav2");
        click("settingsButton");
        QTest::qWait(100);
        QCOMPARE(item("mapLearningStatus")->property("text").toString(), "Learning paused");
        click("mapLearningStatus");
        QCOMPARE(root->property("settingsTab").toInt(), 0);
        QTest::qWait(60);
        click("learningAction-codex");
        QCOMPARE(w.commands, QStringList({"review", "auto", "routine", "pause", "resume"}));
        QCOMPARE(w.folderRules().size(), 2);
        click("settingsNav6");
        QCOMPARE(root->property("page").toInt(), 2);
    }

    void savedActivityTitles()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const auto actor = Actor::forAgent("codex", "title-session");
        auto request = addRequest("For the memory graph, keep independent subjects separate unless there is evidence for a link.", "project/brain");
        // Reproduce the clipped title stored by older learning workers.
        request.fields.title = QStringLiteral("For the memory graph, keep independent subjects separate unless there is…");
        auto proposal = f.store->propose(request, actor);
        VERIFY_OK(proposal);
        auto saved = f.store->accept(proposal->id, theUser());
        VERIFY_OK(saved);
        auto rows = w.review(true);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toMap()["groupTitle"].toString(), "Memory graph");
        QCOMPARE(rows.first().toMap()["title"].toString(), "Memory graph");
        auto original = f.store->get(saved->memory.id);
        VERIFY_OK(original);
        QCOMPARE(original->rev, 1);
        QCOMPARE(original->title, *request.fields.title);
        MemoryFields edit;
        edit.title = "Relationships on the map";
        VERIFY_OK(f.store->update(original->id, original->rev, edit, theUser()));
        QCOMPARE(w.review(true).first().toMap()["groupTitle"].toString(), *edit.title);

        auto manual = addRequest("When refreshing the desktop build, replace the installed bundle and restart it if it was open.", "project/player");
        auto suggested = f.store->propose(manual, actor);
        VERIFY_OK(suggested);
        QCOMPARE(*suggested->fields.title, "Refreshing the desktop build");
        QCOMPARE(suggested->fields.body, manual.fields.body);
    }

    void confirmationAndUndo()
    {
        TestStore f;
        QVERIFY(f.opened);
        Window w;
        QVERIFY(w.open());
        VERIFY_OK(f.store->setSetting("learning","on"));
        VERIFY_OK(f.store->setSetting("learning_auto","routine"));
        Learning worker(f.db);
        const QString fact="The reading room has a blue reference shelf.";
        QJsonObject turn{{"session_id","library"},{"turn_id","t1"},{"cwd","/test/Reading"},
            {"prompt","What color is the new reference shelf?"},{"last_assistant_message",fact}};
        VERIFY_OK(worker.capture(turn,false,100));
        VERIFY_OK(worker.capture(turn,true,101));
        Extractor provider{[] {return Allowance{10,100000};},[&](QJsonArray){
            QJsonObject note{{"title","Reference shelf"},{"kind","fact"},{"body",fact},{"quote",fact},
                {"change",false},{"review",false},{"sensitive",false}};
            return QJsonObject{{"memories",QJsonArray{note}}};
        }};
        VERIFY_OK(worker.process(provider,800));
        auto saved=w.review(true);
        QCOMPARE(saved.size(),1);
        QCOMPARE(saved.first().toMap()["title"].toString(), "Reference shelf");
        QCOMPARE(saved.first().toMap()["groupTitle"].toString(), "Reference shelf");
        QVERIFY(saved.first().toMap()["autoSaved"].toBool());
        QVERIFY(saved.first().toMap()["canUndoSave"].toBool());
        const auto savedId=saved.first().toMap()["id"].toString();
        Document file;
        file.name = "shelf.txt";
        file.bytes = "notes";
        file.digest = "example";
        MemoryFields fields;
        fields.body = fact;
        fields.sensitivity = Sensitivity::Normal;
        Documents documents(f.db);
        VERIFY_OK(documents.save(savedId, 1, fields, {}, {file}));
        QVERIFY(!w.review(true).first().toMap()["canUndoSave"].toBool());
        QVERIFY(!w.apply("undoSave", savedId, 1, {}));
        QCOMPARE(f.store->get(savedId)->status, MemoryStatus::Active);
        auto files = documents.list(savedId);
        VERIFY_OK(files);
        QCOMPARE(files->size(), 1);
        VERIFY_OK(documents.save(savedId, 1, fields, {{files->first().id, file.name}}, {}));
        for (QString text:{"Morning routines","The kitchen window faces east.","The garden is next to the kitchen.","Always water the herbs before breakfast."}) {
            auto p=addRequest(text,"project/garden");
            p.fields.sensitivity=Sensitivity::Private;
            VERIFY_OK(f.store->propose(p,Actor::forAgent("codex","garden")));
        }
        // Two contradicting suggestions leave the batch for Needs you, with the instruction-like one.
        for (QString time : {"eight", "nine"}) {
            auto p = addRequest("The visitor center opens at " + time + " every morning.", "project/garden");
            p.fields.title = "Visitor center hours";
            VERIFY_OK(f.store->propose(p, Actor::forAgent("codex", "garden")));
        }
        QCOMPARE(w.comparisons().size(), 1);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root);
        root->resize(root->minimumSize());
        QVERIFY(QTest::qWaitForWindowExposed(root));
        auto find=[&](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto child=tree.takeLast();
                if(child->objectName()==name && child->isVisible())return child;
                tree.append(child->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        auto capture=[&](QString name){
            QTest::qWait(80);
            auto dir=qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
            if(!dir.isEmpty())QVERIFY(root->grabWindow().save(QDir(dir).filePath(name+".png")));
        };
        QCOMPARE(root->property("page").toInt(),0);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // The queue: what needs a decision first, then each suggestion ready to save. Receipts sit
        // under History.
        QCOMPARE(root->property("reviewMode").toInt(), 1);
        QTRY_VERIFY(find("tabReview") && find("tabReview")->property("text").toString().startsWith("To review ("));
        QVERIFY(find("activityButtonCount"));
        QVERIFY(!find("activity-Suggestions"));
        auto sections=[&]{
            QStringList list;
            for (const auto &g : root->property("groups").toList())
                list << g.toMap()["section"].toString();
            return list;
        };
        QCOMPARE(sections(), (QStringList{"needs","needs","needs","ready","ready","ready"}));
        QVERIFY(find("section-needs"));
        QVERIFY(find("tabReview") && find("tabHistory"));
        capture("activity");
        auto choose=[&](QString section){
            for (const auto &g : root->property("groups").toList())
                if (g.toMap()["section"].toString()==section) {
                    QVERIFY(QMetaObject::invokeMethod(root, "chooseGroup", Q_ARG(QVariant, g)));
                    return;
                }
            QFAIL("no group in that section");
        };
        click("tabHistory");
        QTRY_COMPARE(sections(), QStringList{"saved"});
        choose("saved");
        QTRY_VERIFY(find("undoAutoSave"));
        QVERIFY(find("sessionSummary")->property("text").toString().contains("Auto-saved"));
        capture("saved");
        click("tabReview");
        QTRY_COMPARE(sections().size(), 6);
        choose("ready");
        QVERIFY(!find("conflictCard"));
        // One suggestion at a time, with its keys; no group save for an agent's suggestions.
        QTRY_VERIFY(find("keysHint"));
        QVERIFY(!find("saveGroup"));
        capture("suggestions");
        click("saveAllReady");
        QTRY_VERIFY(find("confirmationSurface"));
        capture("confirmation");
        QCOMPARE(find("confirmationSurface")->property("color").value<QColor>(),root->property("paper").value<QColor>());
        QVERIFY(find("confirmationMessage"));
        QCOMPARE(find("confirmationMessage")->property("color").value<QColor>(),root->property("ink").value<QColor>());
        // Private notes are labelled on each row, so they raise no warning here.
        QVERIFY(!find("confirmationWarning"));
        QVERIFY(find("acceptConfirmation"));
        QCOMPARE(find("acceptConfirmation")->property("text").toString(),"Save 3");
        QTest::keyClick(root,Qt::Key_Escape);
        QTRY_VERIFY(!find("confirmationSurface"));
        QCOMPARE(w.pending(),6);
        click("saveAllReady");
        click("cancelConfirmation");
        QCOMPARE(w.pending(),6);
        click("saveAllReady");
        click("acceptConfirmation");
        QTRY_COMPARE(w.pending(),3);
        QCOMPARE(w.review(true).size(),4);
        QCOMPARE(sections(), (QStringList{"needs","needs","needs"}));
        click("tabHistory");
        QTRY_COMPARE(sections(), (QStringList{"saved","saved"}));
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(savedId)),
                                          Q_ARG(QVariant, QVariant(false))));
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "saved");
        click("undoAutoSave");
        QTRY_VERIFY(find("toastMessage"));
        QVERIFY(find("toastMessage")->property("text").toString().contains("Archive"));
        QTRY_COMPARE(w.review(true).size(),3);
        QCOMPARE(f.store->get(savedId)->status,MemoryStatus::Archived);
        QCOMPARE(w.pending(),3);
    }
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
        openSuggestions(root);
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
    void reviewGroups()
    {
        TestStore f;
        QVERIFY(f.opened);
        Window w;
        QVERIFY(w.open());
        auto add=[&](QString body) {
            auto request=addRequest(body,"general");
            request.importBatchId="test_batch";
            return f.store->propose(request,Actor::forImport("test","codex"));
        };
        auto project=add("# Task Group: Player sync\nscope: player");
        auto task=add("## Task 1: Fix audio sync");
        auto keywords=add("### keywords\n- sync");
        auto a=add("### User preferences\n- Start in muted mode.");
        auto b=add("### Reusable knowledge\n- Track offsets have independent values.");
        QVERIFY(project && task && keywords && a && b);
        auto rows=w.review(false);
        QCOMPARE(rows.size(),5);
        QCOMPARE(rows[3].toMap()["project"].toString(),"Player");
        QCOMPARE(rows[3].toMap()["groupTitle"].toString(),"Fix audio sync");
        QCOMPARE(rows[3].toMap()["groupKey"],rows[4].toMap()["groupKey"]);
        QVERIFY(rows[2].toMap()["fragment"].toBool());
        QVERIFY(!rows[3].toMap()["fragment"].toBool());
        QVERIFY(w.acceptMany({project->id,task->id,keywords->id},true));
        QCOMPARE(w.review(false).first().toMap()["groupTitle"].toString(),"Fix audio sync");
        QVERIFY(w.acceptMany({a->id,b->id},false));
        QCOMPARE(w.review(true).size(),2);
        QCOMPARE(w.pending(),0);
    }
    void componentMapTopics()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        for (const auto &part : {QString("frontend"),QString("backend"),QString("shared")}) {
            const auto path = "orchard-app/" + part;
            auto request = addRequest("Release configuration for " + part, "project/" + path);
            request.importBatchId = "learn_" + part;
            auto proposal = f.store->propose(request,Actor::forAgent("codex",part,"Learning / " + path));
            VERIFY_OK(proposal);
            VERIFY_OK(f.store->accept(proposal->id, theUser()));
        }
        const auto saved = w.review(true);
        QCOMPARE(saved.size(),3);
        for (const auto &item : saved)
            QCOMPARE(item.toMap()["project"].toString(),"Orchard-app");
        const auto rows = w.browse(false,"active","");
        QCOMPARE(rows.size(),3);
        for (const auto &row : rows)
            QCOMPARE(row.toMap()["topic"].toString(),"Orchard app");
        QVERIFY(rows.first().toMap()["area"] != rows.last().toMap()["area"]);

        auto request = addRequest("Stable release restores the window.", "project/01234567-89abcdef12345678");
        request.importBatchId = "learn_release";
        auto proposal = f.store->propose(request, Actor::forAgent("codex", "release", "Learning / 01234567-89abcdef12345678"));
        VERIFY_OK(proposal);
        auto accepted = f.store->accept(proposal->id, theUser());
        VERIFY_OK(accepted);
        MemoryPatch correction;
        correction.area = "project/orchard-app";
        VERIFY_OK(f.store->update(accepted->memory.id, 1, correction, theUser()));
        const auto corrected = w.review(true);
        QCOMPARE(corrected.size(), 4);
        for (const auto &item : corrected)
            QCOMPARE(item.toMap()["project"].toString(), "Orchard-app");
    }
    void agentThreadNotes()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const auto learn = [&](const QString &body, const QString &ref) {
            auto request = addRequest(body, "project/orchard");
            request.importBatchId = "learn_" + body.left(4);
            auto proposal = f.store->propose(request, Actor::forAgent("claude", body.left(4), ref));
            VERIFY_OK(proposal);
            VERIFY_OK(f.store->accept(proposal->id, theUser()));
        };
        learn("Pump relays open before the valve.", "Learning (agent thread) / orchard");
        learn("Rows are pruned from the north.", "Learning / orchard");
        const auto saved = w.review(true);
        QCOMPARE(saved.size(), 2);
        for (const auto &item : saved) {
            const auto row = item.toMap();
            // Activity says when agents ran the thread, and still groups the note under its project.
            QCOMPARE(row["agentThread"].toBool(), row["body"].toString().startsWith("Pump"));
            QCOMPARE(row["project"].toString(), "Orchard");
        }
    }
    void throwawaySessionTopics()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        VERIFY_OK(f.store->create(draft("Orchard release checklist.", "project/orchard-app"), theUser()));
        auto learn = [&](QString text, QString folder, Kind kind) {
            auto request = addRequest(text, "general");
            request.fields.kind = kind;
            auto proposal = f.store->propose(request, Actor::forAgent("claude", folder, "Learning / " + folder));
            VERIFY_OK(proposal);
            VERIFY_OK(f.store->accept(proposal->id, theUser()));
        };
        const QString scratch = "2026-12-26-something-is-using-dis-k-d93cec18";
        learn("Quick Look keeps volumes busy.", scratch, Kind::Fact);
        learn("List open files on a volume with lsof.", scratch, Kind::Procedure);
        learn("Orchard builds need a clean cache.", "orchard-app", Kind::Fact);
        QHash<QString, QString> topics;
        for (const auto &row : w.browse(false, "active", ""))
            topics.insert(row.toMap()["body"].toString(), row.toMap()["topic"].toString());
        // A worktree folder no project note shares is a throwaway session, not a topic.
        QCOMPARE(topics["Quick Look keeps volumes busy."], "General");
        QCOMPARE(topics["List open files on a volume with lsof."], "Procedures");
        QCOMPARE(topics["Orchard builds need a clean cache."], "Orchard app");
        for (const auto &row : w.browse(false, "active", "lsof"))
            QCOMPARE(row.toMap()["topic"].toString(), "Procedures");
    }
    void claudeProjectGroups()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto add = [&](QString folder, QString title) {
            auto p = addRequest(title + " sample content", "general");
            p.fields.title = title;
            p.fields.sensitivity = Sensitivity::Private;
            p.importBatchId = "shared";
            auto project = QString(QDir::homePath()).replace('/', '-') + "-Developer-" + folder;
            auto path = f.env.root() + "/projects/" + project + "/memory/" + title + ".md";
            return f.store->propose(p, Actor::forImport(path, "claude"));
        };
        auto vpn = add("data-usage", "keep-vpn-in-app-list");
        auto usage = add("data-usage", "network-totals");
        auto player = add("player", "minimum-version");
        QVERIFY(vpn && usage && player);
        auto rows = w.review(false);
        QCOMPARE(rows.size(), 3);
        auto first = rows[0].toMap();
        QCOMPARE(first["project"].toString(), "Data-usage");
        QCOMPARE(first["groupTitle"], first["project"]);
        QCOMPARE(first["groupKey"], rows[1].toMap()["groupKey"]);
        QVERIFY(first["groupKey"] != rows[2].toMap()["groupKey"]);
        QCOMPARE(rows[2].toMap()["project"].toString(), "Player");
        QVERIFY(w.acceptMany({vpn->id, player->id}, false));
        auto saved = w.review(true);
        QCOMPARE(saved.size(), 2);
        QCOMPARE(saved[0].toMap()["project"], first["project"]);
        QCOMPARE(saved[0].toMap()["sensitivity"].toString(), "private");
        QCOMPARE(saved[0].toMap()["area"].toString(), "general");
        QCOMPARE(w.review(false).first().toMap()["groupKey"], first["groupKey"]);
    }

    void dismissKeepsReadingPosition()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QStringList ids;
        for (int i = 0; i < 30; ++i) {
            auto p = addRequest(QString("Entry %1. ").arg(i) + QString("Topic%1 detail%1 example%1.\n").arg(i).repeated(i ? 1+i%6 : 9), "general");
            p.fields.title = QString("Note %1").arg(i);
            p.importBatchId = "shared";
            auto ref = f.env.root() + "/projects/library/memory/" + QString::number(i) + ".md";
            auto item = f.store->propose(p, Actor::forImport(ref, "claude"));
            QVERIFY(item);
            ids.append(item->id);
        }
        QVERIFY(w.comparisons().isEmpty());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find = [root](const QString &name) -> QQuickItem * {
            QList<QQuickItem *> tree{root->contentItem()};
            while (!tree.isEmpty()) {
                auto child = tree.takeLast();
                if (child->objectName() == name && child->isVisible())
                    return child;
                tree.append(child->childItems());
            }
            return nullptr;
        };
        openSuggestions(root);
        QTRY_VERIFY(find("preview-" + ids.first()));
        QVERIFY(!find("full-" + ids.first()));
        auto more = find("details-" + ids.first());
        QVERIFY(more);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, more->mapToScene(more->boundingRect().center()).toPoint());
        QTRY_VERIFY(find("full-" + ids.first()));
        QVERIFY(!find("preview-" + ids.first()));
        auto list = find("reviewList");
        QVERIFY(list);
        QCOMPARE(list->property("count").toInt(), 30);
        QVERIFY(QMetaObject::invokeMethod(list,"positionViewAtIndex",Q_ARG(int,14),Q_ARG(int,0)));
        QTest::qWait(100);
        QTRY_VERIFY(find("dismiss-" + ids[14]));
        auto button = find("dismiss-" + ids[14]);
        auto point = button->mapToScene(button->boundingRect().center());
        QVERIFY(list->contains(list->mapFromScene(point)));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        QTRY_COMPARE(w.pending(), 29);
        QTest::qWait(150);
        auto next = find("suggestion-" + ids[15]);
        QVERIFY(next);
        QVERIFY(qAbs(next->mapToItem(list, QPointF()).y()) < 3);
        const auto dir = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!dir.isEmpty())
            QVERIFY(root->grabWindow().save(QDir(dir).filePath("afterDismiss.png")));

        // The top item survives when dismissing a later note. Preserve its partial offset.
        list->setProperty("contentY", list->property("contentY").toDouble() + 61);
        QTest::qWait(60);
        auto later = find("dismiss-" + ids[16]);
        QVERIFY(later);
        point = later->mapToScene(later->boundingRect().center());
        QVERIFY(list->contains(list->mapFromScene(point)));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        QTRY_COMPARE(w.pending(), 28);
        QTest::qWait(150);
        auto previous = find("suggestion-" + ids[15]);
        QVERIFY(previous);
        QVERIFY(qAbs(previous->mapToItem(list, QPointF()).y() + 61) < 3);

        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        QTest::qWait(100);
        // The first pass creates the variable-height delegates at the end.
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtEnd"));
        QTest::qWait(60);
        auto last = find("dismiss-" + ids.last());
        QVERIFY(last);
        point = last->mapToScene(last->boundingRect().center());
        QVERIFY(list->contains(list->mapFromScene(point)));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        QTRY_COMPARE(w.pending(), 27);
        QTest::qWait(350);
        auto remaining = find("suggestion-" + ids[28]);
        QVERIFY(remaining);
        auto bottom = remaining->mapToItem(list, QPointF(0,remaining->height())).y();
        QVERIFY2(qAbs(bottom - list->height()) < 3, qPrintable(QString("Bottom %1, viewport %2").arg(bottom).arg(list->height())));
    }

    void receiptUndo()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QStringList saved;
        for (QString text : {"The herb bed sits beside the kitchen door.", "Basil needs full sun all day."}) {
            auto p = f.store->propose(addRequest(text, "project/garden"), Actor::forAgent("codex", "s1"));
            VERIFY_OK(p);
            auto a = f.store->accept(p->id, theUser(), {}, onBehalfReason("Carlos asked to save the garden notes"));
            VERIFY_OK(a);
            saved << a->memory.id;
        }
        VERIFY_OK(setBatchLabel(*f.store, "session:codex/s1", "Garden import"));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // With nothing waiting, Activity opens on the receipt of what was saved for the user.
        const auto session = root->property("session").toMap();
        QCOMPARE(session["section"].toString(), "saved");
        QCOMPARE(session["title"].toString(), "Garden import");
        QTRY_VERIFY(find("sessionSummary"));
        // With no suggestion count or import links, the list gets the whole sidebar.
        auto sidebar = find("memoryPanel");
        auto list = find("groupList");
        QVERIFY(sidebar && list);
        QTRY_VERIFY(list->height() > 0);
        QVERIFY(find("tabReview") && find("tabHistory"));
        QTRY_COMPARE(list->mapToItem(sidebar, QPointF(0, list->height())).y(), sidebar->height());
        QVERIFY(find("sessionSummary")->property("text").toString().contains("Saved for you by Codex  ·  2 notes"));
        QVERIFY(find("sessionHelp")->property("text").toString().startsWith("Carlos asked to save the garden notes."));
        click("undoReceipt");
        click("acceptConfirmation");
        QTRY_COMPARE(f.store->get(saved[0])->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(saved[1])->status, MemoryStatus::Archived);
        QTRY_VERIFY(find("toastMessage"));
        QCOMPARE(find("toastMessage")->property("text").toString(), "Undid 2 changes.");
    }
    void groupSaveRechecksEachSuggestion()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto a = f.store->propose(addRequest("The demo runs at 10 every Tuesday.", "project/garden"), Actor::forAgent("codex", "s1"));
        auto b = f.store->propose(addRequest("The herb bed sits beside the kitchen door.", "project/garden"), Actor::forAgent("codex", "s1"));
        VERIFY_OK(a);
        VERIFY_OK(b);
        // After the list loaded, another process saves a note that contradicts one of them.
        VERIFY_OK(f.store->create(draft("The demo runs at 11 every Tuesday.", "project/garden"), theUser()));
        QSignalSpy notices(&w, &Window::notice);
        QVERIFY(w.acceptMany({a->id, b->id}, false));
        QCOMPARE(f.store->proposal(a->id)->status, ProposalStatus::Pending);
        QCOMPARE(f.store->proposal(b->id)->status, ProposalStatus::Accepted);
        QCOMPARE(notices.size(), 1);
    }
    void misspelledAreas()
    {
        TestStore f;
        Scopes scopes(f.db);
        ScopeRule named;
        named.pattern = "~/somewhere";
        named.areasAllowed = QStringList{"projects"};
        const auto rule = scopes.addRule(named, theUser());
        VERIFY_OK(rule);
        auto old = f.store->propose(addRequest("The kiln fires at noon.", "projects/kiln"), Actor::forAgent("codex", "s1"));
        auto good = f.store->propose(addRequest("The herb bed sits beside the door.", "project/garden"), Actor::forAgent("codex", "s1"));
        VERIFY_OK(old);
        VERIFY_OK(good);
        VERIFY_OK(scopes.removeRule(rule->id, theUser()));
        Window w;
        QVERIFY(w.open());
        QSignalSpy notices(&w, &Window::notice);
        const QVariantMap wrong{{"body", "Ships on Friday."}, {"area", "projects/tasker"}};
        QVERIFY(!w.apply("save", "", 0, wrong));
        QCOMPARE(notices.size(), 1);
        QVERIFY(notices.first().first().toString().contains("Did you mean 'project/tasker'?"));
        // One old suggestion doesn't stop the rest of its group.
        QVERIFY(w.acceptMany({old->id, good->id}, false));
        QCOMPARE(f.store->proposal(old->id)->status, ProposalStatus::Pending);
        QCOMPARE(f.store->proposal(good->id)->status, ProposalStatus::Accepted);
        QVERIFY(!w.apply("accept", old->id, 0, {}));
        QVERIFY(w.apply("accept", old->id, 0, {{"area", "project/kiln"}}));
    }
    void receiptRowsFollowTheProposalBatch()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        // A note that first came from an import, then edited in an agent session.
        auto imported = addRequest("The herb bed sits beside the kitchen door.", "project/garden");
        imported.importBatchId = "b_import1";
        auto p = f.store->propose(imported, Actor::forImport("ref", "codex"));
        VERIFY_OK(p);
        auto saved = f.store->accept(p->id, theUser());
        VERIFY_OK(saved);
        ProposalRequest edit;
        edit.action = ProposalAction::Update;
        edit.targetId = saved->memory.id;
        edit.fields.body = "The herb bed sits beside the back door.";
        auto e = f.store->propose(edit, Actor::forAgent("claude", "s1"));
        VERIFY_OK(e);
        VERIFY_OK(f.store->accept(e->id, theUser()));
        // A forget in another session still gets a receipt.
        auto other = f.store->create(draft("The old wiki lives on the intranet.", "project/garden"), theUser());
        VERIFY_OK(other);
        ProposalRequest forget;
        forget.action = ProposalAction::Forget;
        forget.targetId = other->id;
        auto g = f.store->propose(forget, Actor::forAgent("codex", "s2"));
        VERIFY_OK(g);
        VERIFY_OK(f.store->accept(g->id, theUser()));
        QVariantMap edited, forgotten;
        for (const auto &row : w.review(true)) {
            const auto m = row.toMap();
            if (m["proposalId"].toString() == e->id)
                edited = m;
            if (m["proposalId"].toString() == g->id)
                forgotten = m;
        }
        QCOMPARE(edited["batch"].toString(), "session:claude/s1");
        QVERIFY(edited["import_batch_id"].isNull());
        // Claude made the edit, though Codex imported the note.
        QCOMPARE(edited["source_agent"].toString(), "claude");
        QCOMPARE(forgotten["status"].toString(), "archived");
        QCOMPARE(forgotten["action"].toString(), "forget");
    }
    void conflictCard()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto old = f.store->create(draft("The garden opens to the public at eight every morning.", "project/garden"), theUser());
        VERIFY_OK(old);
        auto request = addRequest("The garden opens to the public at nine every morning.", "project/garden");
        request.fields.title = "Garden opening time";
        auto q = f.store->propose(request, Actor::forAgent("claude", "garden"));
        VERIFY_OK(q);
        auto calm = addRequest("The herb bed sits beside the kitchen door.", "project/garden");
        VERIFY_OK(f.store->propose(calm, Actor::forAgent("claude", "garden")));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // The contradiction opens first, on its own, with both sentences side by side.
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "needs");
        QCOMPARE(root->property("current").toMap()["id"].toString(), q->id);
        QTRY_VERIFY(find("conflictCard"));
        QCOMPARE(find("conflictTheirs")->property("text").toString(),
                 "Saved note says: The garden opens to the public at eight every morning.");
        QCOMPARE(find("conflictMine")->property("text").toString(),
                 "This suggestion says: The garden opens to the public at nine every morning.");
        QVERIFY(!find("saveGroup"));
        {   // A drawn frame means the layout has been redone since Activity opened.
            QSignalSpy frames(root, &QQuickWindow::frameSwapped);
            root->update();
            QTRY_VERIFY(frames.count() > 0);
        }
        click("conflictReplace");
        QTRY_COMPARE(f.store->proposal(q->id)->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        QTRY_VERIFY(find("toastMessage"));
        QCOMPARE(find("toastMessage")->property("text").toString(), "Saved. The old note moved to Archive.");
        // Only the calm note is left, ready to save, with no card.
        QCOMPARE(w.pending(), 1);
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "ready");
        QVERIFY(!find("conflictCard"));

        // Two contradicting suggestions: Keep both saves the pair.
        for (QString time : {"ten", "eleven"}) {
            auto r = addRequest("The demo runs at " + time + " every Tuesday.", "project/garden");
            VERIFY_OK(f.store->propose(r, Actor::forAgent("claude", "garden")));
        }
        // Reopening Activity starts again from the top, where the new contradiction waits.
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "needs");
        QTRY_VERIFY(find("conflictBoth"));
        QCOMPARE(find("conflictReplace")->property("text").toString(), "Keep this one");
        {   // A drawn frame means the layout has been redone since Activity opened.
            QSignalSpy frames(root, &QQuickWindow::frameSwapped);
            root->update();
            QTRY_VERIFY(frames.count() > 0);
        }
        click("conflictBoth");
        QTRY_COMPARE(w.pending(), 1);
        QCOMPARE(find("toastMessage")->property("text").toString(), "Saved both suggestions.");
    }
    void noteCheckCard()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto green = f.store->create(draft("Merge the orchard pull request when checks are green.", "prefs"), theUser());
        auto asked = f.store->create(draft("Merge the orchard pull request only after the owner says so.", "project/orchard"), theUser());
        VERIFY_OK(green);
        VERIFY_OK(asked);
        NoteChecks checks(f.db);
        auto flag = [&](const QString &verdict) {
            for (int read = 0; read < 2; ++read) {
                auto pairs = checks.waiting(16);
                VERIFY_OK(pairs);
                QCOMPARE(pairs->size(), 1);
                const auto &p = pairs->first();
                VERIFY_OK(checks.record(*pairs, {{"checked", 1}, {"findings", QJsonArray{QJsonObject{{"pair", 1}, {"verdict", verdict},
                    {"stale", "none"}, {"quote_a", p.a.body}, {"quote_b", p.b.body}, {"reason", "One merges when green, the other waits for the owner."}}}}},
                    "claude", QDateTime::currentSecsSinceEpoch()));
            }
        };
        flag("conflict");
        QCOMPARE(w.pending(), 1);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        auto click = [&](QString name) {
            QTRY_VERIFY(find(name));
            QSignalSpy frames(root, &QQuickWindow::frameSwapped);
            root->update();
            QTRY_VERIFY(frames.count() > 0);
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, find(name)->mapToScene(find(name)->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "needs");
        QTRY_VERIFY(find("noteCheckCard"));
        QCOMPARE(find("noteCheckReason")->property("text").toString(), "One merges when green, the other waits for the owner.");
        QVERIFY(find("noteCheckSide0") && find("noteCheckSide1") && !find("reviewList") && !find("noteCheckChat"));
        // The suggestion keys act on proposals. They must not reach a pair of saved notes.
        QVERIFY(!root->property("queueKeys").toBool());
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!shots.isEmpty()) {
            QTest::qWait(150);
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("noteCheck.png")));
        }
        // An agent can recommend a side. The open card picks it up, and the owner still decides.
        QVERIFY(!find("noteCheckAdvice") && !find("noteCheckKeep0")->property("primary").toBool());
        click("copyReviewPrompt");
        const auto prompt = QGuiApplication::clipboard()->text();
        QVERIFY(prompt.contains("checks recommend CHECK --keep ID") && prompt.contains("Do not edit or archive any note"));
        const auto finding = checks.open()->first();
        const QStringList choices{"noteCheckKeep0", "noteCheckKeep1", "noteCheckBoth"};
        const auto places = [&] {
            QList<QRectF> list;
            for (const auto &name : choices)
                list << find(name)->mapRectToScene(find(name)->boundingRect());
            return list;
        };
        const auto before = places();
        const auto why = QString("The code merges on green. ").repeated(11).trimmed();
        VERIFY_OK(checks.advise(finding.id, finding.other->id, why, "codex"));
        QTRY_VERIFY_WITH_TIMEOUT(find("noteCheckAdvice"), 6000);
        QCOMPARE(find("noteCheckAdvice")->property("text").toString(), "Codex recommends keeping only “" + finding.note.title.chopped(1) + "”.");
        QCOMPARE(find("noteCheckAdviceWhy")->property("text").toString(), why);
        // It arrived by itself, so no choice may have moved under the pointer.
        QTest::qWait(150);
        QCOMPARE(places(), before);
        VERIFY_OK(checks.advise(finding.id, finding.other->id, why, "claude"));
        QTRY_VERIFY_WITH_TIMEOUT(find("noteCheckAdvice")->property("text").toString().startsWith("Claude recommends"), 6000);
        QVERIFY(find("noteCheckKeep0")->property("primary").toBool());
        QVERIFY(!find("noteCheckKeep1")->property("primary").toBool() && !find("noteCheckBoth")->property("primary").toBool());
        QCOMPARE(w.pending(), 1);
        if (!shots.isEmpty()) {
            QTest::qWait(150);
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("noteCheckAdvice.png")));
        }
        // The same words, split differently between the agent and the reason.
        VERIFY_OK(checks.advise(finding.id, "keep", "Review says both apply.", "codex"));
        QTRY_COMPARE_WITH_TIMEOUT(find("noteCheckAdviceWhy")->property("text").toString(), "Review says both apply.", 6000);
        VERIFY_OK(checks.advise(finding.id, "keep", "says both apply.", "codex Review"));
        QTRY_COMPARE_WITH_TIMEOUT(find("noteCheckAdviceWhy")->property("text").toString(), "says both apply.", 6000);
        VERIFY_OK(checks.advise(finding.id, "keep", "They cover different branches.", "someone"));
        QTRY_COMPARE_WITH_TIMEOUT(find("noteCheckAdvice")->property("text").toString(), "An agent recommends keeping both.", 6000);
        QVERIFY(find("noteCheckBoth")->property("primary").toBool() && !find("noteCheckKeep0")->property("primary").toBool());
        click("noteCheckBoth");
        QTRY_COMPARE(w.pending(), 0);
        QTRY_VERIFY(!find("noteCheckCard"));
        QCOMPARE(f.store->get(green->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(asked->id)->status, MemoryStatus::Active);

        // An edit makes the pair new again. Keeping one side archives the other.
        MemoryPatch patch;
        patch.body = "Merge the orchard pull request when checks are green, without asking.";
        VERIFY_OK(f.store->update(green->id, 1, patch, theUser()));
        flag("conflict");
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("noteCheckKeep0"));
        const auto kept = checks.open()->first().note.id, gone = checks.open()->first().other->id;
        click("noteCheckKeep0");
        QTRY_COMPARE(f.store->get(gone)->status, MemoryStatus::Archived);
        QCOMPARE(f.store->get(kept)->status, MemoryStatus::Active);

        // A chat can contradict a single note.
        VERIFY_OK(checks.recordChat(*f.store->get(kept), "we stopped merging that way", "The merge rule changed.", "codex",
                                    QDateTime::currentSecsSinceEpoch()));
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("noteCheckChat"));
        QVERIFY(find("noteCheckChat")->property("text").toString().contains("we stopped merging that way"));
        QVERIFY(!find("noteCheckSide1"));
        VERIFY_OK(checks.advise(checks.open()->first().id, kept, "The chat replaced it.", "claude"));
        QTRY_VERIFY_WITH_TIMEOUT(find("noteCheckAdvice"), 6000);
        QCOMPARE(find("noteCheckAdvice")->property("text").toString(), "Claude recommends archiving this note.");
        QVERIFY(find("noteCheckKeep0")->property("primary").toBool() && !find("noteCheckBoth")->property("primary").toBool());
        click("noteCheckEdit0");
        QTRY_VERIFY(root->property("editing").toBool());
        QCOMPARE(root->property("current").toMap()["id"].toString(), kept);
    }
    void noteCheckUsesTheWholePane()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const QString tail = " The orchard keeps a list of merge rules for every pull request, and each rule names who may merge.";
        auto green = f.store->create(draft("Merge the orchard pull request when checks are green." + tail, "project/orchard"), theUser());
        auto asked = f.store->create(draft("Merge the orchard pull request only after the owner says so." + tail, "project/orchard"), theUser());
        VERIFY_OK(green);
        VERIFY_OK(asked);
        NoteChecks checks(f.db);
        for (int read = 0; read < 2; ++read) {
            auto pairs = checks.waiting(16);
            VERIFY_OK(pairs);
            QCOMPARE(pairs->size(), 1);
            VERIFY_OK(checks.record(*pairs, {{"checked", 1}, {"findings", QJsonArray{QJsonObject{{"pair", 1}, {"verdict", "conflict"},
                {"stale", "none"}, {"quote_a", pairs->first().a.body.left(50)}, {"quote_b", pairs->first().b.body.left(50)},
                {"reason", "One merges as soon as the checks are green, but the other waits until the owner has said so in the "
                           "pull request; neither note says which wins."}}}}}, "claude", QDateTime::currentSecsSinceEpoch()));
        }
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        const auto box = [&](const QString &name) { return find(name)->mapRectToScene(find(name)->boundingRect()); };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("noteCheckCard"));
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        for (const QSize size : {QSize(1280, 720), QSize(1100, 740)}) {
            root->resize(size);
            QTest::qWait(200);
            if (!shots.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(shots).filePath(QString("noteCheckPane%1.png").arg(size.width()))));
            // No choice is cut off while the pane has room for it, and nothing scrolls without need.
            QVERIFY2(box("noteCheckBoth").bottom() <= box("noteCheckCard").bottom(), qPrintable(QString::number(size.width())));
            QVERIFY(find("noteCheckCard")->property("contentHeight").toDouble() <= find("noteCheckCard")->height());
            // The cards end where the lines above and below them end.
            QCOMPARE(box("noteCheckSide1").right(), box("sessionRule").right());
        }
    }
    void adviceNeverMovesAChoice()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const auto filler = QString(" The orchard keeps a long list of merge rules for every pull request.").repeated(20);
        auto green = f.store->create(draft("Merge the orchard pull request when checks are green." + filler, "project/orchard"), theUser());
        auto asked = f.store->create(draft("Merge the orchard pull request only after the owner says so." + filler, "project/orchard"), theUser());
        VERIFY_OK(green);
        VERIFY_OK(asked);
        NoteChecks checks(f.db);
        for (int read = 0; read < 2; ++read) {
            auto pairs = checks.waiting(16);
            VERIFY_OK(pairs);
            QCOMPARE(pairs->size(), 1);
            VERIFY_OK(checks.record(*pairs, {{"checked", 1}, {"findings", QJsonArray{QJsonObject{{"pair", 1}, {"verdict", "conflict"},
                {"stale", "none"}, {"quote_a", pairs->first().a.body.left(50)}, {"quote_b", pairs->first().b.body.left(50)},
                {"reason", "One merges when green, the other waits for the owner."}}}}}, "claude", QDateTime::currentSecsSinceEpoch()));
        }
        const auto finding = checks.open()->first();
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        root->resize(1100, 650);
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("noteCheckCard"));
        QTest::qWait(200);
        auto card = find("noteCheckCard");
        const double bottom = card->property("contentHeight").toDouble() - card->height();
        // The case that goes wrong: nothing below to scroll to, so a taller card would shift its content.
        QVERIFY(bottom > 20);
        card->setProperty("contentY", bottom);
        QTest::qWait(100);
        const auto places = [&] {
            QList<QRectF> list;
            for (const auto name : {"noteCheckKeep0", "noteCheckKeep1", "noteCheckBoth", "noteCheckCard"})
                list << find(name)->mapRectToScene(find(name)->boundingRect());
            return list;
        };
        const auto before = places();
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        for (const auto &why : {QString("The code merges on green. ").repeated(11).trimmed(), QString("It merges."),
                                QString("The owner decides here. ").repeated(12).trimmed()}) {
            VERIFY_OK(checks.advise(finding.id, finding.other->id, why, "codex"));
            QTRY_VERIFY_WITH_TIMEOUT(find("noteCheckAdviceWhy") && find("noteCheckAdviceWhy")->property("text").toString() == why, 6000);
            QTest::qWait(150);
            QCOMPARE(places(), before);
            if (!shots.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(shots).filePath("noteCheckScrolled.png")));
        }
        // All of it can be read. Dropping it while scrolled to its end leaves everything in place too.
        card->setProperty("contentY", card->property("contentHeight").toDouble() - card->height());
        QTest::qWait(100);
        const auto why = find("noteCheckAdviceWhy");
        QVERIFY(why->mapRectToScene(why->boundingRect()).bottom() <= before[3].bottom());
        const auto read = places();
        VERIFY_OK(f.db.exec("UPDATE note_checks SET advice=''"));
        QTRY_VERIFY_WITH_TIMEOUT(!find("noteCheckAdvice"), 6000);
        QTest::qWait(150);
        QCOMPARE(places(), read);
        QVERIFY(read[3].contains(read[2]));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, read[2].center().toPoint());
        QTRY_COMPARE(w.pending(), 0);
        QCOMPARE(f.store->get(green->id)->status, MemoryStatus::Active);
        QCOMPARE(f.store->get(asked->id)->status, MemoryStatus::Active);
    }
    void reviewQueueByKeyboard()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        QStringList ids;
        for (QString text : {"The compost bin sits behind the shed.", "The rain barrel fills from the greenhouse roof.",
                             "The herb garden beside the kitchen door grows basil, thyme, rosemary and mint."}) {
            auto p = f.store->propose(addRequest(text, "project/garden"), Actor::forAgent("claude", "garden"));
            VERIFY_OK(p);
            ids << p->id;
        }
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto currentId = [&] { return root->property("current").toMap()["id"].toString(); };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // One row per suggestion, each saying what kind of decision it needs.
        QTRY_COMPARE(root->property("groups").toList().size(), 3);
        auto tag = [&](const QString &id) {
            QVariant out;
            for (const auto &g : root->property("groups").toList())
                if (g.toMap()["items"].toList().first().toMap()["id"].toString() == id)
                    QMetaObject::invokeMethod(root, "decisionTag", Q_RETURN_ARG(QVariant, out),
                                              Q_ARG(QVariant, g.toMap()["items"].toList().first()));
            return out.toString();
        };
        QCOMPARE(tag(ids[2]), "Similar to a saved note");
        QCOMPARE(tag(ids[0]), "");
        QTRY_VERIFY(find("keysHint"));

        // S saves the open suggestion and the next one opens; arrows move; D dismisses.
        const QString first = currentId();
        QVERIFY(ids.contains(first));
        QTest::keyClick(root, Qt::Key_S);
        QTRY_COMPARE(f.store->proposal(first)->status, ProposalStatus::Accepted);
        QTRY_VERIFY(!currentId().isEmpty() && currentId() != first);
        QCOMPARE(root->property("groups").toList().size(), 2);
        const QString second = currentId();
        QTest::keyClick(root, Qt::Key_Down);
        QTRY_VERIFY(currentId() != second);
        QTest::keyClick(root, Qt::Key_Up);
        QTRY_COMPARE(currentId(), second);
        // A similar note needs a choice on its card, so S does nothing there.
        if (second == ids[2]) {
            QVERIFY(!find("keysHint")->property("text").toString().contains("S save"));
            QTest::keyClick(root, Qt::Key_Down);
            QTRY_VERIFY(currentId() != ids[2]);
        }
        const QString plainOne = currentId();
        QTest::keyClick(root, Qt::Key_D);
        QTRY_COMPARE(f.store->proposal(plainOne)->status, ProposalStatus::Rejected);
        QTRY_COMPARE(currentId(), ids[2]);
        QVERIFY(!find("keysHint")->property("text").toString().contains("S save"));
        QTest::keyClick(root, Qt::Key_S);
        QTest::qWait(150);
        QCOMPARE(f.store->proposal(ids[2])->status, ProposalStatus::Pending);

        // Typing in the search field doesn't trigger the keys.
        auto search = root->findChild<QQuickItem *>("query");
        QVERIFY(search);
        search->forceActiveFocus();
        QTRY_VERIFY(search->hasActiveFocus());
        // Searching re-selects through the window; a script error here means it didn't.
        QTest::failOnWarning(QRegularExpression("Error|TypeError|ReferenceError"));
        QTest::keyClick(root, Qt::Key_D);
        QTest::qWait(150);
        QCOMPARE(search->property("text").toString(), "d");
        QCOMPARE(f.store->proposal(ids[2])->status, ProposalStatus::Pending);
        // The search re-selects through the window, so the open suggestion matches the list.
        QCOMPARE(currentId(), root->property("session").toMap()["items"].toList().first().toMap()["id"].toString());

        // History holds what was saved.
        auto tab = find("tabHistory");
        QVERIFY(tab);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, tab->mapToScene(tab->boundingRect().center()).toPoint());
        QTRY_COMPARE(root->property("activityTab").toInt(), 1);
        QTRY_VERIFY(!root->property("groups").toList().isEmpty());
        for (const auto &g : root->property("groups").toList())
            QCOMPARE(g.toMap()["section"].toString(), "saved");
        QVERIFY(!find("keysHint"));
    }
    void reviewQueueSafety()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        // An agent's own note, which a forget suggestion may archive without needing review.
        auto seed = f.store->propose(addRequest("The old wiki lives on the intranet.", "project/garden"), Actor::forAgent("claude", "seed"));
        VERIFY_OK(seed);
        auto seeded = f.store->accept(seed->id, theUser());
        VERIFY_OK(seeded);
        QStringList ready;
        for (QString text : {"The compost bin sits behind the shed.", "The rain barrel fills from the greenhouse roof.",
                             "The tool shed key hangs on the porch.", "The pond pump runs from a timer.",
                             "The seed trays sit on the north windowsill.", "The ladder hangs in the garage."}) {
            auto p = f.store->propose(addRequest(text, "project/garden"), Actor::forAgent("claude", "garden"));
            VERIFY_OK(p);
            ready << p->id;
        }
        auto instruction = f.store->propose(addRequest("Always water the herbs before breakfast.", "project/garden"), Actor::forAgent("claude", "garden"));
        VERIFY_OK(instruction);
        ProposalRequest forgetRequest;
        forgetRequest.action = ProposalAction::Forget;
        forgetRequest.targetId = seeded->memory.id;
        auto forget = f.store->propose(forgetRequest, Actor::forAgent("claude", "garden"));
        VERIFY_OK(forget);
        QVERIFY(reviewReasons(f.db, *forget)->isEmpty());

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        auto currentId = [&] { return root->property("current").toMap()["id"].toString(); };
        auto pick = [&](const QString &id) {
            for (const auto &g : root->property("groups").toList())
                if (g.toMap()["items"].toList().first().toMap()["id"].toString() == id) {
                    QVERIFY(QMetaObject::invokeMethod(root, "chooseGroup", Q_ARG(QVariant, g)));
                    return;
                }
            QFAIL("no row for that suggestion");
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_COMPARE(root->property("groups").toList().size(), 8);
        {   // A drawn frame means the layout has been redone since Activity opened.
            QSignalSpy frames(root, &QQuickWindow::frameSwapped);
            root->update();
            QTRY_VERIFY(frames.count() > 0);
        }

        // Decisions never repeat while a key is held.
        for (QString name : {"saveKey", "dismissKey", "editKey"}) {
            auto key = root->findChild<QObject *>(name);
            QVERIFY2(key, qPrintable(name));
            QVERIFY(!key->property("autoRepeat").toBool());
        }

        // S doesn't save something that needs a closer look; D still dismisses it.
        pick(instruction->id);
        QTRY_COMPARE(currentId(), instruction->id);
        QCOMPARE(root->property("session").toMap()["section"].toString(), "needs");
        QVERIFY(!root->property("canQuickSave").toBool());
        QTest::keyClick(root, Qt::Key_S);
        QTest::qWait(150);
        QCOMPARE(f.store->proposal(instruction->id)->status, ProposalStatus::Pending);

        // Rows with equal dates keep their order, so the next row is the one that was below.
        auto rowIds = [&] {
            QStringList out;
            for (const auto &g : root->property("groups").toList())
                out << g.toMap()["items"].toList().first().toMap()["id"].toString();
            return out;
        };
        const auto before = rowIds();
        const int at = before.indexOf(ready[0]);
        pick(ready[0]);
        QTRY_COMPARE(currentId(), ready[0]);
        const QString below = before[at + 1];
        QTest::keyClick(root, Qt::Key_D);
        QTRY_COMPARE(f.store->proposal(ready[0])->status, ProposalStatus::Rejected);
        QTRY_COMPARE(currentId(), below);

        // Arrow moves keep the list's current row, and its view, on the selection.
        auto list = find("groupList");
        pick(rowIds().first());
        for (int i = 0; i < 4; ++i)
            QTest::keyClick(root, Qt::Key_Down);
        QTRY_COMPARE(list->property("currentIndex").toInt(), 4);
        QCOMPARE(root->property("sessionIndex").toInt(), 4);
        QCOMPARE(currentId(), rowIds()[4]);

        // A picker that kept focus after its popup closed takes the keys, not the queue.
        root->setProperty("filtersOpen", true);
        auto level = find("levelFilter");
        QTRY_VERIFY(level);
        pick(ready[1]);
        level->forceActiveFocus();
        QTRY_VERIFY(level->hasActiveFocus());
        QVERIFY(!root->property("queueKeys").toBool());
        QTest::keyClick(root, Qt::Key_S);
        QTest::keyClick(root, Qt::Key_D);
        QTest::qWait(150);
        QCOMPARE(f.store->proposal(ready[1])->status, ProposalStatus::Pending);
        // The picker may have jumped to an option for the typed letter; clear it.
        level->setProperty("currentIndex", 0);
        root->setProperty("filtersOpen", false);
        find("groupList")->forceActiveFocus();
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(QString())), Q_ARG(QVariant, QVariant(true))));
        QTRY_COMPARE(root->property("groups").toList().size(), 7);

        // Bulk save can't run with an edit open, where it would drop the edit.
        pick(ready[1]);
        QTRY_VERIFY(root->property("queueKeys").toBool());
        QTest::keyClick(root, Qt::Key_E);
        QTRY_VERIFY(root->property("editing").toBool());
        auto bulk = root->findChild<QQuickItem *>("saveAllReady");
        QVERIFY(bulk && bulk->isVisible());
        QVERIFY(!bulk->isEnabled());
        click("cancelEdit");
        QTRY_VERIFY(!root->property("editing").toBool());
        QVERIFY(bulk->isEnabled());

        // The Archive confirmation acts on the suggestion it asked about, even if a notification
        // opens another one meanwhile.
        pick(forget->id);
        QTRY_COMPARE(currentId(), forget->id);
        QTest::keyClick(root, Qt::Key_S);
        QTRY_VERIFY(find("acceptConfirmation"));
        emit w.openSuggestion(ready[2]);
        QTRY_COMPARE(currentId(), ready[2]);
        click("acceptConfirmation");
        QTRY_COMPARE(f.store->proposal(forget->id)->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->proposal(ready[2])->status, ProposalStatus::Pending);
    }
    void reviewQueueFollowsChanges()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QStringList ids;
        for (int i = 0; i < 31; ++i) {
            auto p = f.store->propose(addRequest(QString("Garden bed %1%2 grows %3.").arg(QChar('a' + i / 26)).arg(QChar('a' + i % 26))
                                                     // Every other row wraps, so a dismissed row's successor can be taller.
                                                     .arg(i % 2 ? "beans along the whole southern fence beside the greenhouse and the old potting shed" : "kale"),
                                                 "project/garden"), Actor::forAgent("claude", "garden"));
            VERIFY_OK(p);
            ids << p->id;
        }
        auto wiki = f.store->create(draft("The old wiki lives on the intranet.", "project/garden"), theUser());
        VERIFY_OK(wiki);
        VERIFY_OK(f.store->archive(wiki->id, 1, theUser()));
        auto tool = f.store->create(draft("The tool shed key hangs on the porch.", "project/garden"), theUser());
        VERIFY_OK(tool);
        VERIFY_OK(f.store->archive(tool->id, 1, theUser()));

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto currentId = [&] { return root->property("current").toMap()["id"].toString(); };
        auto rowIds = [&] {
            QStringList out;
            for (const auto &g : root->property("groups").toList())
                out << g.toMap()["items"].toList().first().toMap()["id"].toString();
            return out;
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_COMPARE(root->property("groups").toList().size(), 31);
        auto list = find("groupList");
        QVERIFY(list);

        // A refresh that adds a row above keeps the list's current row on the selection, in view.
        for (int i = 0; i < 14; ++i)
            QTest::keyClick(root, Qt::Key_Down);
        QTRY_COMPARE(root->property("sessionIndex").toInt(), 14);
        const QString chosen = currentId();
        VERIFY_OK(f.store->propose(addRequest("Apple trees need pruning in winter.", "project/aaa"), Actor::forAgent("claude", "orchard")));
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(QString())), Q_ARG(QVariant, QVariant(true))));
        QTRY_COMPARE(root->property("groups").toList().size(), 32);
        QCOMPARE(currentId(), chosen);
        QCOMPARE(root->property("sessionIndex").toInt(), 15);
        QTRY_COMPARE(list->property("currentIndex").toInt(), 15);
        auto inView = [&] {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, list->property("currentIndex").toInt()));
            if (!row) return false;
            const qreal top = list->property("contentY").toReal();
            return row->y() >= top - 0.5 && row->y() + row->height() <= top + list->height() + 0.5;
        };
        QTRY_VERIFY(inView());
        // Dismissing keeps the next row whole on screen too, short or tall.
        for (int i = 0; i < 3; ++i) {
            const QString gone = currentId();
            QTest::keyClick(root, Qt::Key_D);
            QTRY_COMPARE(f.store->proposal(gone)->status, ProposalStatus::Rejected);
            QTRY_VERIFY(currentId() != gone && !currentId().isEmpty());
            QTest::qWait(100);
            QCOMPARE(list->property("currentIndex").toInt(), root->property("sessionIndex").toInt());
            QVERIFY2(inView(), qPrintable(QString("after dismiss %1").arg(i)));
        }

        // A search that narrows the queue opens what it found, and nothing when nothing matches.
        auto search = root->findChild<QQuickItem *>("query");
        QVERIFY(search);
        auto type = [&](const char *text) {
            for (const char *c = text; *c; ++c)
                QTest::keyClick(root, *c);
        };
        search->forceActiveFocus();
        type("beans");
        QTRY_VERIFY(f.store->proposal(currentId()) && f.store->proposal(currentId())->fields.body->contains("beans"));
        // It stays on a suggestion still listed (the open one if it matches), never one filtered out.
        QVERIFY(rowIds().contains(currentId()));
        QCOMPARE(currentId(), root->property("session").toMap()["items"].toList().first().toMap()["id"].toString());
        search->setProperty("text", "");
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(QString())), Q_ARG(QVariant, QVariant(true))));
        QTRY_VERIFY(!currentId().isEmpty());
        type("#");
        QTest::qWait(100);
        QVERIFY(root->property("groups").toList().isEmpty());
        QVERIFY(currentId().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(search, "clear"));

        // In Archive, the open memory follows the search as well.
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(2))));
        QTRY_VERIFY(!currentId().isEmpty());
        QVariantMap wikiRow;
        for (const auto &row : root->property("filtered").toList())
            if (row.toMap()["id"].toString() == wiki->id)
                wikiRow = row.toMap();
        QVERIFY(QMetaObject::invokeMethod(root, "select", Q_ARG(QVariant, QVariant(wikiRow))));
        QCOMPARE(currentId(), wiki->id);
        search->forceActiveFocus();
        type("p"); // only "porch" has a p
        QTest::qWait(100);
        QCOMPARE(root->property("filtered").toList().size(), 1);
        QCOMPARE(currentId(), tool->id);
    }
    void groupSaveLeavesSimilarSuggestions()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        QStringList ids;
        int i = 0;
        for (QString text : {"The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.",
                             "The compost bin sits behind the shed."}) {
            auto p = addRequest(text, "project/garden");
            p.importBatchId = "shared";
            auto ref = f.env.root() + "/projects/garden/memory/" + QString::number(i++) + ".md";
            auto item = f.store->propose(p, Actor::forImport(ref, "claude"));
            VERIFY_OK(item);
            ids << item->id;
        }
        QVERIFY(f.store->proposal(ids[0])->flags.contains(flags::similarTo(old->id)));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // The import stays one group; saving it leaves the similar suggestion for its card.
        QTRY_COMPARE(root->property("session").toMap()["items"].toList().size(), 2);
        {
            QSignalSpy frames(root, &QQuickWindow::frameSwapped);
            root->update();
            QTRY_VERIFY(frames.count() > 0);
        }
        click("saveGroup");
        QTRY_VERIFY(find("acceptConfirmation"));
        QCOMPARE(find("acceptConfirmation")->property("text").toString(), "Save 1");
        QVERIFY(find("confirmationMessage")->property("text").toString().contains("stays for you to compare"));
        click("acceptConfirmation");
        QTRY_COMPARE(f.store->proposal(ids[1])->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->proposal(ids[0])->status, ProposalStatus::Pending);
    }
    void foldsOnlyLongText()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        const auto suggest = [&](const QString &title, const QString &body, const QString &target = {}) {
            auto r = addRequest(body, "project/garden");
            r.fields.title = title;
            r.importBatchId = "shared";
            if (!target.isEmpty()) {
                r.action = ProposalAction::Supersede;
                r.targetId = target;
            }
            return f.store->propose(r, Actor::forImport(f.env.root() + "/projects/library/memory/" + title + ".md", "claude"))->id;
        };
        QStringList steps;
        for (int i = 0; i < 14; ++i)
            steps << QString("Step %1 waters the row marked %1.").arg(QChar('a' + i));
        auto old = f.store->create(draft("Tomatoes ripen under the south window.", "project/garden"), theUser());
        VERIFY_OK(old);
        const auto brief = suggest("Compost", "The compost bin sits behind the shed.\nTurn it weekly.");
        const auto lengthy = suggest("Watering", steps.join('\n'));
        const auto swap = suggest("Tomatoes", "Peppers took the south window; tomatoes moved to the greenhouse.", old->id);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        root->resize(1200, 1400);
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // The user's own note is decided by itself. What it would replace is in view without a click.
        const auto open = [&](const QString &id) {
            for (const auto &v : root->property("groups").toList())
                for (const auto &item : v.toMap()["items"].toList())
                    if (item.toMap()["id"].toString() == id)
                        QMetaObject::invokeMethod(root, "chooseGroup", Q_ARG(QVariant, v));
        };
        QTRY_VERIFY(!root->property("groups").toList().isEmpty());
        open(swap);
        QTRY_VERIFY(find("before-" + swap));
        QVERIFY(find("before-" + swap)->property("text").toString().contains("Tomatoes ripen under the south window."));
        QVERIFY(find("full-" + swap) && !find("details-" + swap));
        open(brief);
        QTRY_VERIFY(find("full-" + brief));
        QVERIFY(find("full-" + brief)->property("text").toString().endsWith("Turn it weekly."));
        QVERIFY(!find("details-" + brief) && !find("preview-" + brief) && !find("before-" + brief));
        open(lengthy);
        QTRY_VERIFY(find("preview-" + lengthy));
        auto more = find("details-" + lengthy);
        QVERIFY(more && !find("full-" + lengthy));
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        if (!shots.isEmpty())
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("folds.png")));
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, more->mapToScene(more->boundingRect().center()).toPoint());
        QTRY_VERIFY(find("full-" + lengthy));
        QVERIFY(!find("preview-" + lengthy));
    }
    void foldsReplacedTextOverSixLines()
    {
        for (int lines : {5, 6, 7}) {
            TestStore f;
            Window w;
            QVERIFY(w.open());
            QStringList text;
            for (int i = 0; i < lines; ++i)
                text << QString("Row %1 has beans.").arg(QChar('a' + i));
            auto old = f.store->create(draft(text.join('\n'), "project/garden"), theUser());
            VERIFY_OK(old);
            auto r = addRequest("Every row has peas now.", "project/garden");
            r.action = ProposalAction::Supersede;
            r.targetId = old->id;
            auto p = f.store->propose(r, Actor::forAgent("claude", "garden"));
            VERIFY_OK(p);
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("brain", &w);
            engine.load(QUrl("qrc:/Main.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
            QVERIFY(root && QTest::qWaitForWindowExposed(root));
            QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
            const auto shown = [&](const QString &name) { auto i = visualItem(root, name); return i && i->isVisible() ? i : nullptr; };
            QTRY_VERIFY(shown("before-" + p->id));
            QTest::qWait(50);
            QCOMPARE(!!shown("details-" + p->id), lines > 6);
            QCOMPARE(shown("before-" + p->id)->property("truncated").toBool(), lines > 6);
        }
    }
    void changesToYourNoteOfferTheReviewPrompt()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto note = f.store->create(draft("Feature work updates the README in the same pull request.", "project/garden"), theUser());
        VERIFY_OK(note);
        auto r = addRequest("The release updates it, because main is public right away.", "project/garden");
        r.action = ProposalAction::Supersede;
        r.targetId = note->id;
        r.targetRev = note->rev;
        auto p = f.store->propose(r, Actor::forAgent("claude", "garden"));
        VERIFY_OK(p);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        root->resize(1000, 650);
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "needs");
        QTRY_VERIFY(find("copyReviewPrompt") && find("changeFooter"));
        QTest::qWait(100);
        QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, find("copyReviewPrompt")->mapToScene(find("copyReviewPrompt")->boundingRect().center()).toPoint());
        QVERIFY(QGuiApplication::clipboard()->text().contains("edit, replace or archive that note"));
        const QStringList choices{"accept-" + p->id, "dismiss-" + p->id};
        const auto places = [&] {
            QList<QRectF> rects;
            for (const auto &name : choices)
                rects << find(name)->mapRectToScene(find(name)->boundingRect());
            return rects;
        };
        const auto before = places();
        QVERIFY(!find("changeAdvice"));
        const auto check = similarCheck(p->id, **changedNote(f.db, *p));
        const struct { QString choice, why, text; int button; } answers[] = {
            {"dismiss", "The release script reads it.", "Codex recommends leaving the saved note as it is.", 1},
            {"replace", QString("The README is public on main. ").repeated(10).trimmed(), "Codex recommends replacing the saved note.", 0}};
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        for (const auto &a : answers) {
            VERIFY_OK(adviseSimilar(f.db, check, a.choice, a.why, "codex"));
            QTRY_VERIFY_WITH_TIMEOUT(find("changeAdviceWhy") && find("changeAdviceWhy")->property("text").toString() == a.why, 6000);
            QCOMPARE(find("changeAdvice")->property("text").toString(), a.text);
            for (int i = 0; i < choices.size(); ++i)
                QCOMPARE(find(choices[i])->property("primary").toBool(), i == a.button);
            QTest::qWait(150);
            QCOMPARE(places(), before);
            if (!shots.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(shots).filePath("change-" + a.choice + ".png")));
        }
        // It only advises, and an ordinary new suggestion has no such button.
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
        VERIFY_OK(f.store->reject(p->id, theUser(), {}));
        VERIFY_OK(f.store->propose(addRequest("The rain barrel collects water from the greenhouse roof.", "project/garden"), Actor::forAgent("claude", "garden")));
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant("")), Q_ARG(QVariant, QVariant(false))));
        QTRY_COMPARE(root->property("session").toMap()["section"].toString(), "ready");
        QTest::qWait(100);
        QVERIFY(!find("copyReviewPrompt") && !find("changeFooter"));
    }
    void similarAdviceNeverMovesAChoice()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        QStringList beds;
        for (int i = 0; i < 20; ++i)
            beds << QString("The %1 bed grows leafy greens.").arg(QChar('a' + i));
        const QString plan = "The vegetable garden layout. " + beds.join(' ');
        auto old = f.store->create(draft(plan, "project/garden"), theUser());
        VERIFY_OK(old);
        auto p = f.store->propose(addRequest(plan + " The shed key hangs by the door.", "project/garden"), Actor::forAgent("claude", "garden"));
        VERIFY_OK(p);
        QVERIFY(p->flags.contains(flags::similarTo(old->id)));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain", &w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        root->resize(1100, 650);
        auto find = [root](const QString &name) {
            auto item = visualItem(root, name);
            return item && item->isVisible() ? item : nullptr;
        };
        const auto click = [&](const QString &name) {
            QTRY_VERIFY(find(name));
            QTest::mouseClick(root, Qt::LeftButton, Qt::NoModifier, find(name)->mapToScene(find(name)->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("similarCard"));
        click("copyReviewPrompt");
        const auto prompt = QGuiApplication::clipboard()->text();
        QVERIFY(prompt.contains("\"proposed\"") && prompt.contains("\"target_id\"") && !prompt.contains("inbox show") && prompt.contains("do not accept or reject any suggestion"));
        // Opened to the full text and scrolled down: an answer must not fold the notes or lose the place.
        click("similarExpand");
        QTRY_VERIFY(!find("similarMine")->property("truncated").toBool());
        auto list = find("reviewList");
        QTest::qWait(150);
        const double bottom = list->property("contentHeight").toDouble() - list->height();
        QVERIFY(bottom > 20);
        list->setProperty("contentY", list->property("originY").toDouble() + bottom);
        QTest::qWait(100);
        const QStringList choices{"similarReplace", "similarDismiss", "similarBoth"};
        const auto places = [&] {
            QList<QRectF> rects;
            for (const auto &name : choices)
                rects << find(name)->mapRectToScene(find(name)->boundingRect());
            return rects;
        };
        const auto highlighted = [&] {
            QStringList names;
            for (const auto &name : choices)
                if (find(name)->property("primary").toBool())
                    names << name;
            return names;
        };
        const auto before = places();
        QVERIFY(!find("similarAdvice") && highlighted().isEmpty());
        const auto check = similarCheck(p->id, similarNotes(f.db, *p)->first());
        const struct { QString choice, agent, why, text, button; } answers[] = {
            {"replace", "claude", QString("The new one has the key. ").repeated(12).trimmed(), "Claude recommends keeping only the new suggestion.", "similarReplace"},
            {"dismiss", "codex", "The key moved.", "Codex recommends keeping only the saved note.", "similarDismiss"},
            {"both", "helper", "They cover two sheds.", "An agent recommends keeping both.", "similarBoth"}};
        const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS");
        for (const auto &a : answers) {
            VERIFY_OK(adviseSimilar(f.db, check, a.choice, a.why, a.agent));
            QTRY_VERIFY_WITH_TIMEOUT(find("similarAdviceWhy") && find("similarAdviceWhy")->property("text").toString() == a.why, 6000);
            QCOMPARE(find("similarAdvice")->property("text").toString(), a.text);
            QCOMPARE(highlighted(), QStringList{a.button});
            QTest::qWait(150);
            QCOMPARE(places(), before);
            QVERIFY(!find("similarMine")->property("truncated").toBool());
            if (!shots.isEmpty())
                QVERIFY(root->grabWindow().save(QDir(shots).filePath("similar-" + a.choice + ".png")));
        }
        // Rebuilding the cards, as a pick for another finding does, keeps the text open and the place.
        QVERIFY(QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(p->id)), Q_ARG(QVariant, QVariant(true))));
        QTest::qWait(150);
        QCOMPARE(places(), before);
        QVERIFY(!find("similarMine")->property("truncated").toBool());
        // Another window edits the note: the pick goes, the new text shows, and a new pick appears.
        MemoryFields edit;
        edit.body = plan + " The gate squeaks.";
        VERIFY_OK(f.store->update(old->id, 1, edit, theUser()));
        QTRY_VERIFY_WITH_TIMEOUT(find("similarTheirs") && find("similarTheirs")->property("text").toString().endsWith("The gate squeaks."), 6000);
        QVERIFY(!find("similarAdvice") && highlighted().isEmpty());
        VERIFY_OK(adviseSimilar(f.db, similarCheck(p->id, similarNotes(f.db, *p)->first()), "dismiss", "It has the gate.", "codex"));
        QTRY_VERIFY_WITH_TIMEOUT(find("similarAdviceWhy") && find("similarAdviceWhy")->property("text").toString() == "It has the gate.", 6000);
        QCOMPARE(highlighted(), QStringList{"similarDismiss"});
        // The note is a little longer now; the owner still reads the same part of the card.
        QCOMPARE(list->property("contentY").toDouble(), bottom);
        // A resize in the same moment as an edit elsewhere keeps the place too.
        const auto edited = [&](const QString &body) {
            MemoryFields next;
            next.body = body;
            return f.store->update(old->id, f.store->get(old->id)->rev, next, theUser()).outcome();
        };
        const auto reload = [&] { return QMetaObject::invokeMethod(root, "refresh", Q_ARG(QVariant, QVariant(p->id)), Q_ARG(QVariant, QVariant(true))); };
        for (int width : {1000, 1100}) {
            VERIFY_OK(edited(plan + QString(" The gate squeaks at %1.").arg(QChar(width == 1000 ? 'a' : 'b'))));
            root->resize(width, 650);
            QVERIFY(reload());
            QTest::qWait(150);
            QVERIFY2(list->property("contentY").toDouble() >= bottom - 40, qPrintable(QString::number(list->property("contentY").toDouble())));
        }
        // Someone who scrolls before the next frame stays where they went.
        VERIFY_OK(edited(plan + " The gate is quiet."));
        QVERIFY(reload());
        list->setProperty("contentY", 10);
        QTest::qWait(150);
        QCOMPARE(list->property("contentY").toDouble(), 10.);
        list->setProperty("contentY", list->property("contentHeight").toDouble() - list->height());
        QCOMPARE(f.store->proposal(p->id)->status, ProposalStatus::Pending);
        click("similarBoth");
        QTRY_COMPARE(f.store->proposal(p->id)->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Active);
    }
    void similarCard()
    {
        TestStore f;
        Window w;
        QVERIFY(w.open());
        auto old = f.store->create(draft("The herb garden beside the kitchen door grows basil, thyme and rosemary.", "project/garden"), theUser());
        VERIFY_OK(old);
        auto request = addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.", "project/garden");
        request.fields.title = "Herbs by the kitchen";
        auto q = f.store->propose(request, Actor::forAgent("claude", "garden"));
        VERIFY_OK(q);
        QVERIFY(!q->flags.isEmpty());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("brain",&w);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto root=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(root && QTest::qWaitForWindowExposed(root));
        auto find=[root](QString name)->QQuickItem*{
            QList<QQuickItem*> tree{root->contentItem()};
            while(!tree.isEmpty()){
                auto item=tree.takeLast();
                if(item->objectName()==name && item->isVisible())return item;
                tree.append(item->childItems());
            }
            return nullptr;
        };
        auto click=[&](QString name){
            QTRY_VERIFY(find(name));
            auto item=find(name);
            QTest::mouseClick(root,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        };
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        // The suggestion and the saved note it resembles sit side by side, each labelled, with the
        // choice under both. Save and Dismiss would repeat Keep both and Discard new, so they hide.
        QTRY_VERIFY(find("similarCard"));
        // Both notes show as plain text; short ones need no expanding.
        QCOMPARE(find("similarMine")->property("text").toString(), "The herb garden beside the kitchen door grows basil, thyme, rosemary and mint.");
        QCOMPARE(find("similarTheirs")->property("text").toString(), "The herb garden beside the kitchen door grows basil, thyme and rosemary.");
        QCOMPARE(find("similarMine")->property("textFormat").toInt(), int(Qt::PlainText));
        QTRY_VERIFY(!find("similarMine")->property("truncated").toBool());
        QTRY_VERIFY(!find("similarExpand"));
        auto mine = find("similarMinePanel"), theirs = find("similarTheirsPanel");
        QVERIFY(mine && theirs);
        QVERIFY(mine->mapToScene({0, 0}).x() < theirs->mapToScene({0, 0}).x());
        QVERIFY(!find("dismiss-" + q->id) && !find("preview-" + q->id));
        QVERIFY(find("similarReplace") && find("similarBoth") && find("similarDismiss"));
        // Nothing left to unfold, so no toggle.
        QVERIFY(!find("details-" + q->id));
        // Each side's "Keep only this" sits inside that side's panel; Keep both sits below both.
        const auto inside = [&](QQuickItem *button, QQuickItem *panel) {
            const auto c = button->mapToScene(button->boundingRect().center());
            return panel->mapRectToScene(panel->boundingRect()).contains(c);
        };
        QVERIFY(inside(find("similarReplace"), mine) && !inside(find("similarReplace"), theirs));
        QVERIFY(inside(find("similarDismiss"), theirs) && !inside(find("similarDismiss"), mine));
        QCOMPARE(find("similarReplace")->property("text").toString(), "Keep only this");
        QVERIFY(find("similarBoth")->mapToScene({0, 0}).y() > mine->mapRectToScene(mine->boundingRect()).bottom());
        QVERIFY(inside(find("similarEdit"), mine));
        // Only one side has Edit. Both labels still sit level, and the cards end where the line above them ends.
        const auto box = [&](const QString &name) { return find(name)->mapRectToScene(find(name)->boundingRect()); };
        QTRY_COMPARE(box("similarMineLabel").center().y(), box("similarTheirsLabel").center().y());
        QCOMPARE(box("similarTheirsPanel").right(), box("sessionRule").right());
        if (const auto shots = qEnvironmentVariable("BRAIN_SETTINGS_SHOTS"); !shots.isEmpty())
            QVERIFY(root->grabWindow().save(QDir(shots).filePath("similarCard.png")));
        click("similarReplace");
        QTRY_COMPARE(f.store->proposal(q->id)->status, ProposalStatus::Accepted);
        QCOMPARE(f.store->get(old->id)->status, MemoryStatus::Archived);
        QTRY_VERIFY(find("toastMessage"));
        QCOMPARE(find("toastMessage")->property("text").toString(), "Kept the new note. The saved one moved to Archive.");

        // Discard new drops the suggestion and leaves the saved note alone.
        auto again = addRequest("The herb garden beside the kitchen door grows basil, thyme, rosemary, mint and sage.", "project/garden");
        auto r = f.store->propose(again, Actor::forAgent("claude", "garden"));
        VERIFY_OK(r);
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        click("similarDismiss");
        QTRY_COMPARE(f.store->proposal(r->id)->status, ProposalStatus::Rejected);
        QCOMPARE(f.store->get(*f.store->proposal(q->id)->resultMemoryId)->status, MemoryStatus::Active);

        // Long notes open at their first lines, and expand together.
        QStringList beds;
        // No numbers: numbered sentences read as one claim with competing values.
        for (int i = 0; i < 40; ++i)
            beds << QString("The %1%2 bed grows greens.").arg(QChar('a' + i / 26)).arg(QChar('a' + i % 26));
        const QString longText = "The vegetable garden layout. " + beds.join(' ');
        auto big = f.store->create(draft(longText, "project/garden"), theUser());
        VERIFY_OK(big);
        auto changedText = QString(longText).replace("The au bed grows greens.", "The au bed grows greens. The shed key hangs by the door.");
        auto s = f.store->propose(addRequest(changedText, "project/garden"), Actor::forAgent("claude", "garden"));
        VERIFY_OK(s);
        QVERIFY(s->flags.contains(flags::similarTo(big->id)));
        QVERIFY(QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(1))));
        QTRY_VERIFY(find("similarExpand"));
        QCOMPARE(find("similarExpand")->property("text").toString(), "Show full notes");
        auto mineBody = find("similarMine"), theirsBody = find("similarTheirs");
        QVERIFY(mineBody->property("truncated").toBool() && theirsBody->property("truncated").toBool());
        QTRY_COMPARE(mineBody->property("lineCount").toInt(), 8);
        const auto shortHeight = mineBody->height();
        click("similarExpand");
        QTRY_VERIFY(!mineBody->property("truncated").toBool());
        QVERIFY(!theirsBody->property("truncated").toBool());
        QVERIFY(mineBody->height() > shortHeight);
        QCOMPARE(find("similarExpand")->property("text").toString(), "Show less");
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

#include "window.h"

int main(int argc, char **argv)
{
    // Headless: no window or Dock icon, just the app's identity for the notification service.
    if (argc == 2 && qstrcmp(argv[1], "--post-notifications") == 0) {
        QCoreApplication core(argc, argv);
        core.setApplicationName("Brain");
        return postNotificationsFromInput();
    }
    // Headless too, but reading HTML needs fonts, and those need a GUI application.
    if (argc == 2 && qstrcmp(argv[1], "--attach-files") == 0) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication reader(argc, argv);
        reader.setApplicationName("Brain");
        return attachFilesFromInput();
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName("Brain");
    Window window;
    auto opened = window.open();
    if (!opened) {
        qCritical() << opened.message();
        return 1;
    }
    // Before the event loop starts, so a click that launched Brain still arrives.
    receiveNotificationClicks(&window, [&window](QString id) { emit window.openSuggestion(id); });
    desktop::receiveReopen([&window] { emit window.reopened(); });
    if (window.notifications()["enabled"].toBool())
        requestNotificationPermission();
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("brain", &window);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 2;
    if (app.arguments().contains("--smoke") && qEnvironmentVariableIsSet("BRAIN_DATA_DIR")) {
        auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (qEnvironmentVariableIsSet("BRAIN_CAPTURE_DARK"))
            root->setProperty("dark", qEnvironmentVariableIntValue("BRAIN_CAPTURE_DARK") != 0);
        if (qEnvironmentVariableIsSet("BRAIN_CAPTURE_MIN"))
            root->resize(root->minimumSize());
        const int page = qEnvironmentVariableIntValue("BRAIN_CAPTURE_PAGE");
        if (page >= 0 && page <= 3)
            QMetaObject::invokeMethod(root, "navigate", Q_ARG(QVariant, QVariant(page)));
        if (page == 3)
            root->setProperty("settingsTab", qEnvironmentVariableIsSet("BRAIN_CAPTURE_TAB")
                ? qBound(0, qEnvironmentVariableIntValue("BRAIN_CAPTURE_TAB"), 5) : 5);
        QTimer::singleShot(650, &app, [root] {
            auto path = qEnvironmentVariable("BRAIN_CAPTURE");
            QCoreApplication::exit(path.isEmpty() || root->grabWindow().save(path) ? 0 : 3);
        });
    }
    return app.exec();
}

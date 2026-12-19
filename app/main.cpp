#include "window.h"

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    app.setApplicationName("Brain");
    Window window;
    auto opened = window.open();
    if (!opened) {
        qCritical() << opened.message();
        return 1;
    }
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

#include "macinstall.h"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    const auto destination = QDir::home().filePath("Applications/Brain.app");
    if (args.size() == 2 && args[1] == "--refresh-icon")
        return macinstall::refreshIcon(destination) ? 0 : 1;
    if (args.size() != 3 || args[1] != "--install")
        return 2;
    if (!macinstall::install(args[2], destination, macinstall::refreshIcon))
        return 1;
    qInfo().noquote() << "Installed and verified" << destination;
    return 0;
}

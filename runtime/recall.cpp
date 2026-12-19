#include "recall.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <brain/ids.h>
#include <brain/paths.h>
#include <brain/provider.h>

namespace brain
{
namespace
{
QString endpoint()
{
    auto paths = Paths::fromEnvironment();
    auto key = QCryptographicHash::hash(paths.databasePath().toUtf8(), QCryptographicHash::Sha256).toHex();
#ifdef Q_OS_WIN
    return "brain-recall-" + key.left(24);
#else
    return paths.cacheDir() + "/live-" + key.left(12);
#endif
}
}

void publishRecall(const QString &agent, const QStringList &ids, bool automatic)
{
    if (ids.isEmpty())
        return;
    QLocalSocket socket;
    socket.connectToServer(endpoint(), QIODevice::WriteOnly);
    if (!socket.waitForConnected(4))
        return;
    const QJsonArray event{providerFor(agent) ? agent : QString("cli"), QJsonArray::fromStringList(ids), automatic};
    socket.write(QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n');
    if (socket.bytesToWrite())
        socket.waitForBytesWritten(4);
}

void listenForRecall(QObject *owner, std::function<void(QString, QStringList, bool)> receive)
{
    if (!Paths::fromEnvironment().ensureCacheDir())
        return;
    auto server = new QLocalServer(owner);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    const auto name = endpoint();
    if (!server->listen(name)) {
        // Never unlink a live window's socket.
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(20) || probe.error() != QLocalSocket::ConnectionRefusedError)
            return;
        QLocalServer::removeServer(name);
        if (!server->listen(name))
            return;
    }
    QObject::connect(server, &QLocalServer::newConnection, owner, [server, receive] {
        while (auto socket = server->nextPendingConnection()) {
            socket->setReadBufferSize(4096);
            QTimer::singleShot(1500, socket, &QObject::deleteLater);
            const auto read = [socket, receive] {
                if (!socket->canReadLine())
                    return;
                const auto event = QJsonDocument::fromJson(socket->readLine(4096)).array();
                socket->deleteLater();
                if (event.size() != 2 && event.size() != 3)
                    return;
                QStringList hits;
                for (const auto &v : event.at(1).toArray())
                    if (ids::isMemoryId(v.toString()))
                        hits << v.toString();
                const auto agent = event.at(0).toString();
                if (!hits.isEmpty() && (agent == "cli" || providerFor(agent)))
                    receive(agent, hits, event.size() == 3 && event.at(2).toBool() && providerFor(agent));
            };
            QObject::connect(socket, &QLocalSocket::readyRead, socket, read);
            read();
        }
    });
}
}

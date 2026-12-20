#include "notifier.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <brain/notifications.h>

namespace brain
{
namespace
{
enum class Sink { None, Log, System };

Sink sink()
{
    // Tests capture notifications instead of showing them.
    if (qEnvironmentVariableIsSet("BRAIN_NOTIFY_LOG"))
        return Sink::Log;
    // A click opens the app on the default data folder, which would show other suggestions.
    if (qEnvironmentVariableIsSet("BRAIN_DATA_DIR"))
        return Sink::None;
    return detail::appExecutable().isEmpty() ? Sink::None : Sink::System;
}

QJsonObject toJson(const Announcement &a)
{
    return {{"key", a.key}, {"ids", QJsonArray::fromStringList(a.proposalIds)}, {"title", a.title}, {"body", a.body}};
}

QByteArray encode(const QList<Announcement> &items)
{
    QJsonArray rows;
    for (const auto &a : items)
        rows.append(toJson(a));
    return QJsonDocument(rows).toJson(QJsonDocument::Compact);
}

QList<Announcement> decode(const QByteArray &bytes)
{
    QList<Announcement> items;
    for (const auto &row : QJsonDocument::fromJson(bytes).array()) {
        const auto o = row.toObject();
        Announcement a{o["key"].toString(), o["ids"].toVariant().toStringList(), o["title"].toString(),
                       o["body"].toString()};
        if (!a.title.isEmpty())
            items << a;
    }
    return items;
}

void deliver(const QList<Announcement> &items)
{
    if (sink() == Sink::Log) {
        QFile log(qEnvironmentVariable("BRAIN_NOTIFY_LOG"));
        if (log.open(QIODevice::Append))
            for (const auto &a : items) {
                auto row = toJson(a);
                row["via"] = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
                log.write(QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n');
            }
    } else if (sink() == Sink::System)
        detail::postNotifications(items);
}

bool isApp(const QString &app) { return QFileInfo(app) == QFileInfo(QCoreApplication::applicationFilePath()); }
} // namespace

void announceSuggestions(Database &db)
{
    if (sink() == Sink::None)
        return;
    const auto items = Notifications(db).collect();
    if (!items || items->isEmpty())
        return;
    // The notification service accepts only the app's own executable, not the tools beside it.
    const auto app = detail::appExecutable();
    if (app.isEmpty() || isApp(app)) {
        deliver(*items);
        return;
    }
    QProcess poster;
    poster.start(app, {"--post-notifications"});
    if (!poster.waitForStarted(3000))
        return;
    // Over stdin: titles can carry memory text, which shouldn't show in the process list.
    poster.write(encode(*items));
    poster.closeWriteChannel();
    if (!poster.waitForFinished(8000))
        poster.kill();
}

int postNotificationsFromInput()
{
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly))
        return 1;
    const auto items = decode(input.readAll());
    if (!items.isEmpty())
        deliver(items);
    return 0;
}

void receiveNotificationClicks(QObject *owner, std::function<void(QString)> open)
{
    if (sink() == Sink::System)
        detail::listenForClicks(owner, std::move(open));
}

void requestNotificationPermission()
{
    if (sink() == Sink::System)
        detail::requestPermission();
}

#ifndef Q_OS_MACOS
namespace detail
{
QString appExecutable() { return {}; }
void postNotifications(const QList<Announcement> &) {}
void listenForClicks(QObject *, std::function<void(QString)>) {}
void requestPermission() {}
} // namespace detail
#endif
} // namespace brain

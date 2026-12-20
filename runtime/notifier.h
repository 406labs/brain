#pragma once
#include <QString>
#include <functional>

class QObject;
namespace brain
{
class Database;
struct Announcement;

// Posts a desktop notification for each group of suggestions that reached the inbox since the
// last call. Best effort and quick. A process that cannot post, such as a copy outside the app
// bundle or one using a custom data folder, leaves the suggestions for one that can.
void announceSuggestions(Database &db);
// `Brain --post-notifications`: posts the announcements another bundled tool wrote to stdin.
int postNotificationsFromInput();

// Window side. A click on a notification calls `open` with the first suggestion's id on the
// owner's thread. Dismissing one calls nothing.
void receiveNotificationClicks(QObject *owner, std::function<void(QString)> open);
// Asks once for permission to show banners.
void requestNotificationPermission();

namespace detail
{
// Platform side, implemented per OS. The app bundle's main executable, or empty outside a bundle.
QString appExecutable();
void postNotifications(const QList<Announcement> &items);
void listenForClicks(QObject *owner, std::function<void(QString)> open);
void requestPermission();
} // namespace detail
} // namespace brain

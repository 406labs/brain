#pragma once
#include <QStringList>
#include <functional>

class QObject;
namespace brain
{
// Best effort, local to the profile. No persistent access log.
void publishRecall(const QString &agent, const QStringList &ids, bool automatic = false);
void listenForRecall(QObject *owner, std::function<void(QString, QStringList, bool)> receive);
}

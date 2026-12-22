#pragma once
#include <QJsonArray>
#include <QSet>
#include <brain/store.h>

namespace brain
{
QString importProjectName(QString folder, const QString &homePath = {});
QString memoryProject(const QString &area, const QString &source, const QString &ref,
                      QHash<QString, QString> &folders);
QString projectForTask(const QString &name, const QSet<QString> &projects);
// Names of the single-level project areas that hold active memories, such as "player".
Result<QSet<QString>> knownProjects(Database &db);
// The one known project a heading names, or empty when it names none or several.
QString projectFromContent(const QString &heading, const QSet<QString> &projects);

// Pairs contain private text for the owner's window. Only counts go to the CLI.
struct Reconciliation {
    QJsonArray pairs;
    QSet<QString> held;
    QJsonObject counts;
    // Owner-only diagnostics. No note text or titles in the CLI summary.
    QJsonObject hints;
};
Result<QByteArray> maintenanceKey(Database &db, const Clock &clock = SystemClock::instance());
Result<Reconciliation> reconcile(Database &db, const QString &focus = {},
                                 const MemoryFields *edited = nullptr,
                                 const Clock &clock = SystemClock::instance());
Result<QJsonObject> reconcileLibrary(Database &db, bool dry);
// Only saved, unedited Normal notes with an explicit expiry or an identical survivor.
Result<int> maintainLibrary(Database &db, const Clock &clock = SystemClock::instance());
// choice is "both" or the id of the side to remove. "both" also saves each pending side; their
// new memory ids go to saved. Pairs are advice: they never stop a suggestion from being saved.
Outcome resolvePair(Database &db, const QString &key, const QString &choice, QStringList *saved = nullptr);
Result<bool> duplicateBody(Database &db, const Proposal &incoming);
} // namespace brain

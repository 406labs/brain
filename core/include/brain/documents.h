#pragma once
#include <brain/store.h>
#include <QMap>

namespace brain {
struct Document {
    qint64 id = 0;
    QString name, digest, text; // name may include the dropped folder's relative path
    QByteArray bytes;
    qint64 size = 0;
    bool searchable = false, partial = false;
};

struct DocumentHit {
    QString memoryId, name, snippet;
    qint64 fileId;
};

// Folders exist only as the path in a document's name, such as "Records/2026/Receipt.pdf".
// These take the names of one memory's documents.
namespace folders {
QStringList all(const QStringList &names); // every folder and its parents, sorted
// The one top folder shared by all files that have a folder, or empty.
QString top(const QStringList &names);
// Finds the folder the user means: a full path, or the end of one when that is unambiguous.
// `create` allows a new folder, which goes inside the shared top folder. Empty or "/" is no folder.
Result<QString> resolve(const QStringList &names, const QString &wanted, bool create);
} // namespace folders

struct CollectionInfo {
    int count = 0;
    QString root;
};

// Desktop only. Existing files are represented by metadata until explicitly read.
class Documents {
    Database &db;
public:
    explicit Documents(Database &database) : db(database) {}
    Result<bool> hasFiles(const QString &memoryId);
    Result<QList<Document>> list(const QString &memoryId);
    Result<QByteArray> bytes(const QString &memoryId, qint64 id);
    Result<QString> text(const QString &memoryId, qint64 id);
    Result<QList<DocumentHit>> search(const QString &query);
    Result<QMap<QString, CollectionInfo>> collections();
    Result<QMap<qint64, QList<qint64>>> related(const QString &memoryId);
    Result<Memory> save(const QString &memoryId, int rev, MemoryFields fields,
                        const QMap<qint64, QString> &original, const QList<Document> &files);
    // `folder` comes from folders::resolve. The note and its privacy stay as they are.
    Outcome move(const QString &memoryId, const QList<qint64> &ids, const QString &folder);
};
} // namespace brain

#include <brain/documents.h>
#include "internal_p.h"
#include "searchterms_p.h"
#include <QSet>
#include <algorithm>
#include <cmath>

namespace brain {
Result<bool> Documents::hasFiles(const QString &memoryId)
{
    auto q = db.prepare("SELECT EXISTS(SELECT 1 FROM documents WHERE memory_id=?)");
    if (!q.bind(1, memoryId).next())
        return q.outcome();
    return q.intValue(0) != 0;
}

Result<QList<Document>> Documents::list(const QString &memoryId)
{
    auto q = db.prepare("SELECT d.id,t.name,d.digest,length(d.bytes),length(t.content)>0,d.partial "
                        "FROM documents d JOIN document_text t ON t.rowid=d.id WHERE memory_id=? ORDER BY d.id");
    q.bind(1, memoryId);
    QList<Document> rows;
    while (q.next()) {
        Document file;
        file.id = q.int64Value(0);
        file.name = q.text(1);
        file.digest = q.text(2);
        file.size = q.int64Value(3);
        file.searchable = q.intValue(4);
        file.partial = q.intValue(5);
        rows << file;
    }
    BRAIN_TRY(q.outcome());
    return rows;
}

Result<QByteArray> Documents::bytes(const QString &memoryId, qint64 id)
{
    auto q = db.prepare("SELECT bytes FROM documents WHERE memory_id=? AND id=?");
    if (q.bind(1, memoryId).bind(2, id).next())
        return q.blob(0);
    BRAIN_TRY(q.outcome());
    return Outcome::notFound("File no longer available.");
}

Result<QString> Documents::text(const QString &memoryId, qint64 id)
{
    auto q = db.prepare("SELECT t.content FROM documents d JOIN document_text t ON t.rowid=d.id "
                        "WHERE d.memory_id=? AND d.id=?");
    if (q.bind(1, memoryId).bind(2, id).next())
        return q.text(0);
    BRAIN_TRY(q.outcome());
    return Outcome::notFound("File no longer available.");
}

Result<QList<DocumentHit>> Documents::search(const QString &query)
{
    QStringList terms;
    for (const auto &token : detail::tokenize(query.left(2000))) {
        if (!detail::isStopword(token.folded))
            terms << "\"" + token.folded + "\"";
        if (terms.size() == 32)
            break;
    }
    QList<DocumentHit> hits;
    if (terms.isEmpty())
        return hits;
    auto q = db.prepare("SELECT m.id,document_text.name,snippet(document_text,-1,'','','…',18),d.id "
                        "FROM document_text JOIN documents d ON d.id=document_text.rowid "
                        "JOIN memories m ON m.id=d.memory_id WHERE document_text MATCH ?1 AND m.status='active' "
                        "AND (m.valid_from IS NULL OR m.valid_from<=?2) AND (m.valid_until IS NULL OR m.valid_until>=?2) "
                        "ORDER BY rank,d.id LIMIT 500");
    q.bind(1, terms.join(" AND ")).bind(2, formatTime(SystemClock::instance().now()));
    while (q.next())
        hits << DocumentHit{q.text(0), q.text(1), q.text(2), q.int64Value(3)};
    BRAIN_TRY(q.outcome());
    return hits;
}

Result<QMap<QString, CollectionInfo>> Documents::collections()
{
    // Single-file folder drops retain their folder path. Older flat batches
    // can be browsed too, without manufacturing a missing directory tree.
    auto q = db.prepare("WITH roots AS (SELECT d.memory_id,substr(t.name,1,max(0,instr(t.name,'/')-1)) AS folder "
                        "FROM documents d JOIN document_text t ON t.rowid=d.id) "
                        "SELECT memory_id,count(*),CASE WHEN min(folder)=max(folder) THEN min(folder) END "
                        "FROM roots GROUP BY memory_id HAVING count(*)>1 OR max(folder)<>''");
    QMap<QString, CollectionInfo> info;
    while (q.next())
        info.insert(q.text(0), {q.intValue(1), q.text(2)});
    BRAIN_TRY(q.outcome());
    return info;
}

Result<QMap<qint64, QList<qint64>>> Documents::related(const QString &memoryId)
{
    // Keep file contents out of memory embeddings. Bound the work to a small
    // sample of each file in the opened collection, including scanned pages.
    auto q = db.prepare("SELECT d.id,t.name,substr(t.content,1,4096) FROM documents d "
                        "JOIN document_text t ON t.rowid=d.id WHERE d.memory_id=? ORDER BY d.id");
    q.bind(1, memoryId);
    struct Entry {
        qint64 id;
        QString folder;
        QSet<QString> terms, title;
    };
    QList<Entry> files;
    QHash<QString, int> frequency;
    while (q.next()) {
        const auto name = q.text(1);
        const auto base = name.section('/', -1).section('.', 0, -2);
        Entry file{q.int64Value(0), name.section('/', 0, -2), {}, {}};
        for (const auto &term : detail::significantTerms(base))
            if (term.size() >= 3) file.title.insert(term);
        file.terms = file.title;
        for (const auto &term : detail::significantTerms(q.text(2)))
            if (term.size() >= 4) file.terms.insert(term);
        for (const auto &term : std::as_const(file.terms))
            ++frequency[term];
        files << file;
    }
    BRAIN_TRY(q.outcome());
    QMap<qint64, QList<qint64>> links;
    for (const auto &a : std::as_const(files)) {
        QList<QPair<double, qint64>> scores;
        for (const auto &b : std::as_const(files)) {
            if (a.id == b.id) continue;
            const bool sameFolder = !a.folder.isEmpty() && a.folder == b.folder;
            double overlap = 0;
            int shared = 0, named = 0;
            for (const auto &term : a.terms) {
                if (!b.terms.contains(term)) continue;
                const int count = frequency.value(term);
                if (count > 2 && count * 2 > files.size()) continue;
                ++shared;
                if (a.title.contains(term) || b.title.contains(term)) ++named;
                overlap += 1. / count;
            }
            if (!sameFolder && !named && shared < 2) continue;
            const double length = std::sqrt(double(qMax(1, a.terms.size() * b.terms.size())));
            scores.append({(sameFolder ? .1 : 0.) + named + overlap / length, b.id});
        }
        std::sort(scores.begin(), scores.end(), std::greater<>());
        for (const auto &score : scores.mid(0, 3))
            links[a.id] << score.second;
    }
    return links;
}

Result<Memory> Documents::save(const QString &memoryId, int rev, MemoryFields fields,
                               const QMap<qint64, QString> &original, const QList<Document> &files)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto existing = list(memoryId);
    if (!existing)
        return existing.outcome();
    QMap<qint64, QString> remove;
    for (const auto &file : *existing)
        remove.insert(file.id, file.name);
    // A file-only edit does not change the memory's text revision.
    if (remove != original)
        return Outcome::conflict("Files changed in another window. Reopen the memory before editing.");
    for (const auto &file : files) {
        if (file.id && !remove.remove(file.id))
            return Outcome::error("Unknown attachment.");
        if (!file.id && (file.name.isEmpty() || file.bytes.isEmpty() || file.digest.isEmpty()))
            return Outcome::error("Could not attach an empty file.");
    }
    if (!files.isEmpty() && !fields.sensitivity)
        fields.sensitivity = Sensitivity::Sealed;
    if (!files.isEmpty() && fields.body.value_or("").trimmed().isEmpty()) {
        QStringList names;
        for (const auto &file : files)
            names << file.name.section('/', -1);
        fields.body = names.join("\n");
    }
    Store store(db);
    auto saved = memoryId.isEmpty() ? store.create(fields, Actor::user())
                                    : store.update(memoryId, rev, fields, Actor::user());
    if (!saved)
        return saved.outcome();
    for (auto id : remove.keys()) {
        auto q = db.prepare("DELETE FROM documents WHERE id=? AND memory_id=?");
        if (!q.bind(1, id).bind(2, memoryId).run())
            return q.outcome();
    }
    for (const auto &file : files) {
        if (file.id) {
            // Re-dropping a parent folder can supply the path of a previously flat file.
            if (file.name != original.value(file.id)) {
                auto rename = db.prepare("UPDATE document_text SET name=? WHERE rowid=?");
                if (!rename.bind(1, file.name).bind(2, file.id).run())
                    return rename.outcome();
            }
            continue;
        }
        auto insert = db.prepare("INSERT INTO documents(memory_id,digest,bytes,partial) VALUES(?,?,?,?)");
        if (!insert.bind(1, saved->id).bind(2, file.digest).bindBlob(3, file.bytes).bind(4, int(file.partial)).run())
            return insert.outcome();
        auto index = db.prepare("INSERT INTO document_text(rowid,name,content) VALUES(last_insert_rowid(),?,?)");
        if (!index.bind(1, file.name).bind(2, file.text).run())
            return index.outcome();
    }
    BRAIN_TRY(tx.commit());
    return saved;
}
} // namespace brain

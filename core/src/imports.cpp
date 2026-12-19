#include "internal_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <brain/backup.h>
#include <brain/imports.h>
#include <brain/secretfilter.h>
#include <brain/store.h>

namespace brain
{
namespace
{
struct Item {
    MemoryFields fields;
    QString ref;
};
void markdown(QList<Item> &out, QString path, QString body, bool split)
{
    QString name, type;
    if (body.startsWith("---\n")) {
        auto end = body.indexOf("\n---\n", 3);
        if (end >= 0) {
            for (auto line : body.left(end).split('\n')) {
                auto value = line.section(':', 1).trimmed();
                if (line.startsWith("name:"))
                    name = value;
                if (line.startsWith("type:"))
                    type = value;
            }
            body = body.mid(end + 5);
        }
    }
    auto parts =
        split ? body.split(QRegularExpression("(?m)(?=^#{1,3} )"), Qt::SkipEmptyParts) : QStringList{body};
    for (auto part : parts) {
        part = part.trimmed();
        if (part.isEmpty())
            continue;
        MemoryFields f;
        f.body = part;
        f.area = "general";
        f.sensitivity = Sensitivity::Private;
        if (!name.isEmpty())
            f.title = name;
        if (type == "feedback" || type == "user")
            f.kind = Kind::Preference;
        if (type == "reference")
            f.kind = Kind::Reference;
        out.append({f, path});
    }
}
Result<QList<Item>> readItems(QString source, QString file)
{
    QList<Item> out;
    QStringList paths;
    if (source == "claude") {
        QDir projects(qEnvironmentVariable("CLAUDE_CONFIG_DIR", QDir::homePath() + "/.claude") + "/projects");
        for (auto project : projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            QDir memory(projects.filePath(project + "/memory"));
            if (QFileInfo(memory.path()).isSymLink())
                continue;
            for (auto name : memory.entryList({"*.md"}, QDir::Files | QDir::NoSymLinks))
                if (name.compare("MEMORY.md", Qt::CaseInsensitive) != 0 &&
                    name.compare("CLAUDE.md", Qt::CaseInsensitive) != 0)
                    paths << memory.filePath(name);
        }
    } else if (source == "codex") {
        QDir dir(qEnvironmentVariable("CODEX_HOME", QDir::homePath() + "/.codex") + "/memories");
        for (auto f : {"MEMORY.md", "memory_summary.md"})
            if (dir.exists(f))
                paths << dir.filePath(f);
    } else if (source == "file" && !file.isEmpty())
        paths << file;
    else
        return Outcome::error("Select claude, codex or file --file PATH");
    if (paths.isEmpty())
        return Outcome::error("No memory files found");
    for (const auto &path : paths) {
        QFile f(path);
        if (QFileInfo(path).isSymLink() || !QFileInfo(path).isFile() || !f.open(QIODevice::ReadOnly) ||
            f.size() > 16 * 1024 * 1024)
            return Outcome::error("Cannot read memory file");
        auto bytes = f.readAll();
        if (path.endsWith(".json")) {
            auto json = QJsonDocument::fromJson(bytes);
            if (!json.isArray())
                return Outcome::error("Expected a JSON array of memory fields");
            for (auto v : json.array()) {
                auto fields = MemoryFields::fromJson(v.toObject());
                if (!fields)
                    return fields.outcome();
                if (!fields.value().area)
                    fields.value().area = "general";
                if (!fields.value().sensitivity)
                    fields.value().sensitivity = Sensitivity::Private;
                out.append({*fields, path});
            }
        } else
            markdown(out, path, QString::fromUtf8(bytes).replace("\r\n", "\n"), source != "claude");
    }
    return out;
}
} // namespace
Result<QJsonObject> importNotes(Database &db, QString source, QString file, int limit, bool dry)
{
    auto items = readItems(source, file);
    if (!items)
        return items.outcome();
    if (!dry) {
        auto copy = Backup(db, Paths::fromEnvironment()).create();
        if (!copy)
            return copy.outcome();
    }
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto id = "b_" + QUuid::createUuid().toString(QUuid::Id128).left(12);
    int added = 0, duplicates = 0, rejected = 0, checked = 0;
    Store store(db);
    for (auto &item : *items) {
        if (limit && checked >= limit)
            break;
        ++checked;
        if (!SecretFilter::check(QDir::fromNativeSeparators(item.ref).replace('/',' ')).ok) {
            ++rejected;
            continue;
        }
        ProposalRequest p;
        p.fields = item.fields;
        p.importBatchId = id;
        auto bytes = QJsonDocument(item.fields.toJson()).toJson(QJsonDocument::Compact);
        p.sourceHash =
            QCryptographicHash::hash(item.ref.toUtf8() + '\0' + bytes, QCryptographicHash::Sha256).toHex();
        auto q = db.prepare("SELECT 1 FROM proposals p JOIN import_batches b ON b.id=p.import_batch_id WHERE "
                            "p.source_hash=? AND b.rolled_back_at IS NULL LIMIT 1");
        q.bind(1, p.sourceHash);
        if (q.next()) {
            ++duplicates;
            continue;
        }
        if (q.failed())
            return q.outcome();
        auto result = store.propose(p, Actor::forImport(item.ref, source));
        if (result)
            ++added;
        else if (result.rejectReason() == RejectReason::Duplicate)
            ++duplicates;
        else if (result.code() == ResultCode::Rejected)
            ++rejected;
        else
            return result.outcome();
    }
    if (!dry && added) {
        auto row = db.prepare("INSERT INTO import_batches(id,source,created_at,count) VALUES(?,?,?,?)");
        if (!row.bind(1, id)
                 .bind(2, source)
                 .bind(3, formatTime(QDateTime::currentDateTimeUtc()))
                 .bind(4, added)
                 .run())
            return row.outcome();
        BRAIN_TRY(tx.commit());
    } else
        tx.rollback();
    return QJsonObject{{"batch", dry || !added ? QString() : id},
                       {"dry_run", dry},
                       {"proposed", added},
                       {"duplicates", duplicates},
                       {"rejected", rejected},
                       {"checked", checked}};
}
Result<QJsonObject> undoImport(Database &db, QString id)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto q = db.prepare("UPDATE import_batches SET rolled_back_at=? WHERE id=? AND rolled_back_at IS NULL");
    if (!q.bind(1, formatTime(QDateTime::currentDateTimeUtc())).bind(2, id).run())
        return q.outcome();
    if (!db.changes())
        return Outcome::notFound("No active batch with that ID");
    Store store(db);
    ProposalFilter filter;
    filter.status.reset();
    auto list = store.proposals(filter);
    if (!list)
        return list.outcome();
    int removed = 0;
    for (auto &p : *list) {
        if (p.importBatchId != id)
            continue;
        if (p.status == ProposalStatus::Pending) {
            auto rejected = store.reject(p.id, Actor::user(), "Import rollback");
            if (!rejected)
                return rejected.outcome();
            ++removed;
        } else if (p.resultMemoryId) {
            auto m = store.get(*p.resultMemoryId);
            if (!m)
                return m.outcome();
            if (m->status == MemoryStatus::Archived)
                continue;
            if (m->rev != 1 || m->importBatchId != id)
                return Outcome::conflict("An imported memory changed. Nothing was rolled back.");
            auto archived = store.archive(m->id, 1, Actor::user(), "Import rollback");
            if (!archived)
                return archived.outcome();
            ++removed;
        }
    }
    BRAIN_TRY(tx.commit());
    return QJsonObject{{"rolled_back", id}, {"removed", removed}};
}
} // namespace brain

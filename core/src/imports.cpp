#include <brain/provider.h>
#include "internal_p.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <brain/area.h>
#include <brain/backup.h>
#include <brain/batches.h>
#include <brain/documents.h>
#include <brain/imports.h>
#include <brain/privacy.h>
#include <brain/reconcile.h>
#include <brain/review.h>
#include <brain/scopes.h>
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

// Codex writes machine-local paths into Markdown. Keep the project, timestamp
// and thread reference, without treating generated path segments as note text.
QString codexBody(QString body)
{
    static const QRegularExpression worktree(
        R"((\bcwd=/[^\s,;()]+/\.t3/worktrees/[\w.-]+/)[a-f0-9]{8}-[a-f0-9]{16}(?=[,;)]|$))");
    body.replace(worktree, QStringLiteral("\\1<worktree>"));

    // Some rollouts append a second UUID. Only the first may match thread_id.
    static const QRegularExpression session(
        QStringLiteral(R"(, rollout_path=/(?:Users|home)/[^/,\s]+/\.codex/sessions/\d{4}/\d{2}/\d{2}/)"
                       R"(rollout-\d{4}-\d{2}-\d{2}T\d{2}-\d{2}-\d{2}-(%1)(?:_%1)?\.jsonl, )"
                       R"((updated_at=[0-9T:.Z+ -]+), thread_id=\1(?=\)))")
            .arg(QStringLiteral("[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}")));
    body.replace(session, QStringLiteral(", \\2, thread_id: \\1"));
    return body;
}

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
    const auto spec = providerFor(source);
    if (spec && spec->format == ImportFormat::ProjectFiles) {
        QDir projects(spec->home() + "/projects");
        for (auto project : projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
            QDir memory(projects.filePath(project + "/memory"));
            if (QFileInfo(memory.path()).isSymLink())
                continue;
            for (auto name : memory.entryList({"*.md"}, QDir::Files | QDir::NoSymLinks))
                if (name.compare("MEMORY.md", Qt::CaseInsensitive) != 0 &&
                    name.compare("CLAUDE.md", Qt::CaseInsensitive) != 0)
                    paths << memory.filePath(name);
        }
    } else if (spec && spec->format == ImportFormat::TaskSections) {
        QDir dir(spec->home() + "/memories");
        for (auto f : {"MEMORY.md", "memory_summary.md"})
            if (dir.exists(f))
                paths << dir.filePath(f);
    } else if (source == "file" && !file.isEmpty())
        paths << file;
    else
        return Outcome::error("Select " + providerIds().join(", ") + " or file --file PATH");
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
            markdown(out, path, QString::fromUtf8(bytes).replace("\r\n", "\n"), !spec || spec->format == ImportFormat::TaskSections);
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
    QSet<QString> incoming;
    QJsonObject unusableAreas;
    QJsonObject privacy;
    QHash<QString, QString> folders;
    auto stored = knownProjects(db);
    if (!stored)
        return stored.outcome();
    auto known = stored.take();
    // Projects named by this batch's own folders count too, so a first import can place its
    // notes from scratch folders.
    for (const auto &item : *items) {
        const auto name = memoryProject("general", source, QDir::fromNativeSeparators(item.ref), folders);
        if (!name.isEmpty() && !name.contains('/') && area::isValid("project/" + name))
            known.insert(name);
    }
    Store store(db);
    for (auto &item : *items) {
        if (limit && checked >= limit)
            break;
        ++checked;
        if (!SecretFilter::check(QDir::fromNativeSeparators(item.ref).replace('/', ' ')).ok) {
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
        // Deduplication above uses the original source, even if display formatting changes.
        // One note per file is curated, so the local policy decides. Codex task sections are raw
        // session summaries and stay private until refinement turns them into notes.
        if (const auto spec = providerFor(source); spec && spec->format == ImportFormat::ProjectFiles)
            p.fields.sensitivity.reset();
        if (const auto spec = providerFor(source); spec && spec->format == ImportFormat::TaskSections && p.fields.body)
            p.fields.body = codexBody(*p.fields.body);
        // Preserve the source hash across upgrades. A project folder supplies
        // scope for new imports, never permission to inject them.
        auto project = memoryProject("general", source, QDir::fromNativeSeparators(item.ref), folders);
        // Without a project folder, a note whose name or heading names one known project goes there.
        if (project.isEmpty() && providerFor(source) && p.fields.area == QString("general"))
            project = projectFromContent(
                p.fields.title.value_or(p.fields.body.value_or("").section('\n', 0, 0).remove('#')), known);
        if (!project.isEmpty() && area::isValid("project/" + project) && SecretFilter::check(project))
            p.fields.area = "project/" + project;
        // Named in the report: a bare count would not say how to fix the file.
        if (const auto name = area::normalized(p.fields.area.value_or("general"));
            area::isValid(name) && !unusableAreas.contains(name)) {
            if (const auto usable = Scopes(db).checkArea(name); usable.isRejected())
                unusableAreas[name] = usable.message();
        }
        auto result = store.propose(p, Actor::forImport(item.ref, source));
        if (result) {
            const auto level = toText(result->fields.sensitivity.value_or(Sensitivity::Private));
            privacy[level] = privacy[level].toInt() + 1;
            incoming.insert(result->id);
            ++added;
        } else if (result.rejectReason() == RejectReason::Duplicate)
            ++duplicates;
        else if (result.code() == ResultCode::Rejected)
            ++rejected;
        else
            return result.outcome();
    }
    int review = 0;
    for (const auto &pid : std::as_const(incoming)) {
        auto row = store.proposal(pid);
        if (!row)
            return row.outcome();
        auto reasons = reviewReasons(db, *row);
        if (!reasons)
            return reasons.outcome();
        review += !reasons->isEmpty();
    }
    if (!dry && added) {
        auto row = db.prepare("INSERT INTO import_batches(id,source,created_at,count) VALUES(?,?,?,?)");
        if (!row.bind(1, id)
                 .bind(2, source)
                 .bind(3, formatTime(QDateTime::currentDateTimeUtc()))
                 .bind(4, added)
                 .run())
            return row.outcome();
        BRAIN_TRY(store.setSetting("privacy-policy/" + id, "1"));
        BRAIN_TRY(tx.commit());
    } else
        tx.rollback();
    QJsonObject report{{"batch", dry || !added ? QString() : id},
                       {"dry_run", dry},
                       {"privacy", privacy},
                       {"proposed", added},
                       {"needs_review", review},
                       {"duplicates", duplicates},
                       {"rejected", rejected},
                       {"checked", checked}};
    if (!unusableAreas.isEmpty())
        report["unusable_areas"] = unusableAreas;
    return report;
}
Result<QJsonObject> undoImport(Database &db, QString id)
{
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    auto replacement = store.setting("replacement/" + id);
    if (!replacement)
        return replacement.outcome();
    if (!replacement->isEmpty())
        return Outcome::conflict("Undo the replacement batch first.");
    auto q = db.prepare("UPDATE import_batches SET rolled_back_at=? WHERE id=? AND rolled_back_at IS NULL");
    if (!q.bind(1, formatTime(QDateTime::currentDateTimeUtc())).bind(2, id).run())
        return q.outcome();
    if (!db.changes())
        return Outcome::notFound("No active batch with that ID");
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
            const auto untouched = onlyPrivacyChanges(store, *m, p);
            if (!untouched)
                return untouched.outcome();
            // File-only edits leave the text revision unchanged.
            auto files = Documents(db).hasFiles(m->id);
            if (!files)
                return files.outcome();
            if (!*untouched || m->importBatchId != id || *files)
                return Outcome::conflict("An imported memory changed. Nothing was rolled back.");
            auto archived = store.archive(m->id, m->rev, Actor::user(), "Import rollback");
            if (!archived)
                return archived.outcome();
            // A conflict card's "Replace old" archived another note with this save: bring it back.
            auto link = conflictReplaced(store, p.id);
            if (!link)
                return link.outcome();
            if (!link->isEmpty()) {
                auto old = store.get(link->at(0));
                if (!old)
                    return old.outcome();
                if (old->status != MemoryStatus::Archived || old->rev != link->at(1).toInt())
                    return Outcome::conflict("A replaced note changed since. Nothing was rolled back.");
                auto restored = store.restore(old->id, Actor::user(), old->rev, "Import rollback");
                if (!restored)
                    return restored.outcome();
            }
            ++removed;
        }
    }
    auto parent = store.setting("parent/" + id);
    if (!parent)
        return parent.outcome();
    int restored = 0;
    if (!parent->isEmpty()) {
        auto restore = db.prepare("UPDATE proposals SET status='pending',decided_at=NULL,decided_reason=NULL "
                                  "WHERE import_batch_id=? AND status='rejected' AND decided_reason=?");
        if (!restore.bind(1, *parent).bind(2, "Replaced by " + id).run())
            return restore.outcome();
        restored = db.changes();
        auto expected = db.prepare("SELECT count FROM import_batches WHERE id=? AND rolled_back_at IS NULL");
        if (!expected.bind(1, *parent).next() || restored != expected.intValue(0))
            return Outcome::conflict("Original batch changed. Nothing was rolled back.");
        BRAIN_TRY(store.setSetting("replacement/" + *parent, ""));
    }
    BRAIN_TRY(store.setSetting("draft/" + id, ""));
    BRAIN_TRY(tx.commit());
    return QJsonObject{{"rolled_back", id}, {"removed", removed}, {"restored", restored}};
}
} // namespace brain

#include "internal_p.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <brain/area.h>
#include <brain/backup.h>
#include <brain/imports.h>
#include <brain/learning.h>
#include <brain/privacy.h>
#include <brain/secretfilter.h>
#include <brain/reconcile.h>

namespace brain
{
Result<QString> importProvider(Database &db, const QString &id)
{
    auto q = db.prepare("SELECT source FROM import_batches WHERE id=? AND rolled_back_at IS NULL");
    if (!q.bind(1, id).next())
        return q.failed() ? q.outcome() : Outcome::notFound("No active import with that ID.");
    const auto spec = providerFor(q.text(0));
    if (!spec || !spec->canRefine)
        return Outcome::error("This import source does not support refinement.");
    return spec->id;
}

namespace
{
struct Source {
    const Provider *spec;
    QStringList ids;
    QHash<int, QString> projects;
    QSet<int> privateSources;
    QJsonArray excerpts;
    QString digest;
};

QString clean(QString text)
{
    static const QRegularExpression paths(
        R"((?:https?://|/(?:Users|home|private|tmp|var)/)\S+|[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12})",
        QRegularExpression::CaseInsensitiveOption);
    return text.replace(paths, "[omitted]").trimmed();
}

Result<Source> sourceFor(Database &db, QString id, const Provider &owner)
{
    auto batch = db.prepare(
        "SELECT count FROM import_batches WHERE id=? AND source=? AND rolled_back_at IS NULL");
    if (!batch.bind(1, id).bind(2, owner.id).next())
        return batch.failed() ? batch.outcome() : Outcome::notFound("No active import for this provider with that ID.");
    int expected = batch.intValue(0);
    if (expected < 1 || expected > 250)
        return Outcome::error("Refine a batch of 1 to 250 sections.");
    ProposalFilter filter;
    filter.agent = owner.id;
    Store store(db);
    auto rows = store.proposals(filter);
    if (!rows)
        return rows.outcome();
    Source out;
    out.spec = &owner;
    QString group, task;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &p : *rows) {
        if (p.importBatchId != id)
            continue;
        if (p.origin != Origin::Import || !p.sourceHash || p.action != ProposalAction::Add)
            return Outcome::error("Only original provider file imports can be refined.");
        const auto sensitivity = classifyPrivacy(p.fields, false);
        if (p.fields.sensitivity == Sensitivity::Sealed || sensitivity == Sensitivity::Sealed)
            return Outcome::error("This batch contains sealed material. Nothing was sent.");
        out.ids << p.id;
        if (sensitivity == Sensitivity::Private ||
            store.defaultSensitivity(p.effectiveArea) == Sensitivity::Private)
            out.privateSources.insert(out.ids.size());
        hash.addData(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact));
        auto body = p.fields.body.value_or("").trimmed();
        QString heading;
        if (owner.format == ImportFormat::ProjectFiles) {
            const auto ref = QDir::fromNativeSeparators(p.sourceRef.value_or(""));
            if (ref.section('/', -4, -4) != "projects" || ref.section('/', -2, -2) != "memory")
                return Outcome::error("Missing project folder for imported note.");
            group = importProjectName(ref.section('/', -3, -3));
            if (!group.isEmpty())
                out.projects.insert(out.ids.size(), group);
            heading = p.fields.title.value_or("");
        } else {
            heading = body.section('\n', 0, 0).trimmed();
            if (heading.startsWith("# Task Group:")) {
                group = clean(heading.mid(13));
                task.clear();
                continue;
            }
            if (heading.startsWith("## Task ")) {
                task = clean(heading.mid(3));
                continue;
            }
            if (heading == "### keywords" || heading == "### rollout_summary_files")
                continue;
            if (heading.startsWith('#'))
                body = body.mid(heading.size());
            else
                heading.clear();
        }
        body = clean(body);
        if (body.isEmpty())
            continue;
        const auto context = clean(group + " " + task + " " + heading);
        if (!SecretFilter::check(context) || !SecretFilter::check(body))
            return Outcome::error("Potential secret in source. Nothing was sent.");
        out.excerpts.append(QJsonObject{{"source", out.ids.size()}, {"context", context}, {"text", body}});
    }
    if (out.ids.size() != expected)
        return Outcome::conflict("Refinement requires the entire original batch to be pending.");
    if (out.excerpts.isEmpty() || QJsonDocument(out.excerpts).toJson(QJsonDocument::Compact).size() > 48000)
        return Outcome::error("No usable excerpts or input exceeds 48 KB. Originals unchanged.");
    out.digest = QString::fromLatin1(hash.result().toHex());
    return out;
}

Result<QJsonObject> replace(Database &db, QString id, const Source &src, const QJsonArray &notes,
                            bool preview, QString token)
{
    Store store(db);
    const auto key = "draft/" + id;
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    auto latest = sourceFor(db, id, *src.spec);
    if (!latest || latest->digest != src.digest)
        return Outcome::conflict("Source changed. Run the preview again.");
    auto batch = "b_" + QUuid::createUuid().toString(QUuid::Id128).left(12);
    auto known = knownProjects(db);
    if (!known)
        return known.outcome();
    QJsonArray accepted;
    QJsonObject kinds, privacy;
    int duplicates = 0, invalid = 0;
    for (const auto &v : notes) {
        auto o = v.toObject();
        auto index = o["source"].toInt(-1);
        QJsonObject evidence;
        for (const auto &ex : src.excerpts)
            if (ex.toObject()["source"].toInt() == index)
                evidence = ex.toObject();
        auto quote = o["quote"].toString().trimmed(), body = o["body"].toString().trimmed(),
             title = o["title"].toString().trimmed();
        auto project = src.projects.value(index, o["project"].toString().trimmed());
        auto kind = parseKind(o["kind"].toString());
        if (!kind || evidence.isEmpty() || quote.size() < 15 || quote.size() > 200 ||
            !evidence["text"].toString().contains(quote) || title.isEmpty() || title.size() > 110 ||
            body.size() < 15 || body.size() > 900 || body.startsWith('#') || title.startsWith('#') ||
            clean(body) != body || clean(title) != title || !SecretFilter::check(title) ||
            !SecretFilter::check(body)) {
            ++invalid;
            continue;
        }
        auto slug = project.toLower().replace(QRegularExpression("[^a-z0-9._-]+"), "-");
        if (src.projects.contains(index) && project.contains('/'))
            slug = project.toLower();
        auto areaName = "project/" + slug;
        if (project.isEmpty() || !area::isValid(areaName) || !SecretFilter::check(project) ||
            !(evidence["context"].toString() + " " + evidence["text"].toString())
                 .contains(project, Qt::CaseInsensitive))
            areaName = *kind == Kind::Preference ? "prefs" : "general";
        else if (!src.projects.contains(index) && !known->contains(slug)) {
            // Codex task names such as "Player aspect ratio controls" are topics inside a project.
            // An area named after one is never recalled from the project's folder.
            if (const auto owner = projectFromContent(project, *known); !owner.isEmpty())
                areaName = "project/" + owner;
        }
        ProposalRequest p;
        p.importBatchId = batch;
        p.fields.title = title;
        p.fields.body = body;
        p.fields.kind = *kind;
        p.fields.area = areaName;
        if (src.privateSources.contains(index))
            p.fields.sensitivity = Sensitivity::Private;
        const auto &origin = src.ids.at(index - 1);
        auto actor = Actor::forImport(src.spec->name + " import / " + origin, src.spec->id);
        actor.session = origin;
        auto proposal = store.propose(p, actor);
        if (!proposal) {
            if (proposal.rejectReason() == RejectReason::Duplicate)
                ++duplicates;
            else if (proposal.outcome().isRejected())
                ++invalid;
            else
                return proposal.outcome();
            continue;
        }
        const auto name = toText(*kind);
        kinds[name] = kinds[name].toInt() + 1;
        const auto level = toText(proposal->fields.sensitivity.value_or(Sensitivity::Private));
        privacy[level] = privacy[level].toInt() + 1;
        accepted.append(QJsonObject{{"source", index},
                                    {"quote", quote},
                                    {"project", areaName.startsWith("project/") ? project : QString()},
                                    {"title", title},
                                    {"body", body},
                                    {"kind", name}});
    }
    if (accepted.isEmpty())
        return Outcome::error("No grounded new memories. Originals unchanged.");
    if (preview) {
        tx.rollback();
        QJsonObject draft{{"digest", src.digest}, {"notes", accepted}, {"preview", token}};
        BRAIN_TRY(
            store.setSetting(key, QString::fromUtf8(QJsonDocument(draft).toJson(QJsonDocument::Compact))));
    } else {
        auto current = store.setting(key);
        if (!current || QJsonDocument::fromJson(current->toUtf8()).object()["preview"] != token || invalid ||
            duplicates)
            return Outcome::conflict("Preview changed. Run the preview again.");
        auto row = db.prepare("INSERT INTO import_batches(id,source,created_at,count) VALUES(?,?,?,?)");
        if (!row.bind(1, batch)
                 .bind(2, src.spec->id)
                 .bind(3, formatTime(QDateTime::currentDateTimeUtc()))
                 .bind(4, int(accepted.size()))
                 .run())
            return row.outcome();
        for (const auto &old : src.ids) {
            auto result = store.reject(old, Actor::user(), "Replaced by " + batch);
            if (!result)
                return result.outcome();
        }
        BRAIN_TRY(store.setSetting("privacy-policy/" + batch, "1"));
        BRAIN_TRY(store.setSetting("parent/" + batch, id));
        BRAIN_TRY(store.setSetting("replacement/" + id, batch));
        BRAIN_TRY(store.setSetting(key, ""));
        BRAIN_TRY(tx.commit());
    }
    return QJsonObject{{"dry_run", preview},
                       {"privacy", privacy},
                       {"provider", src.spec->id},
                       {"preview", token},
                       {"batch", preview ? QString() : batch},
                       {"originals", src.ids.size()},
                       {"excerpts", src.excerpts.size()},
                       {"proposed", accepted.size()},
                       {"duplicates", duplicates},
                       {"rejected", invalid},
                       {"kinds", kinds}};
}
} // namespace

Result<QJsonObject> refineImport(Database &db, QString id, Extractor provider, QString previewId)
{
    auto owner = importProvider(db, id);
    if (!owner)
        return owner.outcome();
    if (*owner != provider.agent)
        return Outcome::error("Provider mismatch.");
    auto src = sourceFor(db, id, *providerFor(*owner));
    if (!src)
        return src.outcome();
    if (previewId.isEmpty()) {
        auto result = Learning(db, *owner).extractImport(provider, QDateTime::currentSecsSinceEpoch(), src->excerpts);
        if (!result)
            return result.outcome();
        return replace(db, id, *src, *result, true, QUuid::createUuid().toString(QUuid::Id128).left(16));
    }
    auto json = Store(db).setting("draft/" + id);
    if (!json)
        return json.outcome();
    const auto draft = QJsonDocument::fromJson(json->toUtf8()).object();
    if (draft["digest"] != src->digest || draft["preview"] != previewId)
        return Outcome::conflict("Missing or stale preview. Originals unchanged.");
    auto copy = Backup(db, Paths::fromEnvironment()).create();
    if (!copy)
        return copy.outcome();
    return replace(db, id, *src, draft["notes"].toArray(), false, previewId);
}
} // namespace brain

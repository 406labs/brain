#include "brain/exporter.h"

#include "brain/area.h"
#include "brain/ids.h"
#include "brain/paths.h"
#include "brain/store.h"
#include "internal_p.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

namespace brain {

namespace {

constexpr int kSlugMax = 50;

// A YAML double-quoted scalar. Always quoted, so a title such as `yes`, `- x` or `a: b` stays a
// string, and every character that could end the scalar or the line is escaped.
QString yamlString(const QString &text)
{
    QString out;
    out.reserve(text.size() + 2);
    out += QLatin1Char('"');
    for (const QChar c : text) {
        const ushort u = c.unicode();
        switch (u) {
        case '"':
            out += QLatin1String("\\\"");
            break;
        case '\\':
            out += QLatin1String("\\\\");
            break;
        case '\n':
            out += QLatin1String("\\n");
            break;
        case '\r':
            out += QLatin1String("\\r");
            break;
        case '\t':
            out += QLatin1String("\\t");
            break;
        default:
            // Control characters, and the line breaks YAML knows beyond \n: NEL, LS, PS, plus BOM.
            if (u < 0x20 || (u >= 0x7f && u <= 0x9f) || u == 0x2028 || u == 0x2029 || u == 0xfeff)
                out += QStringLiteral("\\u%1").arg(u, 4, 16, QLatin1Char('0'));
            else
                out += c;
        }
    }
    out += QLatin1Char('"');
    return out;
}

QString yamlOptional(const std::optional<QString> &value)
{
    return value ? yamlString(*value) : QStringLiteral("null");
}

void line(QString &out, const char *key, const QString &value)
{
    out += QLatin1String(key) + QLatin1String(": ") + value + QLatin1Char('\n');
}

bool hasContent(const QString &dir)
{
    const QStringList entries = QDir(dir).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        if (entry != QLatin1String(".DS_Store")) // Finder leaves one in any folder it has shown
            return true;
    }
    return false;
}

} // namespace

Exporter::Exporter(Database &db) : m_db(db) {}

QString Exporter::slug(const QString &title)
{
    // Accents are dropped (póliza -> poliza); anything else outside a-z0-9 becomes a separator.
    const QString decomposed = title.normalized(QString::NormalizationForm_KD).toLower();
    QString out;
    bool pendingDash = false;
    for (const QChar c : decomposed) {
        const ushort u = c.unicode();
        const bool alnum = (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9');
        if (alnum) {
            if (pendingDash && out.size() + 2 > kSlugMax)
                break;
            if (pendingDash && !out.isEmpty())
                out += QLatin1Char('-');
            pendingDash = false;
            out += c;
            if (out.size() >= kSlugMax)
                break;
        } else if (c.category() != QChar::Mark_NonSpacing) {
            pendingDash = true;
        }
    }
    return out;
}

QString Exporter::relativePath(const Memory &memory)
{
    // Both are validated when a memory is written; checked again here because they become a path.
    const QString folder = area::isValid(memory.area) ? memory.area : QStringLiteral("_unfiled");
    const QString id = ids::isMemoryId(memory.id) ? memory.id : QStringLiteral("m_") + slug(memory.id);
    const QString titleSlug = slug(memory.title);
    return folder + QLatin1Char('/') + id + (titleSlug.isEmpty() ? QString() : QLatin1Char('-') + titleSlug)
           + QStringLiteral(".md");
}

QString Exporter::toMarkdown(const Memory &m)
{
    QString out = QStringLiteral("---\n");
    line(out, "id", yamlString(m.id));
    line(out, "rev", QString::number(m.rev));
    line(out, "title", yamlString(m.title));
    line(out, "kind", yamlString(toText(m.kind)));
    line(out, "area", yamlString(m.area));
    line(out, "sensitivity", yamlString(toText(m.sensitivity)));
    line(out, "status", yamlString(toText(m.status)));
    line(out, "origin", yamlString(toText(m.origin)));
    line(out, "provenance", yamlString(toText(m.provenance)));
    line(out, "source_agent", yamlOptional(m.sourceAgent));
    line(out, "source_session", yamlOptional(m.sourceSession));
    line(out, "source_ref", yamlOptional(m.sourceRef));
    line(out, "source_hash", yamlOptional(m.sourceHash));
    line(out, "import_batch_id", yamlOptional(m.importBatchId));
    line(out, "content_hash", yamlString(m.contentHash));
    line(out, "keywords", yamlString(m.keywords));
    line(out, "valid_from", yamlOptional(m.validFrom));
    line(out, "valid_until", yamlOptional(m.validUntil));
    line(out, "last_confirmed_at", yamlOptional(m.lastConfirmedAt));
    line(out, "created_at", yamlString(m.createdAt));
    line(out, "updated_at", yamlString(m.updatedAt));
    line(out, "supersedes_id", yamlOptional(m.supersedesId));
    out += QStringLiteral("---\n\n");
    out += m.body;
    out += QLatin1Char('\n');
    return out;
}

Result<ExportReport> Exporter::toMarkdown(const QString &dirIn, bool force)
{
    if (!m_db.isOpen())
        return Outcome::error(QStringLiteral("the database is not open"));
    if (dirIn.trimmed().isEmpty())
        return Outcome::rejected(RejectReason::Validation, QStringLiteral("export needs a folder to write to"));

    const QString dir = QDir::cleanPath(QDir(dirIn).absolutePath());
    const QFileInfo info(dir);
    if (info.exists() && !info.isDir()) {
        return Outcome::rejected(RejectReason::InvalidState, QStringLiteral("%1 exists and is not a folder").arg(dir));
    }
    if (info.isDir() && !force && hasContent(dir)) {
        return Outcome::rejected(RejectReason::InvalidState,
                                 QStringLiteral("%1 is not empty; choose an empty folder, or force the export to "
                                                "write into it anyway")
                                     .arg(dir));
    }

    // Read everything first, as one moment in time, so a database problem leaves no half export.
    QList<Memory> memories;
    {
        std::optional<Transaction> snapshot;
        if (!m_db.inTransaction()) {
            snapshot.emplace(m_db, Database::TransactionMode::Deferred);
            BRAIN_TRY(snapshot->status());
        }
        Store store(m_db);
        Result<QList<Memory>> all = store.list();
        if (!all)
            return all.outcome();
        memories = all.take();
    }

    BRAIN_TRY(Paths::ensureDir(dir));

    const QFile::Permissions ownerOnly = QFile::ReadOwner | QFile::WriteOwner;
    const QFile::Permissions ownerFolder = ownerOnly | QFile::ExeOwner;
    ExportReport report;
    report.directory = dir;
    for (const Memory &memory : std::as_const(memories)) {
        const QString path = dir + QLatin1Char('/') + relativePath(memory);
        const QString folder = QFileInfo(path).absolutePath();
        if (!QFileInfo(folder).isDir()) {
            // Area folders are created one level at a time so each gets owner-only permissions.
            QString partial = dir;
            const QStringList parts = folder.mid(dir.size() + 1).split(QLatin1Char('/'), Qt::SkipEmptyParts);
            for (const QString &part : parts) {
                partial += QLatin1Char('/') + part;
                if (!QFileInfo(partial).isDir() && !QDir().mkdir(partial, ownerFolder) && !QFileInfo(partial).isDir())
                    return Outcome::error(QStringLiteral("cannot create folder %1").arg(partial));
            }
        }

        QSaveFile file(path);
        const QByteArray content = toMarkdown(memory).toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
            return Outcome::error(QStringLiteral("cannot write %1: %2 (%3 files were written before it)")
                                      .arg(path, file.errorString())
                                      .arg(report.files));
        }
        QFile::setPermissions(path, ownerOnly);
        ++report.files;
    }
    return report;
}

} // namespace brain

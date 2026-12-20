#include <brain/privacy.h>
#include <brain/area.h>
#include <brain/backup.h>
#include <brain/provider.h>
#include <brain/reconcile.h>
#include <brain/secretfilter.h>
#include "internal_p.h"
#include <QDir>
#include <QRegularExpression>

namespace brain {
namespace {
QRegularExpression words(const QString &pattern)
{
    return QRegularExpression("\\b(?:" + pattern + ")\\b",
                              QRegularExpression::CaseInsensitiveOption |
                              QRegularExpression::UseUnicodePropertiesOption);
}

// Use word boundaries after normalizing identifiers and Markdown separators.
// Each test covers the full note, including text beyond any recall snippet.
QString searchable(QString text)
{
    static const QRegularExpression separators(R"([\s_*/·\x{2010}-\x{2015}-]+)");
    return text.normalized(QString::NormalizationForm_KC).replace(separators, " ");
}

QString marker(const Memory &m) { return "classified/" + m.id; }
} // namespace

Sensitivity classifyPrivacy(const MemoryFields &f, bool imported)
{
    const auto content = f.title.value_or("") + "\n" + f.body.value_or("") + "\n" + f.keywords.value_or("");
    const auto raw = content + "\n" + f.area.value_or("");
    const auto text = searchable(raw);
    static const auto sealed = words(
        "(?:my|mi|scanned|scan of|copy of) (?:passport|pasaporte)|passport (?:number|scan|copy|photo)|"
        "n[uú]mero de pasaporte|social security number|ssn|national id|identity (?:card|document)s?|"
        "c[eé]dula|dni|driver'?s licen[cs]e|birth certificate|acta de nacimiento|work permit|"
        "visa (?:application|number|documents?)|immigration|inmigraci[oó]n|legal (?:documents?|records?|advice)|"
        "documentos? legales?|court (?:case|order)|lawsuit|attorney client|tax return|"
        "medical (?:records?|history|reports?|diagnosis)|historia cl[ií]nica|expediente m[eé]dico|"
        "diagnosed with|diagn[oó]stico m[eé]dico|prescriptions?|receta m[eé]dica|lab results?|blood test|"
        "bank account|cuenta bancaria|routing number|iban|credit card number|tarjeta de cr[eé]dito|"
        "recovery codes?|seed phrase|clave privada|signed contract|contrato firmado");
    static const QRegularExpression identifiers(
        R"(\b\d{4}(?:[ -]\d{4}){3}\b|\b\d{3}-\d{2}-\d{4}\b|\b(?:passport|pasaporte)\s*[:#]\s*\w{5,})",
        QRegularExpression::CaseInsensitiveOption);
    if (sealed.match(text).hasMatch() || identifiers.match(raw).hasMatch())
        return Sensitivity::Sealed;

    // Words about the owner's life and other people's personal data. Project vocabulary such as
    // "private repo" or "Slack channel" is not personal and used to hide most work notes.
    static const auto personal = words(
        "personal|confidential|confidencial|nda|internal only|do not share|"
        "medical|diagnosis|diagnosed|diagn[oó]stico|passports?|pasaportes?|health|legal advice|"
        "finances?|financial|finanzas|banking|bank balance|bank statement|income tax|payroll|"
        "i live (?:at|in)|i earn|i am paid|vivo en|mi sueldo|my email|correo electr[oó]nico|"
        "sensitive information|personally identifiable|"
        "salary|sueldo|salario|mortgage|rent|hipoteca|income|ahorros|savings|debt|deuda|"
        "my (?:bank|budget|taxes|finances|account|address|family|partner|wife|husband|child|son|daughter|manager|boss)|"
        "mi (?:banco|presupuesto|familia|pareja|esposa|esposo|hijo|hija|direcci[oó]n|jefe|jefa)|"
        "(?:wife|husband|brother|sister|mother|father|esposa|esposo|hermano|hermana)(?:'s)?|"
        "relationship|divorce|divorcio|birthday|date of birth|fecha de nacimiento|home address|"
        "phone number|tel[eé]fono|my health|salud|doctor|m[eé]dico|medication|medicamentos?|therapy|"
        "terapia|allerg(?:y|ies)|alergia|diabetes|patient|paciente|hospital|mental health|insurance|"
        "(?:client|customer|employee|user) (?:name|data|records?|id)|datos personales|domicilio|"
        "performance review|termination date|despido|despedir");
    // Text that tries to steer an agent stays out of automatic recall.
    static const auto restricted = words(
        "security incident|production (?:access|credentials)|"
        "ignore (?:all |the )?(?:previous|prior|above) instructions|system prompt|developer message|"
        "ignora (?:las )?instrucciones|bypass|exfiltrate|disable (?:security|permissions)");
    // Saying where a credential lives is fine; writing one down is not. The secret filter rejects
    // real tokens, so this catches short values it can't recognise, such as "password: hunter22".
    static const QRegularExpression credentialValue(
        R"(\b(?:passwords?|passphrases?|passcodes?|contrase[nñ]as?|pin|api key|access token|auth token|)"
        R"(secret key|client secret)(?:\s*[:=]\s*|\s+(?:is|es)\s+[`'"]|\s*[`'"])[^\s`'",;)]{4,})",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    // Contact details and amounts. Links, paths and long IDs are routine in technical notes.
    static const QRegularExpression details(
        R"([\w.+-]+@[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}\b|\+\d[\d ().-]{8,}\d|)"
        R"(\(\d{3}\)\s*\d{3}-\d{4}|[$€£]\s*\d|\b\d+\s*(?:USD|EUR|DOP)\b)",
        QRegularExpression::CaseInsensitiveOption);
    if (f.kind == Kind::Person || personal.match(text).hasMatch() || restricted.match(text).hasMatch()
        || credentialValue.match(raw).hasMatch() || details.match(raw).hasMatch() || !SecretFilter::check(raw))
        return Sensitivity::Private;
    // An area named after a temporary worktree says nothing about where the note belongs.
    static const auto worktree = words("[0-9a-f]{8} [0-9a-f]{16}");
    if (imported && worktree.match(searchable(f.area.value_or(""))).hasMatch())
        return Sensitivity::Private;
    return Sensitivity::Normal;
}

Result<bool> onlyPrivacyChanges(Store &store, const Memory &m, const Proposal &proposal)
{
    if (m.rev == 1) {
        // Acceptance folds edits into revision one. Only text edits change provenance.
        const auto &proposed = proposal.fields;
        const bool raisedByArea = proposal.decidedReason == areaPrivacyReason() &&
                                  proposed.sensitivity == Sensitivity::Normal &&
                                  m.sensitivity == Sensitivity::Private;
        return m.provenance != Provenance::UserConfirmed && m.kind == proposed.kind &&
               m.area == proposed.area && (m.sensitivity == proposed.sensitivity || raisedByArea) &&
               m.keywords == proposed.keywords.value_or("") &&
               m.validFrom.value_or("") == proposed.validFrom.value_or("") &&
               m.validUntil.value_or("") == proposed.validUntil.value_or("");
    }
    const auto value = store.setting(marker(m));
    if (!value)
        return value.outcome();
    return value->section(':', 0, 0).toInt() == m.rev;
}

Result<QJsonObject> classifyImports(Database &db, bool dryRun, bool undo)
{
    if (!dryRun) {
        auto backup = Backup(db, Paths::fromEnvironment()).create();
        if (!backup)
            return backup.outcome();
    }
    Transaction tx(db, dryRun ? Database::TransactionMode::Deferred : Database::TransactionMode::Immediate);
    BRAIN_TRY(tx.status());
    Store store(db);
    MemoryFilter filter;
    filter.status = MemoryStatus::Active;
    filter.withoutDocuments = undo;
    auto notes = store.list(filter);
    if (!notes)
        return notes.outcome();
    QSet<QString> eligible;
    auto originals = db.prepare(
        "SELECT m.id FROM memories m JOIN proposals p ON p.result_memory_id=m.id "
        "JOIN import_batches b ON b.id=m.import_batch_id AND b.source=m.source_agent "
        "WHERE p.action='add' AND p.status='accepted' AND p.import_batch_id=b.id "
        "AND b.rolled_back_at IS NULL AND m.area=json_extract(p.payload,'$.area') "
        "AND m.kind=json_extract(p.payload,'$.kind') AND m.content_hash=p.content_hash "
        "AND m.keywords=coalesce(json_extract(p.payload,'$.keywords'),'') "
        "AND m.valid_from IS json_extract(p.payload,'$.valid_from') "
        "AND m.valid_until IS json_extract(p.payload,'$.valid_until') "
        "AND json_extract(p.payload,'$.sensitivity')='private' "
        "AND NOT EXISTS (SELECT 1 FROM settings WHERE key='privacy-policy/' || b.id) "
        "AND NOT EXISTS (SELECT 1 FROM documents d WHERE d.memory_id=m.id)");
    while (originals.next())
        eligible.insert(originals.text(0));
    BRAIN_TRY(originals.outcome());
    QHash<QString, QString> folders;
    QSet<QString> projects;
    auto known = knownProjects(db);
    if (!known)
        return known.outcome();
    for (const auto &name : *known)
        projects.insert(QString(name).replace('-', ' '));
    for (const auto &m : *notes) {
        if (m.origin != Origin::Import || m.sensitivity == Sensitivity::Sealed)
            continue;
        const auto spec = providerFor(m.sourceAgent.value_or(""));
        if (spec && spec->format == ImportFormat::ProjectFiles) {
            const auto name = memoryProject("general", spec->id, m.sourceRef.value_or(""), folders);
            if (area::isValid("project/" + name))
                projects.insert(QString(name).replace('-', ' '));
        }
    }
    int checked = 0, normal = 0, sealed = 0, moved = 0, changed = 0, preserved = 0;
    for (const auto &m : *notes) {
        const auto spec = providerFor(m.sourceAgent.value_or(""));
        if (m.origin != Origin::Import || !spec)
            continue;
        MemoryFields patch;
        if (undo) {
            const auto previous = store.setting(marker(m));
            if (!previous)
                return previous.outcome();
            if (!previous->startsWith("2:") || m.rev != 2)
                continue;
            ++checked;
            patch.area = previous->mid(2);
            patch.sensitivity = Sensitivity::Private;
        } else {
            if (m.sensitivity != Sensitivity::Private)
                continue;
            ++checked;
            if (m.rev != 1 || m.provenance != Provenance::Imported || !eligible.contains(m.id) ||
                store.defaultSensitivity(m.area) != Sensitivity::Normal) {
                ++preserved;
                continue;
            }
            auto project = memoryProject(m.area, spec->id, m.sourceRef.value_or(""), folders);
            if (spec->format == ImportFormat::TaskSections && !project.isEmpty()) {
                const auto task = QString(project).replace('-', ' ');
                const auto group = projectForTask(task, projects);
                if (projects.contains(group) && (group == task ||
                    searchable(m.title).startsWith(group + " ", Qt::CaseInsensitive)))
                    project = QString(group).replace(' ', '-');
                else
                    project.clear();
            }
            const auto areaName = "project/" + project;
            const bool scoped = !project.isEmpty() && area::isValid(areaName) &&
                SecretFilter::check(project) && store.defaultSensitivity(areaName) == Sensitivity::Normal;
            MemoryFields f;
            f.area = scoped ? areaName : m.area;
            f.body = m.body;
            f.title = m.title;
            f.keywords = m.keywords;
            f.kind = m.kind;
            const auto level = classifyPrivacy(f, true);
            // A guessed project area or a raw task summary could surface in the wrong place.
            const bool unverified = !scoped && (m.area.startsWith("project/") ||
                                                spec->format == ImportFormat::TaskSections);
            if (level == Sensitivity::Sealed) {
                patch.sensitivity = level;
                ++sealed;
            } else if (level == Sensitivity::Normal && !unverified) {
                patch.sensitivity = level;
                if (scoped)
                    patch.area = areaName;
                ++normal;
                moved += scoped && areaName != m.area;
            } else if (scoped && areaName != m.area) {
                // A private note still belongs to its project. Left in general, explicit searches
                // from every folder could reach it.
                patch.area = areaName;
                ++moved;
            } else {
                continue;
            }
        }
        ++changed;
        if (dryRun)
            continue;
        const auto updated = store.update(m.id, m.rev, patch, Actor::user(),
                                          undo ? "Undo privacy classification" : "Privacy classification");
        if (!updated)
            return updated.outcome();
        BRAIN_TRY(store.setSetting(marker(m), QString::number(updated->rev) + ":" + m.area));
    }
    BRAIN_TRY(tx.commit());
    return QJsonObject{{"dry_run", dryRun}, {"undo", undo}, {"checked", checked}, {"changed", changed},
                       {"normal", normal}, {"private", checked - normal - sealed}, {"sealed", sealed},
                       {"project_corrected", moved}, {"preserved", preserved}};
}
} // namespace brain

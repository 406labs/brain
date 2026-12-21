#include "brain/types.h"
#include "validation_p.h"

#include <QJsonArray>
#include <QJsonValue>

#include <array>

namespace brain {

namespace {

template <typename E>
struct Name
{
    E value;
    const char *text;
};

constexpr std::array<Name<Kind>, 7> kKinds{{
    {Kind::Fact, "fact"},
    {Kind::Preference, "preference"},
    {Kind::Decision, "decision"},
    {Kind::Procedure, "procedure"},
    {Kind::Person, "person"},
    {Kind::Event, "event"},
    {Kind::Reference, "reference"},
}};

constexpr std::array<Name<Sensitivity>, 3> kSensitivities{{
    {Sensitivity::Normal, "normal"},
    {Sensitivity::Private, "private"},
    {Sensitivity::Sealed, "sealed"},
}};

constexpr std::array<Name<MemoryStatus>, 3> kMemoryStatuses{{
    {MemoryStatus::Active, "active"},
    {MemoryStatus::Archived, "archived"},
    {MemoryStatus::Superseded, "superseded"},
}};

constexpr std::array<Name<Origin>, 3> kOrigins{{
    {Origin::User, "user"},
    {Origin::Agent, "agent"},
    {Origin::Import, "import"},
}};

constexpr std::array<Name<Provenance>, 3> kProvenances{{
    {Provenance::UserConfirmed, "user-confirmed"},
    {Provenance::AgentAsserted, "agent-asserted"},
    {Provenance::Imported, "imported"},
}};

constexpr std::array<Name<ProposalAction>, 4> kProposalActions{{
    {ProposalAction::Add, "add"},
    {ProposalAction::Update, "update"},
    {ProposalAction::Supersede, "supersede"},
    {ProposalAction::Forget, "forget"},
}};

constexpr std::array<Name<ProposalStatus>, 4> kProposalStatuses{{
    {ProposalStatus::Pending, "pending"},
    {ProposalStatus::Accepted, "accepted"},
    {ProposalStatus::Rejected, "rejected"},
    {ProposalStatus::Conflict, "conflict"},
}};

constexpr std::array<Name<ActorKind>, 3> kActorKinds{{
    {ActorKind::User, "user"},
    {ActorKind::Agent, "agent"},
    {ActorKind::Import, "import"},
}};

template <typename E, std::size_t N>
QString nameOf(const std::array<Name<E>, N> &table, E value)
{
    for (const auto &entry : table) {
        if (entry.value == value)
            return QString::fromLatin1(entry.text);
    }
    return QString();
}

template <typename E, std::size_t N>
Result<E> parseIn(const std::array<Name<E>, N> &table, const QString &text, const char *what)
{
    const QString wanted = text.trimmed().toLower();
    QStringList allowed;
    for (const auto &entry : table) {
        const QString name = QString::fromLatin1(entry.text);
        if (name == wanted)
            return entry.value;
        allowed << name;
    }
    return Outcome::rejected(RejectReason::Validation,
                             QStringLiteral("unknown %1; expected one of: %2")
                                 .arg(QString::fromLatin1(what), allowed.join(QStringLiteral(", "))));
}

QJsonValue jsonOrNull(const std::optional<QString> &value)
{
    return value ? QJsonValue(*value) : QJsonValue(QJsonValue::Null);
}

std::optional<QString> optString(const QJsonObject &json, const char *key)
{
    const QJsonValue v = json.value(QLatin1String(key));
    if (v.isString())
        return v.toString();
    return std::nullopt;
}

// A wrong type is an error; a missing key or null is "not set".
bool readOptString(const QJsonObject &json, const char *key, std::optional<QString> *out, QString *badKey)
{
    const QJsonValue v = json.value(QLatin1String(key));
    if (v.isUndefined() || v.isNull())
        return true;
    if (!v.isString()) {
        *badKey = QString::fromLatin1(key);
        return false;
    }
    *out = v.toString();
    return true;
}

} // namespace

QString toText(Kind value) { return nameOf(kKinds, value); }
QString toText(Sensitivity value) { return nameOf(kSensitivities, value); }
QString toText(MemoryStatus value) { return nameOf(kMemoryStatuses, value); }
QString toText(Origin value) { return nameOf(kOrigins, value); }
QString toText(Provenance value) { return nameOf(kProvenances, value); }
QString toText(ProposalAction value) { return nameOf(kProposalActions, value); }
QString toText(ProposalStatus value) { return nameOf(kProposalStatuses, value); }
QString toText(ActorKind value) { return nameOf(kActorKinds, value); }

Result<Kind> parseKind(const QString &text) { return parseIn(kKinds, text, "kind"); }
Result<Sensitivity> parseSensitivity(const QString &text) { return parseIn(kSensitivities, text, "sensitivity"); }
Result<MemoryStatus> parseMemoryStatus(const QString &text) { return parseIn(kMemoryStatuses, text, "status"); }
Result<Origin> parseOrigin(const QString &text) { return parseIn(kOrigins, text, "origin"); }
Result<Provenance> parseProvenance(const QString &text) { return parseIn(kProvenances, text, "provenance"); }
Result<ProposalAction> parseProposalAction(const QString &text)
{
    return parseIn(kProposalActions, text, "action");
}
Result<ProposalStatus> parseProposalStatus(const QString &text)
{
    return parseIn(kProposalStatuses, text, "proposal status");
}

// ---- Actor -----------------------------------------------------------------------------------

Actor Actor::user()
{
    return Actor{};
}

Actor Actor::forAgent(const QString &agent, const QString &session, const QString &ref)
{
    Actor a;
    a.kind = ActorKind::Agent;
    a.agent = agent;
    a.session = session;
    a.ref = ref;
    return a;
}

Actor Actor::forImport(const QString &ref, const QString &agent)
{
    Actor a;
    a.kind = ActorKind::Import;
    a.agent = agent;
    a.ref = ref;
    return a;
}

QString Actor::label() const
{
    switch (kind) {
    case ActorKind::User:
        return QStringLiteral("user");
    case ActorKind::Agent:
        return agent.isEmpty() ? QStringLiteral("agent") : QStringLiteral("agent:") + agent;
    case ActorKind::Import:
        return agent.isEmpty() ? QStringLiteral("import") : QStringLiteral("import:") + agent;
    }
    return QStringLiteral("user");
}

// ---- Memory ----------------------------------------------------------------------------------

QString Memory::activityTitle() const
{
    if (origin == Origin::Agent && provenance == Provenance::AgentAsserted &&
        title.endsWith(QChar(0x2026)) && title == validation::deriveTitle(body))
        return validation::agentHeading(title);
    return title;
}

QJsonObject Memory::toJson() const
{
    QJsonObject o;
    o[QLatin1String("id")] = id;
    o[QLatin1String("rev")] = rev;
    o[QLatin1String("title")] = title;
    o[QLatin1String("body")] = body;
    o[QLatin1String("kind")] = toText(kind);
    o[QLatin1String("area")] = area;
    o[QLatin1String("sensitivity")] = toText(sensitivity);
    o[QLatin1String("status")] = toText(status);
    o[QLatin1String("origin")] = toText(origin);
    o[QLatin1String("provenance")] = toText(provenance);
    o[QLatin1String("source_agent")] = jsonOrNull(sourceAgent);
    o[QLatin1String("source_session")] = jsonOrNull(sourceSession);
    o[QLatin1String("source_ref")] = jsonOrNull(sourceRef);
    o[QLatin1String("source_hash")] = jsonOrNull(sourceHash);
    o[QLatin1String("import_batch_id")] = jsonOrNull(importBatchId);
    o[QLatin1String("content_hash")] = contentHash;
    o[QLatin1String("keywords")] = keywords;
    o[QLatin1String("valid_from")] = jsonOrNull(validFrom);
    o[QLatin1String("valid_until")] = jsonOrNull(validUntil);
    o[QLatin1String("last_confirmed_at")] = jsonOrNull(lastConfirmedAt);
    o[QLatin1String("created_at")] = createdAt;
    o[QLatin1String("updated_at")] = updatedAt;
    o[QLatin1String("supersedes_id")] = jsonOrNull(supersedesId);
    return o;
}

Result<Memory> Memory::fromJson(const QJsonObject &json)
{
    const auto bad = [](const char *key) {
        return Outcome::error(QStringLiteral("memory snapshot has no valid '%1'").arg(QLatin1String(key)));
    };

    Memory m;
    m.id = json.value(QLatin1String("id")).toString();
    if (m.id.isEmpty())
        return bad("id");
    m.rev = json.value(QLatin1String("rev")).toInt(0);
    if (m.rev < 1)
        return bad("rev");
    m.title = json.value(QLatin1String("title")).toString();
    m.body = json.value(QLatin1String("body")).toString();

    const auto kind = parseKind(json.value(QLatin1String("kind")).toString());
    if (!kind)
        return bad("kind");
    m.kind = *kind;
    m.area = json.value(QLatin1String("area")).toString();
    const auto sensitivity = parseSensitivity(json.value(QLatin1String("sensitivity")).toString());
    if (!sensitivity)
        return bad("sensitivity");
    m.sensitivity = *sensitivity;
    const auto status = parseMemoryStatus(json.value(QLatin1String("status")).toString());
    if (!status)
        return bad("status");
    m.status = *status;
    const auto origin = parseOrigin(json.value(QLatin1String("origin")).toString());
    if (!origin)
        return bad("origin");
    m.origin = *origin;
    const auto provenance = parseProvenance(json.value(QLatin1String("provenance")).toString());
    if (!provenance)
        return bad("provenance");
    m.provenance = *provenance;

    m.sourceAgent = optString(json, "source_agent");
    m.sourceSession = optString(json, "source_session");
    m.sourceRef = optString(json, "source_ref");
    m.sourceHash = optString(json, "source_hash");
    m.importBatchId = optString(json, "import_batch_id");
    m.contentHash = json.value(QLatin1String("content_hash")).toString();
    m.keywords = json.value(QLatin1String("keywords")).toString();
    m.validFrom = optString(json, "valid_from");
    m.validUntil = optString(json, "valid_until");
    m.lastConfirmedAt = optString(json, "last_confirmed_at");
    m.createdAt = json.value(QLatin1String("created_at")).toString();
    m.updatedAt = json.value(QLatin1String("updated_at")).toString();
    m.supersedesId = optString(json, "supersedes_id");
    return m;
}

// ---- MemoryFields ----------------------------------------------------------------------------

bool MemoryFields::isEmpty() const
{
    return !title && !body && !kind && !area && !sensitivity && !keywords && !validFrom && !validUntil;
}

QJsonObject MemoryFields::toJson() const
{
    QJsonObject o;
    if (title)
        o[QLatin1String("title")] = *title;
    if (body)
        o[QLatin1String("body")] = *body;
    if (kind)
        o[QLatin1String("kind")] = toText(*kind);
    if (area)
        o[QLatin1String("area")] = *area;
    if (sensitivity)
        o[QLatin1String("sensitivity")] = toText(*sensitivity);
    if (keywords)
        o[QLatin1String("keywords")] = *keywords;
    if (validFrom)
        o[QLatin1String("valid_from")] = *validFrom;
    if (validUntil)
        o[QLatin1String("valid_until")] = *validUntil;
    return o;
}

Result<MemoryFields> MemoryFields::fromJson(const QJsonObject &json)
{
    MemoryFields f;
    QString badKey;
    if (!readOptString(json, "title", &f.title, &badKey) || !readOptString(json, "body", &f.body, &badKey)
        || !readOptString(json, "area", &f.area, &badKey)
        || !readOptString(json, "keywords", &f.keywords, &badKey)
        || !readOptString(json, "valid_from", &f.validFrom, &badKey)
        || !readOptString(json, "valid_until", &f.validUntil, &badKey)) {
        return Outcome::rejected(RejectReason::Validation,
                                 QStringLiteral("'%1' must be a string").arg(badKey));
    }

    std::optional<QString> kind;
    std::optional<QString> sensitivity;
    if (!readOptString(json, "kind", &kind, &badKey) || !readOptString(json, "sensitivity", &sensitivity, &badKey)) {
        return Outcome::rejected(RejectReason::Validation,
                                 QStringLiteral("'%1' must be a string").arg(badKey));
    }
    if (kind) {
        const auto parsed = parseKind(*kind);
        if (!parsed)
            return parsed.outcome();
        f.kind = *parsed;
    }
    if (sensitivity) {
        const auto parsed = parseSensitivity(*sensitivity);
        if (!parsed)
            return parsed.outcome();
        f.sensitivity = *parsed;
    }
    return f;
}

// ---- Proposal --------------------------------------------------------------------------------

QJsonObject Proposal::toJson() const
{
    QJsonObject o;
    o[QLatin1String("id")] = id;
    o[QLatin1String("action")] = toText(action);
    o[QLatin1String("target_id")] = jsonOrNull(targetId);
    o[QLatin1String("target_rev")] = targetRev ? QJsonValue(*targetRev) : QJsonValue(QJsonValue::Null);
    o[QLatin1String("fields")] = fields.toJson();
    o[QLatin1String("reason")] = reason;
    o[QLatin1String("area")] = effectiveArea;
    o[QLatin1String("content_hash")] = jsonOrNull(contentHash);
    o[QLatin1String("origin")] = toText(origin);
    o[QLatin1String("source_agent")] = jsonOrNull(sourceAgent);
    o[QLatin1String("source_session")] = jsonOrNull(sourceSession);
    o[QLatin1String("source_ref")] = jsonOrNull(sourceRef);
    o[QLatin1String("source_hash")] = jsonOrNull(sourceHash);
    o[QLatin1String("import_batch_id")] = jsonOrNull(importBatchId);
    o[QLatin1String("flags")] = QJsonArray::fromStringList(flags);
    o[QLatin1String("status")] = toText(status);
    o[QLatin1String("result_memory_id")] = jsonOrNull(resultMemoryId);
    o[QLatin1String("created_at")] = createdAt;
    o[QLatin1String("decided_at")] = jsonOrNull(decidedAt);
    o[QLatin1String("decided_reason")] = jsonOrNull(decidedReason);
    return o;
}

} // namespace brain

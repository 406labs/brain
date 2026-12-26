#include "brain/store.h"

#include "brain/area.h"
#include "brain/contenthash.h"
#include "brain/privacy.h"
#include "brain/reconcile.h"
#include "brain/scopes.h"
#include "brain/proposalflags.h"
#include "brain/search.h"
#include "brain/secretfilter.h"
#include "internal_p.h"
#include "searchterms_p.h"
#include "validation_p.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace brain {

namespace {

// Column lists are macros so they can be pasted into SQL string literals at compile time.
#define BRAIN_MEMORY_COLUMNS                                                                                  \
    "id, rev, title, body, kind, area, sensitivity, status, origin, provenance, source_agent, "              \
    "source_session, source_ref, source_hash, import_batch_id, content_hash, keywords, valid_from, "         \
    "valid_until, last_confirmed_at, created_at, updated_at, supersedes_id"

#define BRAIN_PROPOSAL_SELECT                                                                                 \
    "SELECT p.id, p.action, p.target_id, p.target_rev, p.payload, p.content_hash, p.origin, "                \
    "p.source_agent, p.source_session, p.source_ref, p.source_hash, p.import_batch_id, p.flags, p.status, "  \
    "p.result_memory_id, p.created_at, p.decided_at, p.decided_reason, m.area "                              \
    "FROM proposals p LEFT JOIN memories m ON m.id = p.target_id "

Outcome invalid(const QString &message)
{
    return Outcome::rejected(RejectReason::Validation, message);
}

Outcome wrongState(const QString &message)
{
    return Outcome::rejected(RejectReason::InvalidState, message);
}

Outcome notAllowed(const QString &message)
{
    return Outcome::rejected(RejectReason::NotAllowed, message);
}

// Ids are echoed in messages; keep whatever the caller passed short and on one line.
QString shown(const QString &id)
{
    const QString simple = id.simplified();
    return simple.size() > 40 ? simple.left(40) + QChar(0x2026) : simple;
}

Outcome noMemory(const QString &id)
{
    return Outcome::notFound(QStringLiteral("there is no memory %1").arg(shown(id)));
}

Outcome noProposal(const QString &id)
{
    return Outcome::notFound(QStringLiteral("there is no proposal %1").arg(shown(id)));
}

Sensitivity stricter(Sensitivity a, Sensitivity b)
{
    return a > b ? a : b;
}

QString compactJson(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString withReason(const QString &prefix, const QString &reason)
{
    return reason.isEmpty() ? prefix : prefix + QStringLiteral(": ") + reason;
}

// Who caused a change and why; this is what the revision row records.
struct Change
{
    QString by;
    QString reason;
};

// Where a new memory comes from.
struct Authorship
{
    Origin origin = Origin::User;
    Provenance provenance = Provenance::UserConfirmed;
    std::optional<QString> sourceAgent;
    std::optional<QString> sourceSession;
    std::optional<QString> sourceRef;
    std::optional<QString> sourceHash;
    std::optional<QString> importBatchId;
};

struct Applied
{
    Memory next;
    bool changed = false;
    bool textChanged = false;
};

Result<Memory> readMemory(const Statement &st)
{
    Memory m;
    m.id = st.text(0);
    m.rev = st.intValue(1);
    m.title = st.text(2);
    m.body = st.text(3);
    const auto kind = parseKind(st.text(4));
    m.area = st.text(5);
    const auto sensitivity = parseSensitivity(st.text(6));
    const auto status = parseMemoryStatus(st.text(7));
    const auto origin = parseOrigin(st.text(8));
    const auto provenance = parseProvenance(st.text(9));
    if (!kind || !sensitivity || !status || !origin || !provenance)
        return Outcome::error(QStringLiteral("memory %1 has a value this version of Brain does not know").arg(m.id));
    m.kind = *kind;
    m.sensitivity = *sensitivity;
    m.status = *status;
    m.origin = *origin;
    m.provenance = *provenance;
    m.sourceAgent = st.optText(10);
    m.sourceSession = st.optText(11);
    m.sourceRef = st.optText(12);
    m.sourceHash = st.optText(13);
    m.importBatchId = st.optText(14);
    m.contentHash = st.text(15);
    m.keywords = st.text(16);
    m.validFrom = st.optText(17);
    m.validUntil = st.optText(18);
    m.lastConfirmedAt = st.optText(19);
    m.createdAt = st.text(20);
    m.updatedAt = st.text(21);
    m.supersedesId = st.optText(22);
    return m;
}

Result<Proposal> readProposal(const Statement &st)
{
    Proposal p;
    p.id = st.text(0);
    const auto corrupt = [&p](const char *what) {
        return Outcome::error(QStringLiteral("proposal %1 has an unreadable %2").arg(p.id, QLatin1String(what)));
    };

    const auto action = parseProposalAction(st.text(1));
    if (!action)
        return corrupt("action");
    p.action = *action;
    p.targetId = st.optText(2);
    p.targetRev = st.optInt(3);

    QJsonParseError parseError;
    const QJsonDocument payload = QJsonDocument::fromJson(st.text(4).toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !payload.isObject())
        return corrupt("payload");
    const auto fields = MemoryFields::fromJson(payload.object());
    if (!fields)
        return corrupt("payload");
    p.fields = *fields;
    p.reason = payload.object().value(QLatin1String("reason")).toString();

    p.contentHash = st.optText(5);
    const auto origin = parseOrigin(st.text(6));
    if (!origin)
        return corrupt("origin");
    p.origin = *origin;
    p.sourceAgent = st.optText(7);
    p.sourceSession = st.optText(8);
    p.sourceRef = st.optText(9);
    p.sourceHash = st.optText(10);
    p.importBatchId = st.optText(11);

    const QJsonDocument flags = QJsonDocument::fromJson(st.text(12).toUtf8());
    const QJsonArray flagArray = flags.array();
    for (const QJsonValue &flag : flagArray) {
        if (flag.isString())
            p.flags << flag.toString();
    }

    const auto status = parseProposalStatus(st.text(13));
    if (!status)
        return corrupt("status");
    p.status = *status;
    p.resultMemoryId = st.optText(14);
    p.createdAt = st.text(15);
    p.decidedAt = st.optText(16);
    p.decidedReason = st.optText(17);
    p.effectiveArea = p.fields.area ? *p.fields.area : st.text(18);
    return p;
}

std::optional<QString> nullIfEmpty(const QString &value)
{
    return value.isEmpty() ? std::optional<QString>() : std::optional<QString>(value);
}

// "" in a draft or patch means "no value" for the validity window.
std::optional<QString> timeOrNone(const std::optional<QString> &value)
{
    return value && !value->isEmpty() ? value : std::optional<QString>();
}

QString proposerLabel(const Proposal &p)
{
    Actor actor;
    actor.kind = p.origin == Origin::Agent ? ActorKind::Agent
                 : p.origin == Origin::Import ? ActorKind::Import : ActorKind::User;
    actor.agent = p.sourceAgent.value_or(QString());
    return actor.label();
}

} // namespace

// ---- Private ---------------------------------------------------------------------------------

class Store::Private
{
public:
    Private(Database &database, const Clock &c) : db(database), clock(&c), idGenerator(&ids::generate) {}

    Database &db;
    const Clock *clock;
    IdGenerator idGenerator;

    QString now() const { return formatTime(clock->now()); }

    Outcome writable() const
    {
        if (!db.isOpen())
            return Outcome::error(QStringLiteral("the database is not open"));
        if (db.isReadOnly())
            return Outcome::error(QStringLiteral("the database is open read-only"));
        return Outcome::success();
    }

    Outcome directWrite(const Actor &by, const char *what) const
    {
        if (by.kind != ActorKind::User) {
            return notAllowed(QStringLiteral("only the user can %1 directly; agents and imports make proposals")
                                  .arg(QLatin1String(what)));
        }
        return writable();
    }

    // The secret filter runs first, on the text as given; then the fields are normalised and
    // checked. It runs again on what will be stored: normalising drops control characters, and a
    // token cut in two by one (invisible to the first pass) is whole again afterwards.
    static Outcome prepare(MemoryFields &fields, QString &reason)
    {
        BRAIN_TRY(validation::checkSecrets(fields, reason));
        BRAIN_TRY(validation::normalize(fields));
        BRAIN_TRY(validation::normalizeReason(reason));
        return validation::checkSecrets(fields, reason);
    }

    // Refuses to file a note where folders do not recall it. `current` is the area the note already
    // has: an older note keeps it through an edit, so it stays editable and can be moved later.
    Outcome checkArea(const std::optional<QString> &areaName, const QString &current = QString())
    {
        return !areaName || *areaName == current ? Outcome::success() : Scopes(db).checkArea(*areaName);
    }

    // ---- rows

    Result<Memory> load(const QString &id)
    {
        Statement st = db.prepare("SELECT " BRAIN_MEMORY_COLUMNS " FROM memories WHERE id = ?1");
        st.bind(1, id);
        if (st.next())
            return readMemory(st);
        if (st.failed())
            return st.outcome();
        return noMemory(id);
    }

    Result<Memory> loadAtRev(const QString &id, std::optional<int> expectedRev)
    {
        Result<Memory> loaded = load(id);
        if (loaded && expectedRev && loaded->rev != *expectedRev) {
            return Outcome::conflict(QStringLiteral("%1 is at revision %2, not %3; read it again and retry")
                                         .arg(loaded->id)
                                         .arg(loaded->rev)
                                         .arg(*expectedRev),
                                     loaded->rev);
        }
        return loaded;
    }

    // Called with the write lock held, so an id that is free now stays free until we insert.
    Result<QString> freshId(const char *existsSql, const QString &prefix)
    {
        for (int attempt = 0; attempt < 32; ++attempt) {
            const QString id = idGenerator(prefix);
            Statement st = db.prepare(existsSql);
            st.bind(1, id);
            if (st.next())
                continue;
            if (st.failed())
                return st.outcome();
            return id;
        }
        return Outcome::error(QStringLiteral("could not find a free id"));
    }

    Outcome insertMemory(const Memory &m)
    {
        Statement st = db.prepare(
            "INSERT INTO memories(" BRAIN_MEMORY_COLUMNS ") VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, "
            "?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20, ?21, ?22, ?23)");
        st.bind(1, m.id)
            .bind(2, m.rev)
            .bind(3, m.title)
            .bind(4, m.body)
            .bind(5, toText(m.kind))
            .bind(6, m.area)
            .bind(7, toText(m.sensitivity))
            .bind(8, toText(m.status))
            .bind(9, toText(m.origin))
            .bind(10, toText(m.provenance))
            .bindNullable(11, m.sourceAgent)
            .bindNullable(12, m.sourceSession)
            .bindNullable(13, m.sourceRef)
            .bindNullable(14, m.sourceHash)
            .bindNullable(15, m.importBatchId)
            .bind(16, m.contentHash)
            .bind(17, m.keywords)
            .bindNullable(18, m.validFrom)
            .bindNullable(19, m.validUntil)
            .bindNullable(20, m.lastConfirmedAt)
            .bind(21, m.createdAt)
            .bind(22, m.updatedAt)
            .bindNullable(23, m.supersedesId);
        st.run();
        return st.outcome();
    }

    // The WHERE on the previous revision is a second guard behind the explicit check.
    Outcome updateMemory(const Memory &m, int previousRev)
    {
        Statement st = db.prepare(
            "UPDATE memories SET rev = ?1, title = ?2, body = ?3, kind = ?4, area = ?5, sensitivity = ?6, "
            "status = ?7, provenance = ?8, content_hash = ?9, keywords = ?10, valid_from = ?11, "
            "valid_until = ?12, last_confirmed_at = ?13, updated_at = ?14 WHERE id = ?15 AND rev = ?16");
        st.bind(1, m.rev)
            .bind(2, m.title)
            .bind(3, m.body)
            .bind(4, toText(m.kind))
            .bind(5, m.area)
            .bind(6, toText(m.sensitivity))
            .bind(7, toText(m.status))
            .bind(8, toText(m.provenance))
            .bind(9, m.contentHash)
            .bind(10, m.keywords)
            .bindNullable(11, m.validFrom)
            .bindNullable(12, m.validUntil)
            .bindNullable(13, m.lastConfirmedAt)
            .bind(14, m.updatedAt)
            .bind(15, m.id)
            .bind(16, previousRev);
        if (!st.run())
            return st.outcome();
        if (db.changes() != 1) {
            return Outcome::conflict(QStringLiteral("%1 changed while it was being updated").arg(m.id));
        }
        return Outcome::success();
    }

    Outcome writeRevision(const Memory &m, const Change &change)
    {
        Statement st = db.prepare("INSERT INTO revisions(memory_id, rev, snapshot, changed_by, reason, at) "
                                  "VALUES (?1, ?2, ?3, ?4, ?5, ?6)");
        st.bind(1, m.id)
            .bind(2, m.rev)
            .bind(3, compactJson(m.toJson()))
            .bind(4, change.by)
            .bindNullable(5, nullIfEmpty(change.reason))
            .bind(6, m.updatedAt);
        st.run();
        return st.outcome();
    }

    // ---- settings

    Result<QString> setting(const QString &key, const QString &fallback)
    {
        Statement st = db.prepare("SELECT value FROM settings WHERE key = ?1");
        st.bind(1, key);
        if (st.next())
            return st.text(0);
        if (st.failed())
            return st.outcome();
        return fallback;
    }

    QStringList privateAreas()
    {
        const Result<QString> stored = setting(settings::privateAreasKey(), settings::privateAreasDefault());
        // If the setting can't be read, err on the side of privacy.
        return area::parseList(stored ? *stored : settings::privateAreasDefault());
    }

    Sensitivity defaultSensitivity(const QString &areaName)
    {
        const QStringList areas = privateAreas();
        for (const QString &privateArea : areas) {
            if (area::isAtOrUnder(areaName, privateArea))
                return Sensitivity::Private;
        }
        return Sensitivity::Normal;
    }

    // ---- changes, all called inside a transaction with normalised fields

    static Result<QString> titleFor(const MemoryFields &fields, bool agent = false)
    {
        if (fields.title)
            return *fields.title;
        QString title = validation::deriveTitle(fields.body.value_or(QString()));
        if (title.isEmpty()) // the text is only list or heading markers
            title = fields.body.value_or(QString()).simplified().left(limits::DerivedTitleMax);
        if (title.isEmpty())
            return invalid(QStringLiteral("the text is empty"));
        return agent ? validation::agentHeading(title) : title;
    }

    // What `current` would look like with the patch applied. Changes nothing in the database.
    Result<Applied> applyPatch(const Memory &current, const MemoryFields &patch)
    {
        Applied applied;
        Memory &next = applied.next;
        next = current;
        if (patch.title)
            next.title = *patch.title;
        if (patch.body)
            next.body = *patch.body;
        if (patch.kind)
            next.kind = *patch.kind;
        if (patch.area)
            next.area = *patch.area;
        if (patch.keywords)
            next.keywords = *patch.keywords;
        if (patch.validFrom)
            next.validFrom = timeOrNone(patch.validFrom);
        if (patch.validUntil)
            next.validUntil = timeOrNone(patch.validUntil);
        BRAIN_TRY(validation::checkValidityWindow(next.validFrom, next.validUntil));

        if (patch.sensitivity) {
            next.sensitivity = *patch.sensitivity;
        } else if (next.area != current.area) {
            // Moving a memory into a private area makes it private. Moving it out never lowers it.
            next.sensitivity = stricter(current.sensitivity, defaultSensitivity(next.area));
        }

        applied.textChanged = next.title != current.title || next.body != current.body;
        if (applied.textChanged)
            next.contentHash = contentHash(next.title, next.body);
        applied.changed = applied.textChanged || next.kind != current.kind || next.area != current.area
                          || next.sensitivity != current.sensitivity || next.keywords != current.keywords
                          || next.validFrom != current.validFrom || next.validUntil != current.validUntil;
        return applied;
    }

    Result<Memory> createLocked(const MemoryFields &fields, const Authorship &authorship, const Change &change,
                                const std::optional<QString> &supersedesId)
    {
        if (!fields.body)
            return invalid(QStringLiteral("a memory needs text"));
        if (!fields.area)
            return invalid(QStringLiteral("a memory needs an area"));
        const Result<QString> title = titleFor(fields);
        if (!title)
            return title.outcome();

        Memory m;
        m.rev = 1;
        m.title = *title;
        m.body = *fields.body;
        m.kind = fields.kind.value_or(Kind::Fact);
        m.area = *fields.area;
        m.sensitivity = fields.sensitivity ? *fields.sensitivity : defaultSensitivity(m.area);
        m.status = MemoryStatus::Active;
        m.origin = authorship.origin;
        m.provenance = authorship.provenance;
        m.sourceAgent = authorship.sourceAgent;
        m.sourceSession = authorship.sourceSession;
        m.sourceRef = authorship.sourceRef;
        m.sourceHash = authorship.sourceHash;
        m.importBatchId = authorship.importBatchId;
        m.contentHash = contentHash(m.title, m.body);
        m.keywords = fields.keywords.value_or(QString());
        m.validFrom = timeOrNone(fields.validFrom);
        m.validUntil = timeOrNone(fields.validUntil);
        BRAIN_TRY(validation::checkValidityWindow(m.validFrom, m.validUntil));
        m.createdAt = now();
        m.updatedAt = m.createdAt;
        // "Confirmed" means the user wrote or edited this text.
        if (m.provenance == Provenance::UserConfirmed)
            m.lastConfirmedAt = m.createdAt;
        m.supersedesId = supersedesId;

        const Result<QString> id = freshId("SELECT 1 FROM memories WHERE id = ?1", QStringLiteral("m_"));
        if (!id)
            return id.outcome();
        m.id = *id;

        BRAIN_TRY(insertMemory(m));
        BRAIN_TRY(writeRevision(m, change));
        return m;
    }

    // `provenanceOnTextChange` is who vouches for the text if the title or body changes.
    Result<Memory> updateLocked(const Memory &current, const MemoryFields &patch, const Change &change,
                                Provenance provenanceOnTextChange)
    {
        const Result<Applied> applied = applyPatch(current, patch);
        if (!applied)
            return applied.outcome();
        if (!applied->changed)
            return current;

        Memory next = applied->next;
        next.rev = current.rev + 1;
        next.updatedAt = now();
        if (applied->textChanged) {
            next.provenance = provenanceOnTextChange;
            if (provenanceOnTextChange == Provenance::UserConfirmed)
                next.lastConfirmedAt = next.updatedAt;
        }
        BRAIN_TRY(updateMemory(next, current.rev));
        BRAIN_TRY(writeRevision(next, change));
        return next;
    }

    Result<Memory> setStatusLocked(const Memory &current, MemoryStatus status, const Change &change)
    {
        Memory next = current;
        next.status = status;
        next.rev = current.rev + 1;
        next.updatedAt = now();
        BRAIN_TRY(updateMemory(next, current.rev));
        BRAIN_TRY(writeRevision(next, change));
        return next;
    }

    // `floorSensitivity`: the new memory may not be less restricted than the old one or than its
    // area's default. Set for agent and import proposals; the user decides freely.
    Result<SupersedeResult> supersedeLocked(const Memory &old, const MemoryFields &draft,
                                            const Authorship &authorship, const Change &change,
                                            bool floorSensitivity)
    {
        if (old.status != MemoryStatus::Active) {
            return wrongState(QStringLiteral("%1 is %2; only an active memory can be superseded")
                                  .arg(old.id, toText(old.status)));
        }
        if (!draft.body)
            return invalid(QStringLiteral("supersede needs the new text"));

        MemoryFields fields = draft;
        if (!fields.area)
            fields.area = old.area;
        if (!fields.kind)
            fields.kind = old.kind;
        if (!fields.keywords)
            fields.keywords = old.keywords;
        const Sensitivity floor = stricter(old.sensitivity, defaultSensitivity(*fields.area));
        if (!fields.sensitivity)
            fields.sensitivity = floor;
        else if (floorSensitivity)
            fields.sensitivity = stricter(*fields.sensitivity, floor);

        const Result<Memory> created = createLocked(fields, authorship, change, old.id);
        if (!created)
            return created.outcome();

        const Change oldChange{change.by,
                               withReason(QStringLiteral("superseded by %1").arg(created->id), change.reason)};
        const Result<Memory> replaced = setStatusLocked(old, MemoryStatus::Superseded, oldChange);
        if (!replaced)
            return replaced.outcome();

        return SupersedeResult{*created, *replaced};
    }

    // ---- proposals

    Result<Proposal> loadProposal(const QString &id)
    {
        Statement st = db.prepare(BRAIN_PROPOSAL_SELECT "WHERE p.id = ?1");
        st.bind(1, id);
        if (st.next())
            return readProposal(st);
        if (st.failed())
            return st.outcome();
        return noProposal(id);
    }

    // The id of an active memory or a pending proposal with this content, or an empty string.
    Result<QString> findDuplicate(const QString &hash)
    {
        {
            Statement st = db.prepare(
                "SELECT id FROM memories WHERE content_hash = ?1 AND status = 'active' LIMIT 1");
            st.bind(1, hash);
            if (st.next())
                return st.text(0);
            if (st.failed())
                return st.outcome();
        }
        Statement st = db.prepare(
            "SELECT id FROM proposals WHERE content_hash = ?1 AND status = 'pending' LIMIT 1");
        st.bind(1, hash);
        if (st.next())
            return st.text(0);
        if (st.failed())
            return st.outcome();
        return QString();
    }

    // The `similar:<id>` flag: active memories in the same area that share most significant terms
    // with the proposed text, best first. Runs inside propose()'s transaction and only reads.
    // `excludeId` is the proposal's target, which is always similar to its own replacement.
    //
    // The flag goes back to whoever proposed, so for an agent it only ever names memories of
    // normal sensitivity: otherwise proposing guesses would reveal what the private ones say.
    // Sealed memories are never named. It is advice: any failure here just means no flag.
    QStringList findSimilar(const QString &areaName, const QString &title, const QString &body,
                            const QString &keywords, const QString &excludeId, bool includePrivate)
    {
        // PROVISIONAL, like the search thresholds. "Most": the shared terms are at least 60% of
        // the shorter text's and a third of the longer one's, and there are at least two of them.
        constexpr double kShareOfSmaller = 0.6;
        constexpr double kShareOfLarger = 0.34;
        constexpr int kMinShared = 2;
        constexpr int kMaxFlags = 3;

        const QStringList mine =
            detail::significantTerms(title + QLatin1Char('\n') + keywords + QLatin1Char('\n') + body);
        if (mine.size() < kMinShared)
            return {};
        const QSet<QString> mineSet(mine.cbegin(), mine.cend());

        SearchTuning tuning;
        tuning.maxIdentifierTerms = 0; // keyword retriever only
        Search search(db, *clock);
        search.setTuning(tuning);

        SearchRequest request;
        request.query = mine.mid(0, tuning.maxKeywordTerms).join(QLatin1Char(' '));
        request.scope = ScopeDecision::everything();
        request.areaFilter = areaName;
        request.includePrivate = includePrivate;
        request.mode = SearchMode::Explicit;
        request.limit = 20;
        const Result<QList<SearchResult>> found = search.run(request);
        if (!found)
            return {};

        struct Hit
        {
            QString id;
            double share;
        };
        QList<Hit> hits;
        for (const SearchResult &candidate : *found) {
            if (candidate.id == excludeId || candidate.area != areaName)
                continue;
            const Result<Memory> memory = load(candidate.id);
            if (!memory)
                continue;
            const QStringList theirs = detail::significantTerms(
                memory->title + QLatin1Char('\n') + memory->keywords + QLatin1Char('\n') + memory->body);
            int shared = 0;
            for (const QString &term : theirs)
                shared += mineSet.contains(term) ? 1 : 0;
            const double smaller = double(std::min(mine.size(), theirs.size()));
            const double larger = double(std::max(mine.size(), theirs.size()));
            if (shared >= kMinShared && shared >= kShareOfSmaller * smaller && shared >= kShareOfLarger * larger)
                hits << Hit{memory->id, double(shared) / larger};
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.share > b.share; });

        QStringList ids;
        for (const Hit &hit : std::as_const(hits)) {
            if (ids.size() >= kMaxFlags)
                break;
            ids << hit.id;
        }
        return ids;
    }

    Outcome insertProposal(const Proposal &p)
    {
        QJsonObject payload = p.fields.toJson();
        if (!p.reason.isEmpty())
            payload[QLatin1String("reason")] = p.reason;

        Statement st = db.prepare(
            "INSERT INTO proposals(id, action, target_id, target_rev, payload, content_hash, origin, "
            "source_agent, source_session, source_ref, source_hash, import_batch_id, flags, status, created_at) "
            "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15)");
        st.bind(1, p.id)
            .bind(2, toText(p.action))
            .bindNullable(3, p.targetId)
            .bindNullable(4, p.targetRev)
            .bind(5, compactJson(payload))
            .bindNullable(6, p.contentHash)
            .bind(7, toText(p.origin))
            .bindNullable(8, p.sourceAgent)
            .bindNullable(9, p.sourceSession)
            .bindNullable(10, p.sourceRef)
            .bindNullable(11, p.sourceHash)
            .bindNullable(12, p.importBatchId)
            .bind(13, QString::fromUtf8(
                          QJsonDocument(QJsonArray::fromStringList(p.flags)).toJson(QJsonDocument::Compact)))
            .bind(14, toText(p.status))
            .bind(15, p.createdAt);
        st.run();
        return st.outcome();
    }

    Outcome decideProposal(const QString &id, ProposalStatus status, const std::optional<QString> &resultId,
                           const QString &reason)
    {
        Statement st = db.prepare("UPDATE proposals SET status = ?1, result_memory_id = ?2, decided_at = ?3, "
                                  "decided_reason = ?4 WHERE id = ?5 AND status = 'pending'");
        st.bind(1, toText(status))
            .bindNullable(2, resultId)
            .bind(3, now())
            .bindNullable(4, nullIfEmpty(reason))
            .bind(5, id);
        if (!st.run())
            return st.outcome();
        if (db.changes() != 1)
            return wrongState(QStringLiteral("%1 is no longer pending").arg(id));
        return Outcome::success();
    }
};

// ---- Store -----------------------------------------------------------------------------------

Store::Store(Database &db, const Clock &clock) : d(std::make_unique<Private>(db, clock)) {}

Store::~Store() = default;

void Store::setIdGenerator(IdGenerator generator)
{
    d->idGenerator = generator ? std::move(generator) : IdGenerator(&ids::generate);
}

Result<Memory> Store::create(const MemoryDraft &draft, const Actor &by, const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "create a memory"));

    MemoryFields fields = draft;
    QString reason = reasonIn;
    if (fields.title && fields.title->trimmed().isEmpty())
        fields.title.reset(); // an empty title means "derive it"
    BRAIN_TRY(Private::prepare(fields, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    BRAIN_TRY(d->checkArea(fields.area));
    const Result<Memory> created = d->createLocked(fields, Authorship(), Change{by.label(), reason}, std::nullopt);
    if (!created)
        return created;
    BRAIN_TRY(tx.commit());
    return created;
}

Result<Memory> Store::update(const QString &id, int expectedRev, const MemoryPatch &patch, const Actor &by,
                             const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "change a memory"));

    MemoryFields fields = patch;
    QString reason = reasonIn;
    BRAIN_TRY(Private::prepare(fields, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> current = d->loadAtRev(id, expectedRev);
    if (!current)
        return current;
    BRAIN_TRY(d->checkArea(fields.area, current->area));
    const Result<Memory> updated =
        d->updateLocked(*current, fields, Change{by.label(), reason}, Provenance::UserConfirmed);
    if (!updated)
        return updated;
    BRAIN_TRY(tx.commit());
    return updated;
}

Result<SupersedeResult> Store::supersede(const QString &id, int expectedRev, const MemoryDraft &draft,
                                         const Actor &by, const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "supersede a memory"));

    MemoryFields fields = draft;
    QString reason = reasonIn;
    if (fields.title && fields.title->trimmed().isEmpty())
        fields.title.reset();
    BRAIN_TRY(Private::prepare(fields, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> old = d->loadAtRev(id, expectedRev);
    if (!old)
        return old.outcome();
    BRAIN_TRY(d->checkArea(fields.area, old->area));
    const Result<SupersedeResult> result =
        d->supersedeLocked(*old, fields, Authorship(), Change{by.label(), reason}, false);
    if (!result)
        return result;
    BRAIN_TRY(tx.commit());
    return result;
}

Result<Memory> Store::archive(const QString &id, int expectedRev, const Actor &by, const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "archive a memory"));

    MemoryFields none;
    QString reason = reasonIn;
    BRAIN_TRY(Private::prepare(none, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> current = d->loadAtRev(id, expectedRev);
    if (!current)
        return current;
    if (current->status != MemoryStatus::Active) {
        return wrongState(QStringLiteral("%1 is %2; only an active memory can be archived")
                              .arg(current->id, toText(current->status)));
    }
    const Result<Memory> archived =
        d->setStatusLocked(*current, MemoryStatus::Archived, Change{by.label(), reason});
    if (!archived)
        return archived;
    BRAIN_TRY(tx.commit());
    return archived;
}

Result<Memory> Store::restore(const QString &id, const Actor &by, std::optional<int> expectedRev,
                              const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "restore a memory"));

    MemoryFields none;
    QString reason = reasonIn;
    BRAIN_TRY(Private::prepare(none, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> current = d->loadAtRev(id, expectedRev);
    if (!current)
        return current;
    if (current->status != MemoryStatus::Archived && current->status != MemoryStatus::Superseded) {
        return wrongState(QStringLiteral("%1 is %2; only an archived or superseded memory can be restored")
                              .arg(current->id, toText(current->status)));
    }
    // One version of a replacement chain may be active at a time, in either direction: a
    // superseded note comes back only once every later version is inactive (as when the batch that
    // replaced it is undone), and an archived replacement only while every earlier one is inactive.
    // The whole replacement tree: up to the first version, then every branch below it.
    auto lineage = d->db.prepare(
        "WITH RECURSIVE up(id) AS (SELECT ?1 "
        "UNION SELECT m.supersedes_id FROM memories m JOIN up u ON m.id=u.id WHERE m.supersedes_id IS NOT NULL), "
        "tree(id) AS (SELECT id FROM up "
        "UNION SELECT m.id FROM memories m JOIN tree t ON m.supersedes_id=t.id) "
        "SELECT 1 FROM memories WHERE status='active' AND id<>?1 AND id IN tree LIMIT 1");
    lineage.bind(1, id);
    const bool liveVersion = lineage.next();
    BRAIN_TRY(lineage.outcome());
    if (liveVersion)
        return wrongState(QStringLiteral("%1 has another active version; archive that one first").arg(current->id));
    const Result<Memory> restored =
        d->setStatusLocked(*current, MemoryStatus::Active, Change{by.label(), reason});
    if (!restored)
        return restored;
    BRAIN_TRY(tx.commit());
    return restored;
}

Result<Memory> Store::revertTo(const QString &id, int expectedRev, int toRev, const Actor &by,
                               const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "revert a memory"));

    MemoryFields none;
    QString reason = reasonIn;
    BRAIN_TRY(Private::prepare(none, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> current = d->loadAtRev(id, expectedRev);
    if (!current)
        return current;
    const Result<QList<Revision>> revisions = history(id);
    if (!revisions)
        return revisions.outcome();
    const auto old = std::find_if(revisions->cbegin(), revisions->cend(), [&](const Revision &r) { return r.rev == toRev; });
    if (old == revisions->cend())
        return Outcome::notFound(QStringLiteral("%1 has no revision %2").arg(id).arg(toRev));
    // The earlier text comes back with the provenance it had then. Undoing an agent's edit must
    // not make the agent's original text look user-confirmed.
    const Memory &was = old->snapshot;
    MemoryFields fields;
    fields.title = was.title;
    fields.body = was.body;
    fields.kind = was.kind;
    fields.area = was.area;
    fields.sensitivity = was.sensitivity;
    fields.keywords = was.keywords;
    fields.validFrom = was.validFrom.value_or(QString());
    fields.validUntil = was.validUntil.value_or(QString());
    const Result<Memory> reverted = d->updateLocked(*current, fields, Change{by.label(), reason}, was.provenance);
    if (!reverted)
        return reverted;
    BRAIN_TRY(tx.commit());
    return reverted;
}

// ---- proposals -------------------------------------------------------------------------------

Result<Proposal> Store::propose(const ProposalRequest &request, const Actor &by)
{
    BRAIN_TRY(d->writable());

    if (by.agent.size() > 100 || by.session.size() > 200 || by.ref.size() > 1000
        || request.sourceHash.size() > 200 || request.importBatchId.size() > 100) {
        return invalid(QStringLiteral("the agent, session, source or batch identifier is too long"));
    }

    const ProposalAction action = request.action;
    const bool carriesNewMemory = action == ProposalAction::Add || action == ProposalAction::Supersede;
    // Agents and imports are held to limits the user is not.
    const bool restricted = by.kind != ActorKind::User;

    MemoryFields fields = request.fields;
    QString reason = request.reason;
    if (carriesNewMemory && fields.title && fields.title->trimmed().isEmpty())
        fields.title.reset();
    BRAIN_TRY(Private::prepare(fields, reason));

    if (restricted && fields.sensitivity == Sensitivity::Sealed)
        return notAllowed(QStringLiteral("only the user can mark a memory as sealed"));

    switch (action) {
    case ProposalAction::Add:
        if (!request.targetId.isEmpty() || request.targetRev)
            return invalid(QStringLiteral("add does not take a target"));
        if (!fields.body)
            return invalid(QStringLiteral("a memory needs text"));
        if (!fields.area)
            return invalid(QStringLiteral("a memory needs an area"));
        break;
    case ProposalAction::Update:
        if (fields.isEmpty())
            return invalid(QStringLiteral("the update changes nothing"));
        break;
    case ProposalAction::Supersede:
        if (!fields.body)
            return invalid(QStringLiteral("supersede needs the new text"));
        break;
    case ProposalAction::Forget:
        if (!fields.isEmpty())
            return invalid(QStringLiteral("forget takes only a reason"));
        break;
    }
    if (action != ProposalAction::Add && request.targetId.isEmpty())
        return invalid(QStringLiteral("%1 needs the id of a memory").arg(toText(action)));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());

    Proposal p;
    p.action = action;
    p.reason = reason;
    p.origin = by.kind == ActorKind::Agent ? Origin::Agent
               : by.kind == ActorKind::Import ? Origin::Import : Origin::User;
    p.sourceAgent = nullIfEmpty(by.agent);
    p.sourceSession = nullIfEmpty(by.session);
    p.sourceRef = nullIfEmpty(by.ref);
    p.sourceHash = nullIfEmpty(request.sourceHash);
    p.importBatchId = nullIfEmpty(request.importBatchId);
    p.status = ProposalStatus::Pending;
    p.createdAt = d->now();

    std::optional<Memory> target;
    if (action != ProposalAction::Add) {
        const Result<Memory> loaded = d->load(request.targetId);
        if (!loaded)
            return loaded.outcome();
        // Agents never learn that a sealed memory exists.
        if (restricted && loaded->sensitivity == Sensitivity::Sealed)
            return noMemory(request.targetId);
        if (loaded->status != MemoryStatus::Active) {
            return wrongState(QStringLiteral("%1 is %2; only an active memory can be changed")
                                  .arg(loaded->id, toText(loaded->status)));
        }
        if (request.targetRev && *request.targetRev != loaded->rev) {
            return Outcome::conflict(QStringLiteral("%1 is at revision %2, not %3; read it again and retry")
                                         .arg(loaded->id)
                                         .arg(loaded->rev)
                                         .arg(*request.targetRev),
                                     loaded->rev);
        }
        if (restricted && fields.sensitivity && *fields.sensitivity < loaded->sensitivity) {
            return notAllowed(QStringLiteral("%1 is %2; only the user can make it less restricted")
                                  .arg(loaded->id, toText(loaded->sensitivity)));
        }
        target = *loaded;
        p.targetId = loaded->id;
        p.targetRev = loaded->rev;
    }
    BRAIN_TRY(d->checkArea(fields.area, target ? target->area : QString()));

    // What the reviewer and the similarity check will look at.
    QString newTitle;
    QString newBody;
    QString newKeywords = fields.keywords.value_or(QString());
    QString newArea;

    switch (action) {
    case ProposalAction::Add: {
        const Result<QString> title = Private::titleFor(fields, by.kind == ActorKind::Agent);
        if (!title)
            return title.outcome();
        fields.title = *title;
        if (!fields.kind)
            fields.kind = Kind::Fact;
        // Store the sensitivity it will get, so the reviewer sees it. An agent can raise it above
        // the area's default but not go below.
        const Sensitivity byArea = d->defaultSensitivity(*fields.area);
        Sensitivity wanted = fields.sensitivity.value_or(byArea);
        // The local policy can seal a suggestion. Providers themselves cannot.
        if (restricted && !request.importBatchId.isEmpty()) {
            const bool inferImport = by.kind == ActorKind::Import && !fields.sensitivity;
            wanted = stricter(wanted, classifyPrivacy(fields, inferImport));
        }
        if (restricted)
            wanted = stricter(wanted, byArea);
        fields.sensitivity = wanted;
        newTitle = *fields.title;
        newBody = *fields.body;
        newArea = *fields.area;
        p.contentHash = contentHash(newTitle, newBody);
        break;
    }
    case ProposalAction::Update: {
        const Result<Applied> applied = d->applyPatch(*target, fields);
        if (!applied)
            return applied.outcome();
        if (!applied->changed)
            return invalid(QStringLiteral("the update changes nothing in %1").arg(target->id));
        if (applied->textChanged) {
            newTitle = applied->next.title;
            newBody = applied->next.body;
            newKeywords = applied->next.keywords;
            newArea = applied->next.area;
            p.contentHash = applied->next.contentHash;
        }
        break;
    }
    case ProposalAction::Supersede: {
        const Result<QString> title = Private::titleFor(fields, by.kind == ActorKind::Agent);
        if (!title)
            return title.outcome();
        fields.title = *title;
        newTitle = *fields.title;
        newBody = *fields.body;
        newKeywords = fields.keywords.value_or(target->keywords);
        newArea = fields.area.value_or(target->area);
        p.contentHash = contentHash(newTitle, newBody);
        break;
    }
    case ProposalAction::Forget:
        break;
    }
    p.fields = fields;

    if (carriesNewMemory) {
        const Result<QString> duplicate = d->findDuplicate(*p.contentHash);
        if (!duplicate)
            return duplicate.outcome();
        if (!duplicate->isEmpty()) {
            const bool isMemory = ids::isMemoryId(*duplicate);
            return Outcome::rejected(
                RejectReason::Duplicate,
                isMemory ? QStringLiteral("this is already stored as %1").arg(*duplicate)
                         : QStringLiteral("the same text is already waiting in the inbox as %1").arg(*duplicate),
                *duplicate);
        }
    }

    if (action == ProposalAction::Add && restricted) {
        auto same = duplicateBody(d->db, p);
        if (!same)
            return same.outcome();
        if (*same)
            return Outcome::rejected(RejectReason::Duplicate, "duplicate content");
    }

    // Flags are advice for the reviewer. They never stop a proposal.
    QStringList flagTexts;
    if (fields.title)
        flagTexts << *fields.title;
    if (fields.body)
        flagTexts << *fields.body;
    if (fields.keywords)
        flagTexts << *fields.keywords;
    if (looksLikeInstruction(flagTexts.join(QLatin1Char('\n'))))
        p.flags << flags::instructionLike();
    if (p.contentHash) {
        const QStringList similar =
            d->findSimilar(newArea, newTitle, newBody, newKeywords, target ? target->id : QString(), !restricted);
        for (const QString &id : similar)
            p.flags << flags::similarTo(id);
    }

    const Result<QString> id = d->freshId("SELECT 1 FROM proposals WHERE id = ?1", QStringLiteral("p_"));
    if (!id)
        return id.outcome();
    p.id = *id;

    BRAIN_TRY(d->insertProposal(p));
    const Result<Proposal> stored = d->loadProposal(p.id);
    if (!stored)
        return stored;
    BRAIN_TRY(tx.commit());
    return stored;
}

Result<AcceptResult> Store::accept(const QString &proposalId, const Actor &by, const MemoryFields &editsIn,
                                   const QString &decision)
{
    BRAIN_TRY(d->directWrite(by, "accept a proposal"));

    MemoryFields edits = editsIn;
    QString noReason;
    BRAIN_TRY(Private::prepare(edits, noReason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());

    const Result<Proposal> loaded = d->loadProposal(proposalId);
    if (!loaded)
        return loaded.outcome();
    const Proposal &p = *loaded;
    if (p.status != ProposalStatus::Pending)
        return wrongState(QStringLiteral("%1 was already %2").arg(p.id, toText(p.status)));

    // The edits win over what was proposed.
    MemoryFields merged = p.fields;
    if (edits.title)
        merged.title = edits.title;
    if (edits.body)
        merged.body = edits.body;
    if (edits.kind)
        merged.kind = edits.kind;
    if (edits.area)
        merged.area = edits.area;
    if (edits.sensitivity)
        merged.sensitivity = edits.sensitivity;
    if (edits.keywords)
        merged.keywords = edits.keywords;
    if (edits.validFrom)
        merged.validFrom = edits.validFrom;
    if (edits.validUntil)
        merged.validUntil = edits.validUntil;

    // The user vouches for the text only if they changed it while accepting.
    const bool textEdited = (edits.title && edits.title != p.fields.title)
                            || (edits.body && edits.body != p.fields.body);
    const bool restricted = p.origin != Origin::User;

    Authorship authorship;
    authorship.origin = p.origin;
    authorship.provenance = textEdited || p.origin == Origin::User ? Provenance::UserConfirmed
                            : p.origin == Origin::Import ? Provenance::Imported : Provenance::AgentAsserted;
    authorship.sourceAgent = p.sourceAgent;
    authorship.sourceSession = p.sourceSession;
    authorship.sourceRef = p.sourceRef;
    authorship.sourceHash = p.sourceHash;
    authorship.importBatchId = p.importBatchId;

    const Change change{textEdited ? by.label() : proposerLabel(p),
                        withReason(QStringLiteral("proposal %1").arg(p.id), p.reason)};

    std::optional<Memory> target;
    if (p.action != ProposalAction::Add) {
        const Result<Memory> current = d->load(p.targetId.value_or(QString()));
        if (!current && !current.outcome().isNotFound())
            return current.outcome();
        if (!current || !p.targetRev || current->rev != *p.targetRev) {
            // Every change bumps the revision, so this also covers "archived or superseded since".
            const int currentRev = current ? current->rev : 0;
            const QString why =
                current ? QStringLiteral("%1 changed after this was proposed (it is at revision %2, the proposal "
                                         "was made against revision %3)")
                              .arg(current->id)
                              .arg(currentRev)
                              .arg(p.targetRev.value_or(0))
                        : QStringLiteral("the memory this was proposed for no longer exists");
            BRAIN_TRY(d->decideProposal(p.id, ProposalStatus::Conflict, std::nullopt, why));
            BRAIN_TRY(tx.commit());
            return Outcome::conflict(QStringLiteral("%1 is now in conflict: %2").arg(p.id, why), currentRev);
        }
        target = *current;
    }
    // Checked again: it may have been proposed before this check, or under a rule that is gone.
    BRAIN_TRY(d->checkArea(merged.area, target ? target->area : QString()));

    AcceptResult result;
    QString decisionReason = textEdited ? QStringLiteral("accepted with edits") : QString();
    switch (p.action) {
    case ProposalAction::Add: {
        if (restricted && !edits.sensitivity && merged.area) {
            const Sensitivity byArea = d->defaultSensitivity(*merged.area);
            merged.sensitivity = stricter(merged.sensitivity.value_or(byArea), byArea);
            // Undo cannot infer the policy at acceptance from later area settings.
            if (p.importBatchId && !textEdited && merged.sensitivity != p.fields.sensitivity)
                decisionReason = areaPrivacyReason();
        }
        const Result<Memory> created = d->createLocked(merged, authorship, change, std::nullopt);
        if (!created)
            return created.outcome();
        result.memory = *created;
        break;
    }
    case ProposalAction::Update: {
        const Result<Memory> updated = d->updateLocked(*target, merged, change, authorship.provenance);
        if (!updated)
            return updated.outcome();
        result.memory = *updated;
        break;
    }
    case ProposalAction::Supersede: {
        const Result<SupersedeResult> superseded =
            d->supersedeLocked(*target, merged, authorship, change, restricted && !edits.sensitivity);
        if (!superseded)
            return superseded.outcome();
        result.memory = superseded->current;
        result.replaced = superseded->superseded;
        break;
    }
    case ProposalAction::Forget: {
        if (!edits.isEmpty())
            return invalid(QStringLiteral("a forget proposal has nothing to edit"));
        const Result<Memory> archived = d->setStatusLocked(*target, MemoryStatus::Archived, change);
        if (!archived)
            return archived.outcome();
        result.memory = *archived;
        break;
    }
    }

    if (!decision.isEmpty()) {
        if (const auto secret = SecretFilter::check(decision); !secret)
            return Outcome::rejected(RejectReason::Secret, "The decision note " + secret.reason());
        // Privacy undo matches the area-privacy reason exactly, so the attribution is kept apart.
        if (decisionReason == areaPrivacyReason())
            BRAIN_TRY(setSetting("on-behalf/" + p.id, decision));
        else
            decisionReason = decisionReason.isEmpty() ? decision : decision + "; " + decisionReason;
    }
    BRAIN_TRY(d->decideProposal(p.id, ProposalStatus::Accepted, result.memory.id, decisionReason));
    const Result<Proposal> decided = d->loadProposal(p.id);
    if (!decided)
        return decided.outcome();
    result.proposal = *decided;
    BRAIN_TRY(tx.commit());
    return result;
}

Result<Proposal> Store::reject(const QString &proposalId, const Actor &by, const QString &reasonIn)
{
    BRAIN_TRY(d->directWrite(by, "reject a proposal"));

    MemoryFields none;
    QString reason = reasonIn;
    BRAIN_TRY(Private::prepare(none, reason));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Proposal> loaded = d->loadProposal(proposalId);
    if (!loaded)
        return loaded;
    if (loaded->status != ProposalStatus::Pending)
        return wrongState(QStringLiteral("%1 was already %2").arg(loaded->id, toText(loaded->status)));

    BRAIN_TRY(d->decideProposal(loaded->id, ProposalStatus::Rejected, std::nullopt, reason));
    const Result<Proposal> decided = d->loadProposal(loaded->id);
    if (!decided)
        return decided;
    BRAIN_TRY(tx.commit());
    return decided;
}

// ---- reads -----------------------------------------------------------------------------------

Result<Memory> Store::get(const QString &id)
{
    return d->load(id);
}

Result<Memory> Store::getForAgent(const QString &id, bool allowPrivate)
{
    const Result<Memory> loaded = d->load(id);
    if (!loaded)
        return loaded;
    const auto now = d->now();
    const bool hidden = loaded->status != MemoryStatus::Active
                        || (loaded->validFrom && *loaded->validFrom > now)
                        || (loaded->validUntil && *loaded->validUntil < now)
                        || loaded->sensitivity == Sensitivity::Sealed
                        || (loaded->sensitivity == Sensitivity::Private && !allowPrivate);
    // The same answer as for an id that does not exist, so nothing can be inferred from it.
    return hidden ? Result<Memory>(noMemory(id)) : loaded;
}

Result<QList<Memory>> Store::list(const MemoryFilter &filter)
{
    Statement st = d->db.prepare(
        "SELECT " BRAIN_MEMORY_COLUMNS " FROM memories "
        "WHERE (?1 = '' OR status = ?1) "
        "AND (?2 = '' OR area = ?2 OR substr(area, 1, length(?2) + 1) = ?2 || '/') "
        "AND (?4 = 0 OR NOT EXISTS (SELECT 1 FROM documents WHERE memory_id=memories.id)) "
        "ORDER BY area, created_at, rowid LIMIT ?3");
    st.bind(1, filter.status ? toText(*filter.status) : QString())
        .bind(2, area::normalized(filter.areaPrefix))
        .bind(3, filter.limit > 0 ? filter.limit : -1)
        .bind(4, int(filter.withoutDocuments));

    QList<Memory> out;
    while (st.next()) {
        const Result<Memory> m = readMemory(st);
        if (!m)
            return m.outcome();
        out << *m;
    }
    if (st.failed())
        return st.outcome();
    return out;
}

Result<QList<Revision>> Store::history(const QString &id)
{
    const Result<Memory> memory = d->load(id);
    if (!memory)
        return memory.outcome();

    Statement st = d->db.prepare("SELECT memory_id, rev, snapshot, changed_by, reason, at FROM revisions "
                                 "WHERE memory_id = ?1 ORDER BY rev");
    st.bind(1, id);
    QList<Revision> out;
    while (st.next()) {
        Revision r;
        r.memoryId = st.text(0);
        r.rev = st.intValue(1);
        const QJsonDocument snapshot = QJsonDocument::fromJson(st.text(2).toUtf8());
        const Result<Memory> parsed = Memory::fromJson(snapshot.object());
        if (!parsed)
            return parsed.outcome();
        r.snapshot = *parsed;
        r.changedBy = st.text(3);
        r.reason = st.text(4);
        r.at = st.text(5);
        out << r;
    }
    if (st.failed())
        return st.outcome();
    return out;
}

Result<Proposal> Store::proposal(const QString &id)
{
    return d->loadProposal(id);
}

Result<QList<Proposal>> Store::proposals(const ProposalFilter &filter)
{
    Statement st = d->db.prepare(BRAIN_PROPOSAL_SELECT
                                 "WHERE (?1 = '' OR p.status = ?1) AND (?2 = '' OR p.source_agent = ?2) "
                                 "ORDER BY p.created_at, p.rowid");
    st.bind(1, filter.status ? toText(*filter.status) : QString()).bind(2, filter.agent);

    // The area lives in the JSON payload or on the target, so it is filtered here.
    const QString areaPrefix = area::normalized(filter.areaPrefix);
    QList<Proposal> out;
    while (st.next()) {
        const Result<Proposal> p = readProposal(st);
        if (!p)
            return p.outcome();
        if (!areaPrefix.isEmpty() && !area::isAtOrUnder(p->effectiveArea, areaPrefix))
            continue;
        out << *p;
        if (filter.limit > 0 && out.size() >= filter.limit)
            break;
    }
    if (st.failed())
        return st.outcome();
    return out;
}

// ---- settings and maintenance ----------------------------------------------------------------

Result<QString> Store::setting(const QString &key, const QString &fallback)
{
    return d->setting(key, fallback);
}

Outcome Store::setSetting(const QString &key, const QString &value)
{
    BRAIN_TRY(d->writable());
    if (key.trimmed().isEmpty() || key.size() > 100)
        return invalid(QStringLiteral("a setting needs a key of 1 to 100 characters"));

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    {
        Statement st = d->db.prepare("INSERT INTO settings(key, value) VALUES (?1, ?2) "
                                     "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
        st.bind(1, key).bind(2, value);
        if (!st.run())
            return st.outcome();
    }
    return tx.commit();
}

QStringList Store::privateAreas()
{
    return d->privateAreas();
}

Sensitivity Store::defaultSensitivity(const QString &areaName)
{
    return d->defaultSensitivity(area::normalized(areaName));
}

Outcome Store::rebuildSearchIndex()
{
    BRAIN_TRY(d->writable());
    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    BRAIN_TRY(d->db.exec("INSERT INTO memories_fts(memories_fts) VALUES ('rebuild')"));
    return tx.commit();
}

Outcome Store::checkSearchIndex()
{
    BRAIN_TRY(d->writable());
    // FTS5's own check, comparing the index with the memories table (rank = 1). It is written as
    // an INSERT but changes nothing.
    const Outcome checked =
        d->db.exec("INSERT INTO memories_fts(memories_fts, rank) VALUES ('integrity-check', 1)");
    if (checked || checked.isBusy())
        return checked;
    return Outcome::error(QStringLiteral("the keyword index does not match the memories (%1); "
                                         "run `brain reindex` to rebuild it")
                              .arg(checked.message()));
}

Result<QHash<QString, std::vector<float>>> Store::mapEmbeddings(const QStringList &ids, const QString &modelId)
{
    QHash<QString, std::vector<float>> vectors;
    auto st = d->db.prepare(
        "SELECT e.vector FROM embeddings e JOIN memories m ON m.id=e.memory_id "
        "WHERE e.memory_id=?1 AND e.model_id=?2 AND m.status='active' AND m.content_hash=e.content_hash");
    for (const auto &id : ids) {
        st.bind(1, id).bind(2, modelId);
        if (st.next()) {
            auto vector = embedding::decode(st.blob(0));
            if (vector && embedding::cosine(*vector, *vector))
                vectors.insert(id, std::move(*vector));
        }
        if (st.failed())
            return st.outcome();
        st.reset();
    }
    return vectors;
}

Outcome Store::putEmbedding(const QString &memoryId, const QString &modelId, const QString &contentHashAtEmbedTime,
                            const std::vector<float> &vector)
{
    BRAIN_TRY(d->writable());
    if (modelId.trimmed().isEmpty() || modelId.size() > 200)
        return invalid(QStringLiteral("an embedding needs a model id of 1 to 200 characters"));
    if (vector.empty() || vector.size() > 16384)
        return invalid(QStringLiteral("an embedding needs 1 to 16384 values"));
    for (const float value : vector) {
        if (!std::isfinite(value))
            return invalid(QStringLiteral("an embedding must not contain NaN or infinity"));
    }

    Transaction tx(d->db);
    BRAIN_TRY(tx.status());
    const Result<Memory> memory = d->load(memoryId);
    if (!memory)
        return memory.outcome();
    if (memory->contentHash != contentHashAtEmbedTime) {
        return Outcome::conflict(
            QStringLiteral("%1 changed while its embedding was being computed; the vector was dropped")
                .arg(memory->id),
            memory->rev);
    }
    {
        Statement st = d->db.prepare(
            "INSERT INTO embeddings(memory_id, model_id, content_hash, vector) VALUES (?1, ?2, ?3, ?4) "
            "ON CONFLICT(memory_id, model_id) DO UPDATE SET content_hash = excluded.content_hash, "
            "vector = excluded.vector");
        st.bind(1, memory->id).bind(2, modelId).bind(3, memory->contentHash).bindBlob(4, embedding::encode(vector));
        if (!st.run())
            return st.outcome();
    }
    return tx.commit();
}

} // namespace brain

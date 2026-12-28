#include "brain/review.h"

#include "brain/area.h"
#include "brain/database.h"
#include "brain/proposalflags.h"
#include "brain/scopes.h"
#include "brain/secretfilter.h"
#include "brain/store.h"
#include "internal_p.h"

#include <QCryptographicHash>
#include <QRegularExpression>

#include <algorithm>
#include <QSet>

namespace brain {

namespace review {
QString instructionLike() { return flags::instructionLike(); }
QString sensitive() { return QStringLiteral("sensitive"); }
QString changesYourNote() { return QStringLiteral("changes-your-note"); }
QString unusableArea() { return QStringLiteral("unusable-area"); }
QString conflictWith(const QString &id) { return QStringLiteral("conflict:") + id; }
} // namespace review

namespace {

// A claim with its values masked. Record identifiers stay as written, so "Ticket 12" and
// "Ticket 13" remain different claims rather than competing values.
struct Claim {
    QString raw, text, masked;
};

QList<Claim> claims(const QString &body)
{
    static const QRegularExpression split(R"(\n+|(?<=[.!?])\s+)");
    static const QRegularExpression token(
        R"((\b(?:number|entry|ticket|issue|task|case|step|part|chapter|agent|item|group|pr)\s+#?\d+\b|#\d+\b|\b[a-z][a-z0-9]*-\d+\b))"
        R"(|(\b\d+(?:[.:,/-]\d+)*\b|\b(?:one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|uno|dos|tres|cuatro|cinco|seis|siete|ocho|nueve|diez)\b))");
    QList<Claim> result;
    for (const auto &raw : body.split(split, Qt::SkipEmptyParts)) {
        const QString text = raw.toCaseFolded().simplified();
        QString masked;
        int at = 0, values = 0;
        for (auto it = token.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            masked += text.mid(at, m.capturedStart() - at);
            if (m.capturedStart(1) >= 0) {
                masked += m.captured();
            } else {
                masked += QLatin1Char('#');
                ++values;
            }
            at = m.capturedEnd();
        }
        masked += text.mid(at);
        // A bare "Version 2." says too little to contradict anything.
        if (values && masked.split(QLatin1Char(' '), Qt::SkipEmptyParts).size() >= 4)
            result.append({raw.simplified(), text, masked});
    }
    return result;
}

// The same sentence with only its values changed: "opens at eight" vs "opens at nine".
// Notes that merely mention different dates or numbers in different sentences are not conflicts.
std::optional<std::pair<QString, QString>> contradicts(const QList<Claim> &a, const QList<Claim> &b)
{
    for (const auto &x : a)
        for (const auto &y : b)
            if (x.masked == y.masked && x.text != y.text)
                return std::make_pair(x.raw, y.raw);
    return std::nullopt;
}

} // namespace

Result<QList<Conflict>> conflicts(Database &db, const Proposal &p)
{
    QList<Conflict> found;
    Store store(db);
    std::optional<Memory> target;
    if (p.action != ProposalAction::Add && p.targetId) {
        auto current = store.get(*p.targetId);
        if (!current && !current.outcome().isNotFound())
            return current.outcome();
        if (current)
            target = *current;
    }
    const QString area = p.fields.area.value_or(target ? target->area : p.effectiveArea);
    if (!p.fields.body || area.isEmpty())
        return found;
    const auto mine = claims(*p.fields.body);
    if (mine.isEmpty())
        return found;
    const auto together = [&](const QString &other) { return area::recalledTogether(other, area); };
    MemoryFilter filter;
    filter.status = MemoryStatus::Active;
    auto saved = store.list(filter);
    if (!saved)
        return saved.outcome();
    for (const auto &m : *saved) {
        // A replacement is meant to change its target's values.
        if (!together(m.area) || m.sensitivity == Sensitivity::Sealed || (target && m.id == target->id))
            continue;
        if (auto hit = contradicts(mine, claims(m.body)))
            found.append({m.id, false, m.title, hit->first, hit->second, m.rev});
    }
    auto pending = store.proposals();
    if (!pending)
        return pending.outcome();
    // Pending edits and replacements count too: bulk accept would otherwise save both sides.
    for (const auto &other : *pending) {
        if (other.id == p.id || !other.fields.body || !together(other.effectiveArea) ||
            other.fields.sensitivity == Sensitivity::Sealed)
            continue;
        if (auto hit = contradicts(mine, claims(*other.fields.body)))
            found.append({other.id, true, other.fields.title.value_or(QString()), hit->first, hit->second, 0});
    }
    return found;
}

Result<QList<SimilarNote>> similarNotes(Database &db, const Proposal &p)
{
    QList<SimilarNote> found;
    Store store(db);
    for (const auto &flag : p.flags) {
        const QString id = flags::similarId(flag);
        if (id.isEmpty())
            continue;
        auto m = store.get(id);
        if (!m) {
            if (m.outcome().isNotFound())
                continue;
            return m.outcome();
        }
        // The flag was set when the agent proposed; the note may have gone or been sealed since.
        if (m->status != MemoryStatus::Active || m->sensitivity == Sensitivity::Sealed)
            continue;
        found.append({m->id, m->title, m->body, m->rev});
    }
    return found;
}

QString similarCheck(const QString &proposalId, const SimilarNote &note)
{
    return QStringLiteral("%1/%2/%3").arg(proposalId, note.id).arg(note.rev);
}

// The note an edit or a replacement would change, if the suggestion still fits it. Once that note
// moves on, the suggestion can't be saved as it reads.
static Result<bool> fitsTarget(Store &store, const Proposal &p)
{
    if (p.action == ProposalAction::Add || !p.targetId)
        return true;
    const auto target = store.get(*p.targetId);
    if (!target)
        return target.outcome().isNotFound() ? Result<bool>(false) : Result<bool>(target.outcome());
    return target->status == MemoryStatus::Active && target->rev == p.targetRev.value_or(target->rev);
}

Result<std::optional<SimilarNote>> changedNote(Database &db, const Proposal &p)
{
    const std::optional<SimilarNote> none;
    if (p.action == ProposalAction::Add || !p.targetId)
        return none;
    Store store(db);
    const auto fits = fitsTarget(store, p);
    if (!fits)
        return fits.outcome();
    if (!*fits)
        return none;
    const auto target = store.get(*p.targetId);
    if (!target)
        return target.outcome();
    if (target->sensitivity == Sensitivity::Sealed)
        return none;
    const auto similar = similarNotes(db, p);
    if (!similar)
        return similar.outcome();
    if (!similar->isEmpty())
        return none;
    const auto against = conflicts(db, p);
    if (!against)
        return against.outcome();
    if (!against->isEmpty())
        return none;
    return std::optional<SimilarNote>({target->id, target->title, target->body, target->rev});
}

Result<QString> adviceReason(const QString &why, const QString &agent)
{
    constexpr int limit = 300;
    const auto reason = why.simplified();
    if (reason.isEmpty() || reason.size() > limit)
        return Outcome::rejected(RejectReason::Validation,
                                 QStringLiteral("Say why in at most %1 characters.").arg(limit));
    if (const auto check = SecretFilter::check(reason); !check)
        return Outcome::rejected(RejectReason::Secret, "The reason " + check.reason());
    // Printed and shown like the reason, and it can come from the command line.
    if (agent.isEmpty() || agent.size() > 40 || agent != agent.simplified())
        return Outcome::rejected(RejectReason::Validation, "The agent name must have 1 to 40 characters.");
    if (const auto check = SecretFilter::check(agent); !check)
        return Outcome::rejected(RejectReason::Secret, "The agent name " + check.reason());
    return reason;
}

Result<QString> suggestionStamp(Database &db)
{
    auto q = db.prepare("SELECT p.id,(SELECT t.rev FROM memories t WHERE t.id=p.target_id),"
                        "(SELECT group_concat(m.id||':'||m.rev) FROM json_each(p.flags) f "
                        "JOIN memories m ON m.id=substr(f.value,9) WHERE f.value LIKE 'similar:%') "
                        "FROM proposals p WHERE p.status='pending' ORDER BY p.id");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (q.next())
        for (int column = 0; column < 3; ++column)
            hash.addData(q.text(column).toUtf8() + '\0');
    if (q.failed())
        return q.outcome();
    return QString::fromLatin1(hash.result().toHex());
}

Result<QList<SimilarAdvice>> similarAdvice(Database &db)
{
    QList<SimilarAdvice> list;
    auto q = db.prepare("SELECT a.proposal_id,a.memory_id,a.memory_rev,a.choice,a.why,a.agent FROM similar_advice a "
                        "JOIN proposals p ON p.id=a.proposal_id AND p.status='pending' "
                        "JOIN memories m ON m.id=a.memory_id AND m.rev=a.memory_rev AND m.status='active' "
                        "WHERE p.target_id IS NULL OR EXISTS(SELECT 1 FROM memories t WHERE t.id=p.target_id "
                        "AND t.status='active' AND t.rev=coalesce(p.target_rev,t.rev)) "
                        "ORDER BY a.proposal_id,a.memory_id");
    while (q.next())
        list.append({similarCheck(q.text(0), {q.text(1), {}, {}, q.intValue(2)}), q.text(3), q.text(4), q.text(5)});
    if (q.failed())
        return q.outcome();
    return list;
}

Outcome adviseSimilar(Database &db, const QString &check, const QString &choice, const QString &why,
                      const QString &agent)
{
    const auto reason = adviceReason(why, agent);
    if (!reason)
        return reason.outcome();
    if (choice != "replace" && choice != "both" && choice != "dismiss")
        return Outcome::rejected(RejectReason::Validation, "Choose the suggestion, the saved note or both.");
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    const auto gone = Outcome::notFound("No open suggestion has that check. It may be settled, or the saved note changed.");
    Store store(db);
    const auto proposal = store.proposal(check.section('/', 0, 0));
    if (!proposal)
        return proposal.outcome().isNotFound() ? gone : proposal.outcome();
    const auto fits = fitsTarget(store, *proposal);
    if (!fits)
        return fits.outcome();
    if (proposal->status != ProposalStatus::Pending || !*fits)
        return gone;
    const auto similar = similarNotes(db, *proposal);
    if (!similar)
        return similar.outcome();
    auto notes = *similar;
    const auto changed = changedNote(db, *proposal);
    if (!changed)
        return changed.outcome();
    if (*changed)
        notes.append(**changed);
    const auto note = std::find_if(notes.cbegin(), notes.cend(),
                                   [&](const SimilarNote &n) { return similarCheck(proposal->id, n) == check; });
    if (note == notes.cend())
        return gone;
    if (*changed && choice == "both")
        return Outcome::rejected(RejectReason::Validation, "This suggestion changes the saved note, so only one of them can stay.");
    auto q = db.prepare("INSERT OR REPLACE INTO similar_advice(proposal_id,memory_id,memory_rev,choice,why,agent) "
                        "VALUES(?1,?2,?3,?4,?5,?6)");
    if (!q.bind(1, proposal->id).bind(2, note->id).bind(3, note->rev).bind(4, choice).bind(5, *reason).bind(6, agent).run())
        return q.outcome();
    return tx.commit();
}

Result<QList<SimilarCard>> similarCards(Database &db, const std::function<bool(const QString &area)> &allows,
                                        bool allowPrivate, int *outside)
{
    QList<SimilarCard> cards;
    Store store(db);
    const auto pending = store.proposals();
    if (!pending)
        return pending.outcome();
    const auto advice = similarAdvice(db);
    if (!advice)
        return advice.outcome();
    for (const auto &p : *pending) {
        const auto similar = similarNotes(db, p);
        if (!similar)
            return similar.outcome();
        auto notes = *similar;
        const auto changed = changedNote(db, p);
        if (!changed)
            return changed.outcome();
        if (*changed)
            notes.append(**changed);
        if (notes.isEmpty())
            continue;
        const auto reasons = reviewReasons(db, p);
        if (!reasons)
            return reasons.outcome();
        bool readable = allows(p.effectiveArea) && p.fields.sensitivity != Sensitivity::Sealed &&
                        (allowPrivate || !reasons->contains(review::sensitive()));
        // An edit says something about the note it changes, which can belong to another project.
        if (p.action != ProposalAction::Add && p.targetId) {
            const auto target = store.getForAgent(*p.targetId, allowPrivate);
            if (!target && !target.outcome().isNotFound())
                return target.outcome();
            readable = readable && target && allows(target->area);
        }
        const auto fits = fitsTarget(store, p);
        if (!fits)
            return fits.outcome();
        for (const auto &n : notes) {
            if (reasons->contains(review::conflictWith(n.id)))
                continue;
            const auto note = store.getForAgent(n.id, allowPrivate);
            if (!note && !note.outcome().isNotFound())
                return note.outcome();
            if (!readable || !note || !allows(note->area)) {
                if (outside)
                    ++*outside;
                continue;
            }
            if (!*fits)
                continue;
            SimilarCard card{p, n, note->area, similarCheck(p.id, n), {}};
            for (const auto &a : *advice)
                if (a.check == card.check)
                    card.advice = a;
            cards.append(card);
        }
    }
    return cards;
}

Result<QStringList> resolveConflict(Database &db, const QString &proposalId, const QString &otherId,
                                    const QString &choice, int otherRev)
{
    if (choice != "replace" && choice != "both" && choice != "dismiss")
        return Outcome::rejected(RejectReason::Validation, "Choose replace, both or dismiss.");
    Transaction tx(db);
    BRAIN_TRY(tx.status());
    Store store(db);
    QStringList saved;
    if (choice == "dismiss") {
        BRAIN_TRY(store.reject(proposalId, Actor::user(), "Dismissed in a conflict").outcome());
        BRAIN_TRY(tx.commit());
        return saved;
    }
    // The card may be stale: the other note can have changed, been sealed or gone since it loaded.
    auto proposal = store.proposal(proposalId);
    if (!proposal)
        return proposal.outcome();
    auto found = conflicts(db, *proposal);
    if (!found)
        return found.outcome();
    const auto still = std::find_if(found->cbegin(), found->cend(), [&](const Conflict &c) {
        return c.otherId == otherId && (c.otherPending || c.otherRev == otherRev);
    });
    bool otherPending = false;
    if (still != found->cend()) {
        otherPending = still->otherPending;
    } else {
        auto similar = similarNotes(db, *proposal);
        if (!similar)
            return similar.outcome();
        const bool holds = std::any_of(similar->cbegin(), similar->cend(), [&](const SimilarNote &s) {
            return s.id == otherId && s.rev == otherRev;
        });
        if (!holds)
            return Outcome::conflict("These notes changed. Refresh Activity before deciding.");
    }

    auto accepted = store.accept(proposalId, Actor::user());
    if (!accepted)
        return accepted.outcome();
    saved << accepted->memory.id;
    if (choice == "both" && otherPending) {
        // The card shows only the contradicting sentence, so the other suggestion is saved with
        // it only when nothing else in it needs the user's own decision.
        auto other = store.proposal(otherId);
        if (!other)
            return other.outcome();
        auto reasons = reviewReasons(db, *other);
        if (!reasons)
            return reasons.outcome();
        const bool onlyConflicts = std::all_of(reasons->cbegin(), reasons->cend(),
                                               [](const QString &r) { return r.startsWith("conflict:"); });
        if (onlyConflicts) {
            auto both = store.accept(otherId, Actor::user());
            if (!both)
                return both.outcome();
            saved << both->memory.id;
        }
    } else if (choice == "replace") {
        const QString why = "Replaced by " + accepted->memory.id;
        if (otherPending) {
            BRAIN_TRY(store.reject(otherId, Actor::user(), why).outcome());
        } else {
            auto archived = store.archive(otherId, otherRev, Actor::user(), why);
            if (!archived)
                return archived.outcome();
            // Undoing this save's batch brings the old note back.
            BRAIN_TRY(store.setSetting("conflict-replaced/" + proposalId,
                                       otherId + ":" + QString::number(archived->rev)));
        }
    }
    BRAIN_TRY(tx.commit());
    return saved;
}

Result<QStringList> reviewReasons(Database &db, const Proposal &p)
{
    QStringList reasons;
    if (p.flags.contains(flags::instructionLike()))
        reasons << review::instructionLike();

    Store store(db);
    std::optional<Memory> target;
    if (p.action != ProposalAction::Add && p.targetId) {
        auto current = store.get(*p.targetId);
        if (!current && !current.outcome().isNotFound())
            return current.outcome();
        if (current)
            target = *current;
    }

    const QString area = p.fields.area.value_or(target ? target->area : p.effectiveArea);
    // Private areas make an accepted add private even when the agent asked for normal.
    const bool privateArea = !area.isEmpty() && store.defaultSensitivity(area) != Sensitivity::Normal;
    const bool privateText = p.fields.sensitivity && *p.fields.sensitivity != Sensitivity::Normal;
    // Accepting applies the area floor to adds, replacements and moves into a private area.
    const bool floored = p.action == ProposalAction::Add || p.action == ProposalAction::Supersede ||
                         (p.action == ProposalAction::Update && p.fields.area && target && *p.fields.area != target->area);
    if (privateText || (floored && privateArea) || (target && target->sensitivity != Sensitivity::Normal))
        reasons << review::sensitive();

    if (target && (target->origin == Origin::User || target->provenance == Provenance::UserConfirmed))
        reasons << review::changesYourNote();

    // Older suggestions may name such an area. Holding them keeps one from failing a whole group.
    if (p.fields.area && (!target || *p.fields.area != target->area)) {
        const auto usable = Scopes(db).checkArea(*p.fields.area);
        if (usable.isRejected())
            reasons << review::unusableArea();
        else if (!usable)
            return usable;
    }

    auto found = conflicts(db, p);
    if (!found)
        return found.outcome();
    for (const auto &c : *found)
        reasons << review::conflictWith(c.otherId);
    return reasons;
}

} // namespace brain

#include "brain/review.h"

#include "brain/database.h"
#include "brain/proposalflags.h"
#include "brain/store.h"
#include "internal_p.h"

#include <QRegularExpression>

#include <algorithm>
#include <QSet>

namespace brain {

namespace review {
QString instructionLike() { return flags::instructionLike(); }
QString sensitive() { return QStringLiteral("sensitive"); }
QString changesYourNote() { return QStringLiteral("changes-your-note"); }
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
    // Notes that can be recalled together: one project (including its sub-areas, which recall under
    // the parent), or a project and the global areas.
    const auto within = [](const QString &a, const QString &b) { return a == b || a.startsWith(b + "/"); };
    const auto together = [&](const QString &other) {
        return within(other, area) || within(area, other) || !other.startsWith(QLatin1String("project/")) ||
               !area.startsWith(QLatin1String("project/"));
    };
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

    auto found = conflicts(db, p);
    if (!found)
        return found.outcome();
    for (const auto &c : *found)
        reasons << review::conflictWith(c.otherId);
    return reasons;
}

} // namespace brain

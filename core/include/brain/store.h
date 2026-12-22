#pragma once

#include "brain/clock.h"
#include "brain/database.h"
#include "brain/ids.h"
#include "brain/result.h"
#include "brain/types.h"
#include <QHash>
#include <QStringList>

#include <memory>
#include <optional>
#include <vector>

namespace brain {

struct SupersedeResult
{
    Memory current;    // the new memory; its supersedesId is the old one's id
    Memory superseded; // the old memory, now with status superseded
};

struct AcceptResult
{
    Proposal proposal;              // now accepted
    Memory memory;                  // the memory that was created or changed
    std::optional<Memory> replaced; // supersede only: the old memory
};

struct MemoryFilter
{
    std::optional<MemoryStatus> status; // unset: every status
    QString areaPrefix;                 // this area and everything under it; empty: every area
    int limit = 0;                      // 0: no limit
    bool withoutDocuments = false;
};

struct ProposalFilter
{
    std::optional<ProposalStatus> status = ProposalStatus::Pending; // unset: every status
    QString areaPrefix; // matches Proposal::effectiveArea
    QString agent;      // exact source_agent; empty: any
    int limit = 0;
};

namespace settings {
// Comma-separated areas whose memories are private unless stated otherwise.
inline QString privateAreasKey() { return QStringLiteral("private_areas"); }
inline QString privateAreasDefault() { return QStringLiteral("health,money,people"); }
} // namespace settings

// Memories, their history and the inbox of proposals.
//
// Every write runs in one BEGIN IMMEDIATE transaction: it happens completely or not at all, and
// two connections can't interleave. Nothing is ever deleted. No function throws; each returns
// what happened:
//   Ok        with the new state,
//   NotFound  no such memory or proposal,
//   Conflict  the expected revision is no longer current (currentRev() says which is),
//   Rejected  validation, secret, duplicate, not allowed or wrong state (rejectReason() says which),
//   Busy      another writer held the database past the busy timeout; nothing changed, retry,
//   Error     anything else; nothing changed.
//
// A Store uses the Database it is given and must not outlive it. One Store per connection, one
// connection per thread. The reads also work on a read-only Database; the writes then fail.
class Store
{
public:
    explicit Store(Database &db, const Clock &clock = SystemClock::instance());
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;

    // ---- Direct changes. Only a User actor may make them; anyone else is Rejected/NotAllowed.

    // Needs body and area. Title, kind and sensitivity get defaults (see MemoryFields).
    Result<Memory> create(const MemoryDraft &draft, const Actor &by, const QString &reason = {});

    // Changes the fields that are set in the patch, on a memory in any status. A patch that changes
    // nothing is Ok and leaves the revision alone. Changing the title or body makes the memory
    // user-confirmed; moving it into a private area makes it private unless the patch says otherwise.
    Result<Memory> update(const QString &id, int expectedRev, const MemoryPatch &patch, const Actor &by,
                          const QString &reason = {});

    // Replaces an active memory with a new one. Needs body; area, kind, keywords and sensitivity
    // carry over from the old memory unless the draft sets them.
    Result<SupersedeResult> supersede(const QString &id, int expectedRev, const MemoryDraft &draft,
                                      const Actor &by, const QString &reason = {});

    // active -> archived.
    Result<Memory> archive(const QString &id, int expectedRev, const Actor &by, const QString &reason = {});

    // archived or superseded -> active, unless another version of its replacement chain is
    // active. The revision check is optional here.
    Result<Memory> restore(const QString &id, const Actor &by, std::optional<int> expectedRev = {},
                           const QString &reason = {});

    // Puts back the fields and provenance a memory had at revision `toRev`, as a new revision.
    // Used to undo an accepted edit without making the old text look user-confirmed.
    Result<Memory> revertTo(const QString &id, int expectedRev, int toRev, const Actor &by,
                            const QString &reason = {});

    // ---- Proposals. This is the only way an agent or an import changes anything.

    // Validates, runs the secret filter, computes the flags and stores the proposal as pending.
    // No memory changes until a user accepts it.
    Result<Proposal> propose(const ProposalRequest &request, const Actor &by);

    // Applies a pending proposal. `edits` override the proposed fields. If the target's revision
    // moved since the proposal was made, the proposal becomes `conflict`, nothing else changes and
    // the result is Conflict. The resulting text is agent-asserted (or imported), or user-confirmed
    // if the edits changed the title or body. A rejected accept (bad edits) leaves it pending.
    // `decision` is recorded as the decided reason, e.g. who authorized an agent's accept.
    Result<AcceptResult> accept(const QString &proposalId, const Actor &by, const MemoryFields &edits = {},
                                const QString &decision = {});

    Result<Proposal> reject(const QString &proposalId, const Actor &by, const QString &reason = {});

    // ---- Reads.

    // Everything, sealed and private included. For the window and for user commands.
    Result<Memory> get(const QString &id);
    // Agent lookup follows search visibility. Inactive, out-of-date, sealed and
    // disallowed private memories are indistinguishable from missing IDs.
    Result<Memory> getForAgent(const QString &id, bool allowPrivate);
    Result<QList<Memory>> list(const MemoryFilter &filter = {});
    // Oldest first: revision 1 is the memory as it was created.
    Result<QList<Revision>> history(const QString &id);

    Result<Proposal> proposal(const QString &id);
    // Oldest first.
    Result<QList<Proposal>> proposals(const ProposalFilter &filter = {});

    // ---- Settings.

    Result<QString> setting(const QString &key, const QString &fallback = {});
    Outcome setSetting(const QString &key, const QString &value);

    // The areas from settings.private_areas (default health, money, people).
    QStringList privateAreas();
    // private when the area is at or under a private area, else normal.
    Sensitivity defaultSensitivity(const QString &area);

    // ---- Maintenance.

    // Rebuilds the keyword index from the memories table (`brain reindex`).
    Outcome rebuildSearchIndex();
    // Ok when the keyword index matches the memories table; Error when it needs a rebuild.
    // Needs a read-write Database (FTS5 runs its check as a write that changes nothing).
    Outcome checkSearchIndex();

    // Stores the vector a model computed for a memory, replacing an older one from the same
    // model. `contentHashAtEmbedTime` is the memory's contentHash when the text was read: if the
    // text changed since, nothing is stored and the result is Conflict. Embeddings are computed
    // outside any transaction, so this is how a stale one is dropped.
    Outcome putEmbedding(const QString &memoryId, const QString &modelId, const QString &contentHashAtEmbedTime,
                         const std::vector<float> &vector);

    // Owner's local visualization only. Includes private and sealed notes.
    Result<QHash<QString, std::vector<float>>> mapEmbeddings(const QStringList &ids, const QString &modelId);

    // For tests: replaces the id generator, e.g. to force collisions.
    void setIdGenerator(IdGenerator generator);

private:
    class Private;
    std::unique_ptr<Private> d;
};

} // namespace brain

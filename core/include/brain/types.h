#pragma once

#include "brain/result.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace brain {

// ---- Closed sets -----------------------------------------------------------------------------

enum class Kind { Fact, Preference, Decision, Procedure, Person, Event, Reference };

// Ordered: a higher value is more restricted.
enum class Sensitivity { Normal = 0, Private = 1, Sealed = 2 };

enum class MemoryStatus { Active, Archived, Superseded };
enum class Origin { User, Agent, Import };
enum class Provenance { UserConfirmed, AgentAsserted, Imported };
enum class ProposalAction { Add, Update, Supersede, Forget };
enum class ProposalStatus { Pending, Accepted, Rejected, Conflict };
enum class ActorKind { User, Agent, Import };

// The stored spelling: fact, user-confirmed, pending, ...
// Named toText, not toString: Qt Test looks up toString() on compared values and expects a char *.
QString toText(Kind value);
QString toText(Sensitivity value);
QString toText(MemoryStatus value);
QString toText(Origin value);
QString toText(Provenance value);
QString toText(ProposalAction value);
QString toText(ProposalStatus value);
QString toText(ActorKind value);

// Parse user or agent input. Unknown text is a Rejected/Validation outcome that lists the allowed values.
Result<Kind> parseKind(const QString &text);
Result<Sensitivity> parseSensitivity(const QString &text);
Result<MemoryStatus> parseMemoryStatus(const QString &text);
Result<Origin> parseOrigin(const QString &text);
Result<Provenance> parseProvenance(const QString &text);
Result<ProposalAction> parseProposalAction(const QString &text);
Result<ProposalStatus> parseProposalStatus(const QString &text);

namespace limits {
constexpr int TitleMax = 200;        // characters
constexpr int DerivedTitleMax = 80;  // a title taken from the first line of the body
constexpr int BodyMax = 20000;
constexpr int AreaMax = 120;
constexpr int KeywordsMax = 500;
constexpr int ReasonMax = 500;
} // namespace limits

// ---- Who is acting ---------------------------------------------------------------------------

// Only a User actor may change memories directly. Agents and imports create proposals.
struct Actor
{
    ActorKind kind = ActorKind::User;
    QString agent;   // "claude", "codex", "cli", ...
    QString session; // the agent's session id, if known
    QString ref;     // where this came from: a file, a transcript position, ...

    static Actor user();
    static Actor forAgent(const QString &agent, const QString &session = {}, const QString &ref = {});
    static Actor forImport(const QString &ref = {}, const QString &agent = {});

    // "user", "agent:claude", "import". Recorded as revisions.changed_by.
    QString label() const;
};

// ---- Memories --------------------------------------------------------------------------------

// One row of `memories`. Times are ISO 8601 UTC strings (see clock.h); nullable columns are optionals.
struct Memory
{
    QString id;
    int rev = 0;
    QString title;
    QString body;
    Kind kind = Kind::Fact;
    QString area;
    Sensitivity sensitivity = Sensitivity::Normal;
    MemoryStatus status = MemoryStatus::Active;
    Origin origin = Origin::User;
    Provenance provenance = Provenance::UserConfirmed;
    std::optional<QString> sourceAgent;
    std::optional<QString> sourceSession;
    std::optional<QString> sourceRef;
    std::optional<QString> sourceHash;
    std::optional<QString> importBatchId;
    QString contentHash;
    QString keywords; // "a, b, c"
    std::optional<QString> validFrom;
    std::optional<QString> validUntil;
    std::optional<QString> lastConfirmedAt;
    QString createdAt;
    QString updatedAt;
    std::optional<QString> supersedesId;

    // Old agent saves may only have a clipped preview for a title.
    QString activityTitle() const;

    // Keys are the column names. This is also the revision snapshot format.
    QJsonObject toJson() const;
    static Result<Memory> fromJson(const QJsonObject &json);
};

// The editable fields of a memory. Used as the draft for create and supersede, the patch for
// update, the payload of a proposal and the edits made while accepting one. Unset means
// "not given": a default or the existing value applies, depending on the operation.
struct MemoryFields
{
    std::optional<QString> title; // create/add/supersede: derived from the body's first line if unset
    std::optional<QString> body;
    std::optional<Kind> kind;     // create/add: fact if unset
    std::optional<QString> area;
    std::optional<Sensitivity> sensitivity; // create/add: by area if unset
    std::optional<QString> keywords;        // comma-separated
    std::optional<QString> validFrom;       // ISO 8601 UTC; on update an empty string clears it
    std::optional<QString> validUntil;

    bool isEmpty() const;

    // Keys are the column names; only the set fields are written.
    QJsonObject toJson() const;
    static Result<MemoryFields> fromJson(const QJsonObject &json);
};

using MemoryDraft = MemoryFields;
using MemoryPatch = MemoryFields;

// One row of `revisions`: the whole memory as it was at `rev`.
struct Revision
{
    QString memoryId;
    int rev = 0;
    Memory snapshot;
    QString changedBy; // Actor::label() of whoever caused the change
    QString reason;
    QString at;
};

// ---- Proposals -------------------------------------------------------------------------------

// What an agent or import asks for.
struct ProposalRequest
{
    ProposalAction action = ProposalAction::Add;
    QString targetId;             // empty for Add
    std::optional<int> targetRev; // unset: the target's revision when the proposal is made
    MemoryFields fields;          // what to create or change; must be empty for Forget
    QString reason;
    QString sourceHash;    // imports: identifies the source item, so re-imports can be detected
    QString importBatchId; // imports: the batch this belongs to
};

// One row of `proposals`.
struct Proposal
{
    QString id;
    ProposalAction action = ProposalAction::Add;
    std::optional<QString> targetId;
    std::optional<int> targetRev;
    MemoryFields fields; // from the JSON payload
    QString reason;      // from the JSON payload
    std::optional<QString> contentHash;
    Origin origin = Origin::Agent;
    std::optional<QString> sourceAgent;
    std::optional<QString> sourceSession;
    std::optional<QString> sourceRef;
    std::optional<QString> sourceHash;
    std::optional<QString> importBatchId;
    QStringList flags; // advice for the reviewer: "instruction-like", "similar:<id>"
    ProposalStatus status = ProposalStatus::Pending;
    std::optional<QString> resultMemoryId;
    QString createdAt;
    std::optional<QString> decidedAt;
    std::optional<QString> decidedReason;

    // Not a column: the proposed area, or the target's current area when the proposal doesn't
    // change it. Empty only if the target no longer exists.
    QString effectiveArea;

    QJsonObject toJson() const;
};

} // namespace brain

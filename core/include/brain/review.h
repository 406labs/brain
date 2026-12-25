#pragma once

#include <brain/result.h>
#include <brain/types.h>

#include <QList>
#include <QStringList>

namespace brain {

class Database;

namespace review {
// Why a pending proposal needs the user's own decision before it is saved. Bulk accepts skip
// these; everything else may be saved in bulk. Overlap with related notes is never a reason.
QString instructionLike(); // "instruction-like": reads as an instruction to an agent
QString sensitive();       // "sensitive": would be saved private or sealed
QString changesYourNote(); // "changes-your-note": edits, replaces or forgets a note the user wrote or confirmed
QString conflictWith(const QString &id); // "conflict:<id>": states a different value for the same claim
} // namespace review

// Empty when the proposal may be saved without the user reading it.
Result<QStringList> reviewReasons(Database &db, const Proposal &p);

// One contradiction: the sentence in this proposal and the one it contradicts in another note.
struct Conflict {
    QString otherId; // a memory id, or a proposal id when otherPending
    bool otherPending = false;
    QString otherTitle;
    QString mine, theirs;
    int otherRev = 0; // the saved note's revision when found; 0 for a pending one
};
Result<QList<Conflict>> conflicts(Database &db, const Proposal &p);

// One saved note a proposal's "similar:<id>" flag names, still active and not sealed.
struct SimilarNote {
    QString id, title, body;
    int rev = 0;
};
Result<QList<SimilarNote>> similarNotes(Database &db, const Proposal &p);

// Settles a conflict, or a similar note, as the user decided. "replace" saves the proposal and
// archives the other note (or dismisses it when pending), "both" saves the proposal and a pending
// other unless the other needs review for another reason, "dismiss" drops the proposal. otherRev
// is the saved note's revision the user saw; a changed note, or a conflict or similarity that no
// longer holds, fails with Conflict. Returns the ids of the memories saved.
Result<QStringList> resolveConflict(Database &db, const QString &proposalId, const QString &otherId,
                                    const QString &choice, int otherRev = 0);

} // namespace brain

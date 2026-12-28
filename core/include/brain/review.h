#pragma once

#include <brain/result.h>
#include <brain/types.h>

#include <QList>
#include <QStringList>

#include <functional>
#include <optional>

namespace brain {

class Database;

namespace review {
// Why a pending proposal needs the user's own decision before it is saved. Bulk accepts skip
// these; everything else may be saved in bulk. Overlap with related notes is never a reason.
QString instructionLike(); // "instruction-like": reads as an instruction to an agent
QString sensitive();       // "sensitive": would be saved private or sealed
QString changesYourNote(); // "changes-your-note": edits, replaces or forgets a note the user wrote or confirmed
QString unusableArea();    // "unusable-area": filed where folders do not recall it; saving it as is fails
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

// The saved note a pending edit, replacement or removal would change. Empty when Activity asks something
// else about the suggestion: it contradicts a value, or sits beside a similar note. Also empty once the
// note moved on, because the suggestion can't be saved then.
Result<std::optional<SimilarNote>> changedNote(Database &db, const Proposal &p);

// Names one suggestion beside one saved note as it reads now. An edit to the note changes it, so a
// late recommendation can't land on text the agent never read.
QString similarCheck(const QString &proposalId, const SimilarNote &note);

// What an agent recommends for a similar note, in resolveConflict's words. For a changed note, "replace"
// makes the change and "dismiss" leaves the note alone; "both" means nothing there. It never decides.
struct SimilarAdvice {
    QString check, choice, why, agent;
};
// Only for pending suggestions whose saved note is still the one the agent read.
Result<QList<SimilarAdvice>> similarAdvice(Database &db);
Outcome adviseSimilar(Database &db, const QString &check, const QString &choice, const QString &why,
                      const QString &agent);

struct SimilarCard {
    Proposal proposal;
    SimilarNote note;
    QString noteArea, check;
    std::optional<SimilarAdvice> advice;
};
// Every suggestion Activity shows beside a similar note or the note it changes, if both sides may be read here. The rest are
// only counted. Notes already on a conflict card are left out, as in Activity.
Result<QList<SimilarCard>> similarCards(Database &db, const std::function<bool(const QString &area)> &allows,
                                        bool allowPrivate, int *outside = nullptr);

// Changes when a suggestion arrives or is decided, or when a note it edits or resembles changes.
// Cheap enough to poll: it reads no text.
Result<QString> suggestionStamp(Database &db);

// The one-line reason for a recommendation, once it and the agent's name are safe to store and show.
Result<QString> adviceReason(const QString &why, const QString &agent);

// Settles a conflict, or a similar note, as the user decided. "replace" saves the proposal and
// archives the other note (or dismisses it when pending), "both" saves the proposal and a pending
// other unless the other needs review for another reason, "dismiss" drops the proposal. otherRev
// is the saved note's revision the user saw; a changed note, or a conflict or similarity that no
// longer holds, fails with Conflict. Returns the ids of the memories saved.
Result<QStringList> resolveConflict(Database &db, const QString &proposalId, const QString &otherId,
                                    const QString &choice, int otherRev = 0);

} // namespace brain

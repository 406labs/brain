#pragma once

#include <QList>
#include <QString>

namespace brain {

// A run of one note's text, word by word: words only this note has are `changed`. A `gap` piece
// stands for words left out of a shortened view.
struct DiffPiece {
    QString text; // the words with the whitespace that followed them
    bool changed = false;
    bool gap = false;
    bool anchor = false; // where the other note has words this one lacks
};

struct WordDiff {
    QList<DiffPiece> mine, theirs;
    bool compared = true; // false when the notes were too long to compare; nothing is marked then
};

// Marks the words each note has that the other lacks, ignoring case, surrounding punctuation and
// word order (a moved word is not marked).
WordDiff wordDiff(const QString &mine, const QString &theirs);

// The changed and anchor words with `context` words either side, other stretches replaced by gap
// pieces, so both notes open at the same place.
// With no changed words it keeps the first `context` * 4 words. Unchanged if nothing is left out.
QList<DiffPiece> aroundChanges(const QList<DiffPiece> &pieces, int context);

} // namespace brain

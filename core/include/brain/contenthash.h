#pragma once

#include <QString>

namespace brain {

// Unicode NFC, trimmed, runs of whitespace collapsed to one space, case-folded.
QString normalizeForHash(const QString &text);

// SHA-256 hex of normalise(title) + "\n" + normalise(body). Two memories that differ only in
// case, spacing or Unicode composition have the same hash.
QString contentHash(const QString &title, const QString &body);

} // namespace brain

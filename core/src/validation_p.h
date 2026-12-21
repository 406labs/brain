#pragma once

#include "brain/result.h"
#include "brain/types.h"

namespace brain::validation {

// Length in characters (code points), which is what the limits are stated in.
int length(const QString &text);

// The first non-empty line of the body without Markdown heading or list markers, cut to
// limits::DerivedTitleMax characters.
QString deriveTitle(const QString &body);
QString agentHeading(const QString &derived);

// Unix line endings, no control characters, no surrounding blank space.
QString cleanBody(const QString &raw);

// "a,  b ,,A" -> "a, b": trimmed, empty entries and case-insensitive repeats dropped.
QString normalizeKeywords(const QString &raw);

// Normalises every field that is set, in place, and rejects what is malformed or out of range.
// It does not decide which fields an operation requires.
Outcome normalize(MemoryFields &fields);

// Reason strings are stored too; keep them short and single-line.
Outcome normalizeReason(QString &reason);

// The secret filter over title, body, keywords and the reason.
Outcome checkSecrets(const MemoryFields &fields, const QString &reason);

// valid_from must not be after valid_until.
Outcome checkValidityWindow(const std::optional<QString> &from, const std::optional<QString> &until);

} // namespace brain::validation

#pragma once

#include <QString>
#include <QStringList>

namespace brain {

// Areas are lowercase paths such as `prefs`, `money/car` or `project/brain`.
// Each segment starts with a letter or digit and continues with [a-z0-9._-].
namespace area {

// Trims and lowercases. Does not validate.
QString normalized(const QString &raw);

// True for a normalised, well-formed area. Segments such as `.` and `..` are refused because
// areas become folder names on export.
bool isValid(const QString &area);

// True when `area` is `ancestor` itself or below it: money/car is at or under money; moneybox is not.
bool isAtOrUnder(const QString &area, const QString &ancestor);

// True when notes from both areas can reach the same agent: one project with its sub-areas, which
// recall under the parent, or a project and any area outside projects.
bool recalledTogether(const QString &a, const QString &b);

// True for the areas a folder can recall without any folder rule: prefs, general and project/NAME,
// with what is below them.
bool isStandard(const QString &area);

// The standard area a misspelled one most likely means: projects/x gives project/x. A project
// without a name gives project/NAME. Empty when the area does not resemble a standard one.
QString likelyStandard(const QString &area);

// Splits a comma-separated list, normalises each entry and drops the ones that are not valid areas.
QStringList parseList(const QString &commaSeparated);

} // namespace area
} // namespace brain

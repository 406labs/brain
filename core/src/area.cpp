#include "brain/area.h"

#include "brain/types.h"

namespace brain::area {

namespace {

bool isAlnum(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9');
}

bool isSegmentChar(QChar c)
{
    return isAlnum(c) || c == QLatin1Char('.') || c == QLatin1Char('_') || c == QLatin1Char('-');
}

// One letter added, dropped or changed, or two neighbours swapped.
bool isOneTypoAway(const QString &a, const QString &b)
{
    if (qAbs(a.size() - b.size()) > 1)
        return false;
    qsizetype start = 0;
    while (start < a.size() && start < b.size() && a.at(start) == b.at(start))
        ++start;
    const auto restMatches = [&](qsizetype skipA, qsizetype skipB) {
        return a.mid(start + skipA) == b.mid(start + skipB);
    };
    if (restMatches(1, 0) || restMatches(0, 1) || restMatches(1, 1))
        return true;
    return start + 1 < a.size() && start + 1 < b.size() && a.at(start) == b.at(start + 1) &&
           a.at(start + 1) == b.at(start) && restMatches(2, 2);
}

} // namespace

QString normalized(const QString &raw)
{
    return raw.trimmed().toLower();
}

bool isValid(const QString &area)
{
    if (area.isEmpty() || area.size() > limits::AreaMax)
        return false;

    bool segmentStart = true;
    for (const QChar c : area) {
        if (c == QLatin1Char('/')) {
            if (segmentStart) // empty segment: leading or doubled slash
                return false;
            segmentStart = true;
            continue;
        }
        if (segmentStart ? !isAlnum(c) : !isSegmentChar(c))
            return false;
        segmentStart = false;
    }
    return !segmentStart; // no trailing slash
}

bool isAtOrUnder(const QString &area, const QString &ancestor)
{
    if (ancestor.isEmpty() || !area.startsWith(ancestor))
        return false;
    return area.size() == ancestor.size() || area.at(ancestor.size()) == QLatin1Char('/');
}

bool recalledTogether(const QString &a, const QString &b)
{
    const QLatin1String project("project/");
    return isAtOrUnder(a, b) || isAtOrUnder(b, a) || !a.startsWith(project) || !b.startsWith(project);
}

bool isStandard(const QString &area)
{
    return isAtOrUnder(area, QStringLiteral("prefs")) || isAtOrUnder(area, QStringLiteral("general")) ||
           area.startsWith(QLatin1String("project/"));
}

QString likelyStandard(const QString &area)
{
    if (area.isEmpty() || isStandard(area))
        return QString();
    const QString top = area.section(QLatin1Char('/'), 0, 0);
    const QString rest = area.mid(top.size()); // with its slash
    if (top == QLatin1String("proj") || isOneTypoAway(top, QStringLiteral("project")))
        return QStringLiteral("project") + (rest.isEmpty() ? QStringLiteral("/NAME") : rest);
    // "prefs" is too short for a typo check: refs and press are words of their own.
    static const QStringList prefs{QStringLiteral("pref"), QStringLiteral("perfs"), QStringLiteral("prfes"),
                                   QStringLiteral("prefss"), QStringLiteral("preffs"), QStringLiteral("preference")};
    if (prefs.contains(top) || isOneTypoAway(top, QStringLiteral("preferences")))
        return QStringLiteral("prefs") + rest;
    if (isOneTypoAway(top, QStringLiteral("general")))
        return QStringLiteral("general") + rest;
    return QString();
}

QStringList parseList(const QString &commaSeparated)
{
    QStringList out;
    const QStringList parts = commaSeparated.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString a = normalized(part);
        if (isValid(a) && !out.contains(a))
            out << a;
    }
    return out;
}

} // namespace brain::area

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

#include "brain/worddiff.h"

#include <QHash>
#include <QRegularExpression>

#include <vector>

namespace brain {

namespace {

// Each piece is one word with the whitespace after it; leading whitespace is dropped.
QList<DiffPiece> words(const QString &text)
{
    QList<DiffPiece> out;
    static const QRegularExpression word(QStringLiteral("\\S+\\s*"));
    auto it = word.globalMatch(text);
    while (it.hasNext())
        out.append({it.next().captured(0), false, false, false});
    return out;
}

QString key(const QString &piece)
{
    static const QRegularExpression edges(QStringLiteral("^[^\\p{L}\\p{N}]+|[^\\p{L}\\p{N}]+$"),
                                          QRegularExpression::UseUnicodePropertiesOption);
    QString k = piece.trimmed().toCaseFolded();
    k.remove(edges);
    return k.isEmpty() ? piece.trimmed() : k;
}

// Past this many word pairs the table gets too big for an interactive view.
constexpr qsizetype kMaxCells = 1'000'000;

} // namespace

WordDiff wordDiff(const QString &mine, const QString &theirs)
{
    WordDiff d{words(mine), words(theirs), true};
    const qsizetype n = d.mine.size(), m = d.theirs.size();
    if (n * m > kMaxCells) {
        d.compared = false;
        return d;
    }
    QStringList a, b;
    for (const auto &p : d.mine)
        a << key(p.text);
    for (const auto &p : d.theirs)
        b << key(p.text);
    // Longest common subsequence of words; what falls outside it differs.
    std::vector<std::vector<int>> len(n + 1, std::vector<int>(m + 1, 0));
    for (qsizetype i = n - 1; i >= 0; --i)
        for (qsizetype j = m - 1; j >= 0; --j)
            len[i][j] = a[i] == b[j] ? len[i + 1][j + 1] + 1 : std::max(len[i + 1][j], len[i][j + 1]);
    qsizetype i = 0, j = 0;
    while (i < n && j < m) {
        if (a[i] == b[j]) {
            ++i;
            ++j;
        } else if (len[i + 1][j] >= len[i][j + 1]) {
            d.mine[i++].changed = true;
            d.theirs[j].anchor = true;
        } else {
            d.theirs[j++].changed = true;
            d.mine[i].anchor = true;
        }
    }
    for (; i < n; ++i) {
        d.mine[i].changed = true;
        if (m > 0)
            d.theirs[m - 1].anchor = true;
    }
    for (; j < m; ++j) {
        d.theirs[j].changed = true;
        if (n > 0)
            d.mine[n - 1].anchor = true;
    }
    // A word that only moved falls outside the in-order match on both sides; pair those up so
    // just the words one note lacks stay marked.
    QHash<QString, QList<qsizetype>> moved;
    for (qsizetype k = 0; k < m; ++k)
        if (d.theirs[k].changed)
            moved[b[k]].append(k);
    for (qsizetype k = 0; k < n; ++k) {
        if (!d.mine[k].changed)
            continue;
        auto spot = moved.find(a[k]);
        if (spot == moved.end() || spot->isEmpty())
            continue;
        d.mine[k].changed = false;
        d.theirs[spot->takeFirst()].changed = false;
    }
    return d;
}

QList<DiffPiece> aroundChanges(const QList<DiffPiece> &pieces, int context)
{
    const qsizetype n = pieces.size();
    std::vector<bool> keep(n, false);
    bool any = false;
    for (qsizetype i = 0; i < n; ++i)
        if (pieces[i].changed || pieces[i].anchor) {
            any = true;
            for (qsizetype k = std::max<qsizetype>(0, i - context); k <= std::min(n - 1, i + context); ++k)
                keep[k] = true;
        }
    if (!any)
        for (qsizetype k = 0; k < std::min<qsizetype>(n, qsizetype(context) * 4); ++k)
            keep[k] = true;
    QList<DiffPiece> out;
    for (qsizetype i = 0; i < n; ++i) {
        if (keep[i])
            out << pieces[i];
        else if (out.isEmpty() || !out.last().gap)
            out << DiffPiece{QStringLiteral("… "), false, true, false};
    }
    return out;
}

} // namespace brain

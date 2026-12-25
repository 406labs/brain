#include "searchterms_p.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace brain::detail {

namespace {

constexpr int kIdentifierMaxLength = 100; // longer "words" are blobs, not identifiers

bool isTokenChar(char32_t c)
{
    switch (QChar::category(c)) {
    case QChar::Letter_Uppercase:
    case QChar::Letter_Lowercase:
    case QChar::Letter_Titlecase:
    case QChar::Letter_Modifier:
    case QChar::Letter_Other:
    case QChar::Number_DecimalDigit:
    case QChar::Number_Letter:
    case QChar::Number_Other:
    case QChar::Other_PrivateUse:
        return true;
    default:
        return false;
    }
}

bool isMark(char32_t c)
{
    switch (QChar::category(c)) {
    case QChar::Mark_NonSpacing:
    case QChar::Mark_SpacingCombining:
    case QChar::Mark_Enclosing:
        return true;
    default:
        return false;
    }
}

// The code point at `i` and how many UTF-16 units it takes. A lone surrogate is returned as is.
char32_t codePointAt(QStringView text, qsizetype i, int *width)
{
    const QChar c = text.at(i);
    if (c.isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate()) {
        *width = 2;
        return QChar::surrogateToUcs4(c, text.at(i + 1));
    }
    *width = 1;
    return c.unicode();
}

int codePoints(QStringView text)
{
    int count = 0;
    for (qsizetype i = 0; i < text.size();) {
        int width = 1;
        codePointAt(text, i, &width);
        i += width;
        ++count;
    }
    return count;
}

const QSet<QString> &stopwords()
{
    static const QSet<QString> set = [] {
        // Folded forms: lowercase, no accents. Apostrophes split words, hence "s", "t", "ll"...
        static const char *const words[] = {
            // English
            "a", "about", "after", "all", "also", "am", "an", "and", "any", "are", "as", "at", "be", "been",
            "before", "being", "but", "by", "can", "could", "d", "did", "do", "does", "doing", "don", "down",
            "for", "from", "had", "has", "have", "having", "he", "her", "here", "hers", "him", "his", "how",
            "i", "if", "in", "into", "is", "it", "its", "just", "ll", "m", "me", "my", "no", "nor", "not",
            "of", "off", "on", "only", "or", "our", "ours", "out", "over", "re", "s", "she", "should", "so",
            "some", "such", "t", "than", "that", "the", "their", "them", "then", "there", "these", "they",
            "this", "those", "to", "too", "up", "ve", "very", "was", "we", "were", "what", "when", "where",
            "which", "while", "who", "whom", "why", "will", "with", "would", "you", "your", "yours",
            // Spanish
            "al", "algo", "como", "con", "cual", "cuando", "de", "del", "desde", "donde", "e", "el", "ella",
            "ellas", "ellos", "en", "entre", "era", "eran", "eres", "es", "esa", "esas", "ese", "eso",
            "esos", "esta", "estaba", "estan", "estar", "estas", "este", "esto", "estos", "estoy", "fue",
            "fueron", "ha", "han", "hasta", "hay", "la", "las", "le", "les", "lo", "los", "mas", "mi",
            "mis", "muy", "ni", "nos", "o", "os", "para", "pero", "por", "porque", "que", "quien", "se",
            "ser", "si", "sin", "sobre", "son", "soy", "su", "sus", "tambien", "te", "tu", "tus", "u",
            "un", "una", "unas", "uno", "unos", "y", "ya", "yo",
        };
        QSet<QString> out;
        for (const char *word : words)
            out.insert(QString::fromLatin1(word));
        return out;
    }();
    return set;
}

bool isEdgeQuote(QChar c)
{
    switch (c.unicode()) {
    case '"':
    case '\'':
    case '`':
    case '*':
    case 0x00AB: // «
    case 0x00BB: // »
    case 0x2018:
    case 0x2019:
    case 0x201C:
    case 0x201D:
        return true;
    default:
        return false;
    }
}

bool isLeadingNoise(QChar c)
{
    return isEdgeQuote(c) || QStringLiteral("([{<,;\u00BF\u00A1").contains(c);
}

bool isTrailingNoise(QChar c)
{
    return isEdgeQuote(c) || QStringLiteral(")]}>.,;:!?").contains(c);
}

bool isIdentifierSymbol(QChar c)
{
    return QStringLiteral("-_./:#@+").contains(c);
}

struct WordShape
{
    int letters = 0;
    int digits = 0;
    int others = 0;
    bool symbol = false;      // one of the identifier symbols
    bool allUpper = true;     // every letter is an uppercase letter
    bool allCased = true;     // every letter has a case (not CJK, Arabic, ...)
};

WordShape shapeOf(QStringView word)
{
    WordShape shape;
    for (qsizetype i = 0; i < word.size();) {
        int width = 1;
        const char32_t c = codePointAt(word, i, &width);
        i += width;
        if (QChar::isDigit(c)) {
            ++shape.digits;
        } else if (QChar::isLetter(c)) {
            ++shape.letters;
            if (!QChar::isUpper(c))
                shape.allUpper = false;
            if (!QChar::isUpper(c) && !QChar::isLower(c))
                shape.allCased = false;
        } else {
            ++shape.others;
            if (c < 0x80 && isIdentifierSymbol(QChar(ushort(c))))
                shape.symbol = true;
        }
    }
    return shape;
}

QStringView trimmedWord(QStringView word)
{
    while (!word.isEmpty() && isLeadingNoise(word.first()))
        word = word.mid(1);
    while (!word.isEmpty() && isTrailingNoise(word.last()))
        word.chop(1);
    return word;
}

// Words as a person sees them: split at white space and control characters only.
QList<QStringView> rawWords(QStringView text)
{
    QList<QStringView> out;
    qsizetype start = -1;
    for (qsizetype i = 0; i <= text.size(); ++i) {
        const bool separator = i == text.size() || text.at(i).isSpace() || text.at(i).unicode() < 0x20
                               || text.at(i).unicode() == 0x7f;
        if (separator) {
            if (start >= 0)
                out << text.mid(start, i - start);
            start = -1;
        } else if (start < 0) {
            start = i;
        }
    }
    return out;
}

void appendEllipsis(QString &text, bool front)
{
    if (front)
        text.prepend(QChar(0x2026));
    else
        text.append(QChar(0x2026));
}

} // namespace

QList<Token> tokenize(QStringView text)
{
    QList<Token> out;
    qsizetype start = -1;
    for (qsizetype i = 0; i <= text.size();) {
        int width = 1;
        bool inToken = false;
        if (i < text.size()) {
            const char32_t c = codePointAt(text, i, &width);
            inToken = isTokenChar(c) || (start >= 0 && isMark(c));
        }
        if (inToken) {
            if (start < 0)
                start = i;
        } else if (start >= 0) {
            Token token;
            token.start = start;
            token.length = i - start;
            token.folded = foldTerm(text.mid(start, i - start));
            if (!token.folded.isEmpty())
                out << token;
            start = -1;
        }
        i += width;
    }
    return out;
}

QString foldTerm(QStringView text)
{
    bool ascii = true;
    for (const QChar c : text)
        ascii = ascii && c.unicode() < 0x80;
    if (ascii)
        return text.toString().toLower();

    const QString decomposed = text.toString().normalized(QString::NormalizationForm_D);
    QString out;
    out.reserve(decomposed.size());
    for (qsizetype i = 0; i < decomposed.size();) {
        int width = 1;
        const char32_t c = codePointAt(decomposed, i, &width);
        if (!isMark(c))
            out.append(QStringView(decomposed).mid(i, width));
        i += width;
    }
    return out.toLower();
}

QString caseFold(const QString &text)
{
    return text.toCaseFolded();
}

bool isStopword(const QString &folded)
{
    return stopwords().contains(folded);
}

SearchIntent searchIntent(const QString &query, bool allowImplicit)
{
    SearchIntent intent{query, {}, {}};
    // A bare name after a preposition is tentative until we check visible projects.
    static const QRegularExpression qualifier(
        QStringLiteral(R"(\b(?:)"
                       R"((?:on|in|for|from)\s+(?:the\s+)?%1\s+(?:repo(?:sitory)?|project)\b)"
                       R"(|(?:repo|project):%1)"
                       R"(|(?:en|del|para)\s+(?:el\s+)?(?:repo(?:sitorio)?|proyecto)\s+(?:de\s+)?%1)"
                       R"(|(?:in|on|for|from|en|para)\s+%1[.?!]?\s*$))")
            .arg(R"((?:[\w.-]+/)?([\w-]+(?:\.[\w-]+)*))"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const auto match = qualifier.match(query);
    if (match.hasMatch() && (allowImplicit || match.capturedStart(4) < 0)) {
        const auto name = match.captured(match.lastCapturedIndex()).toCaseFolded();
        const auto subject = QString(query).remove(match.capturedStart(), match.capturedLength()).trimmed();
        const bool explicitName = match.capturedStart(2) >= 0;
        const bool generic = isStopword(name) || name == "current" || name == "local" || name == "another";
        if ((explicitName || !generic) && !significantTerms(subject).isEmpty()) {
            intent.project = name;
            intent.subject = subject;
            intent.implicitProject = match.capturedStart(4) >= 0;
        }
    }

    // A leading project before a named tool is tentative too. A bare "name cli" is the tool.
    static const QRegularExpression leading(
        R"(^\s*([\w.-]+)\s+[\w.-]+\s+cli\b)",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const auto prefix = leading.match(intent.subject);
    if (allowImplicit && intent.project.isEmpty() && prefix.hasMatch() && !isStopword(foldTerm(prefix.captured(1)))) {
        intent.project = prefix.captured(1).toCaseFolded();
        intent.implicitProject = true;
        intent.subject = intent.subject.mid(prefix.capturedEnd(1)).trimmed();
    }

    // The executable and the full tool name are interchangeable. "CLI" or
    // "usage" by itself is not evidence that a note is about the named tool.
    static const QRegularExpression namedCli(
        R"(\b(gh|github)\s+cli\b|^\s*([\p{L}\p{N}]+)\s+cli(?:\s+(?:usage|commands|examples|help)\b|[.?!]?\s*$))",
        QRegularExpression::CaseInsensitiveOption);
    const auto tool = namedCli.match(intent.subject);
    if (tool.hasMatch()) {
        const auto name = tool.captured(tool.lastCapturedIndex()).toCaseFolded();
        if (name == "gh" || name == "github")
            intent.toolNames = {"gh", "github cli"};
        else if (!isStopword(name))
            intent.toolNames = {name};
    }
    if (intent.toolNames.size() == 1 && intent.toolNames.first().size() > 3 && tool.capturedLength() == intent.subject.size())
        intent.subject = intent.toolNames.first() + " cli";
    return intent;
}

QList<KeywordTerm> keywordTerms(const QString &query, bool dropStopwords, int maxTerms)
{
    // "plans planes plane" is one keyword in any order: a word joins every keyword it shares a
    // form with. Counted twice, one stored word would pass for two.
    QList<KeywordTerm> out;
    const QList<Token> tokens = tokenize(query);
    for (const Token &token : tokens) {
        if (dropStopwords && isStopword(token.folded))
            continue;
        KeywordTerm term{query.mid(token.start, token.length), token.folded, wordForms(token.folded)};
        qsizetype into = -1;
        for (qsizetype i = 0; i < out.size();) {
            const bool shared = std::any_of(term.forms.cbegin(), term.forms.cend(),
                                            [&](const QString &f) { return out.at(i).forms.contains(f); });
            if (!shared) {
                ++i;
                continue;
            }
            if (into < 0) {
                into = i++;
                continue;
            }
            for (const auto &f : out.at(i).forms)
                if (!out[into].forms.contains(f))
                    out[into].forms << f;
            out.removeAt(i);
        }
        if (into >= 0) {
            for (const auto &f : term.forms)
                if (!out[into].forms.contains(f))
                    out[into].forms << f;
        } else if (out.size() < maxTerms) {
            out << term;
        }
    }
    return out;
}

QStringList wordForms(const QString &folded)
{
    QStringList out{folded};
    // Only plain words. Codes such as v2 or PIVN-899 are matched as typed.
    if (folded.size() < 3 || !std::all_of(folded.cbegin(), folded.cend(), [](QChar c) { return c.isLetter(); }))
        return out;
    // Words that end in s without being plurals of anything.
    // "windows" in these notes is nearly always the platform, not more than one window.
    static const QSet<QString> invariant{"news", "series", "species", "always", "perhaps", "sometimes", "whereas",
                                         "towards", "besides", "canvas", "atlas", "chaos", "lens", "yes", "gas",
                                         "windows"};
    const auto add = [&](const QString &form) {
        if (form.size() >= 3 && !out.contains(form) && !isStopword(form) && !invariant.contains(form))
            out << form;
    };
    const auto vowel = [](QChar c) { return QStringLiteral("aeiou").contains(c); };
    // English adds -es after these (boxes, branches). Spanish adds it after a consonant
    // (versiones, papeles), but only longer stems: "files" is not a plural of "fil".
    const auto takesEs = [&](const QString &stem) {
        return stem.endsWith(QLatin1Char('s')) || stem.endsWith(QLatin1Char('x')) || stem.endsWith(QLatin1Char('z')) ||
               stem.endsWith(QLatin1String("ch")) || stem.endsWith(QLatin1String("sh")) ||
               (stem.size() >= 4 && QStringLiteral("nrldj").contains(stem.back()));
    };
    if (folded.endsWith(QLatin1Char('s'))) {
        if (folded.endsWith(QLatin1String("ss")))
            add(folded + QLatin1String("es"));
        if (folded.endsWith(QLatin1String("ss")) || folded.endsWith(QLatin1String("us")) ||
            folded.endsWith(QLatin1String("is")) || invariant.contains(folded))
            return out;
        add(folded.chopped(1));
        if (folded.endsWith(QLatin1String("es")) && takesEs(folded.chopped(2)))
            add(folded.chopped(2));
        if (folded.endsWith(QLatin1String("ies")))
            add(folded.chopped(3) + QLatin1Char('y'));
    } else {
        if (folded.endsWith(QLatin1Char('y')) && !vowel(folded.at(folded.size() - 2)))
            add(folded.chopped(1) + QLatin1String("ies"));
        else if (!folded.endsWith(QLatin1Char('x')) && !folded.endsWith(QLatin1Char('z')) &&
                 !folded.endsWith(QLatin1String("ch")) && !folded.endsWith(QLatin1String("sh")))
            add(folded + QLatin1Char('s'));
        if (takesEs(folded))
            add(folded + QLatin1String("es"));
    }
    return out;
}

bool hasForm(const QStringList &words, const KeywordTerm &term)
{
    if (term.forms.isEmpty())
        return words.contains(term.folded);
    return std::any_of(term.forms.cbegin(), term.forms.cend(), [&](const QString &f) { return words.contains(f); });
}

QString ftsQuery(const QList<KeywordTerm> &terms, bool requireAll)
{
    QString out;
    const auto quote = [](QString text) { return '"' + text.replace(QLatin1Char('"'), QLatin1String("\"\"")) + '"'; };
    for (const KeywordTerm &term : terms) {
        if (!out.isEmpty())
            out += requireAll ? QLatin1String(" AND ") : QLatin1String(" OR ");
        if (term.forms.size() < 2) {
            out += quote(term.text);
            continue;
        }
        // Any form counts as the term: ("issues" OR "issue").
        QStringList alternatives{quote(term.text)};
        for (const auto &form : term.forms.mid(1))
            alternatives << quote(form);
        out += QLatin1Char('(') + alternatives.join(QLatin1String(" OR ")) + QLatin1Char(')');
    }
    return out;
}

QList<IdentifierTerm> identifierTerms(const QString &query, bool shortWords, int maxTerms)
{
    QList<IdentifierTerm> out;
    if (maxTerms <= 0)
        return out;

    struct Word
    {
        QStringView text;
        WordShape shape;
    };
    QList<Word> words;
    int withLetters = 0;
    int shouted = 0;
    const QList<QStringView> raw = rawWords(query);
    for (const QStringView rawWord : raw) {
        const QStringView word = trimmedWord(rawWord);
        const WordShape shape = shapeOf(word);
        if (shape.letters + shape.digits == 0)
            continue; // punctuation only
        if (shape.letters > 0) {
            ++withLetters;
            if (shape.allUpper)
                ++shouted;
        }
        words << Word{word, shape};
    }
    // A whole sentence in capitals is shouting, not a list of acronyms.
    const bool capitalsMeanSomething = !(withLetters >= 3 && shouted == withLetters);

    QSet<QString> seen;
    for (const Word &word : std::as_const(words)) {
        if (out.size() >= maxTerms)
            break;
        const WordShape &shape = word.shape;
        const int length = codePoints(word.text);
        if (length > kIdentifierMaxLength)
            continue;
        if (shape.letters == 0 && shape.others == 0 && shape.digits < 3)
            continue; // "2", "10": a small number says nothing
        if (isStopword(foldTerm(word.text)))
            continue;

        const bool capitals = capitalsMeanSomething && shape.letters >= 2 && shape.allUpper;
        const bool identifier = shape.digits > 0 || shape.symbol || capitals || (shortWords && length <= 3);
        if (!identifier)
            continue;

        IdentifierTerm term;
        term.folded = caseFold(word.text.toString());
        // A bare word or number has to stand alone: "api" must not be found inside "capital".
        // With punctuation in it, or in a script without word spacing, any occurrence counts.
        term.wholeWord = shape.others == 0 && shape.allCased;
        if (term.folded.isEmpty() || seen.contains(term.folded))
            continue;
        seen.insert(term.folded);
        out << term;
    }
    return out;
}

bool containsWord(QStringView text, QStringView term)
{
    if (term.isEmpty())
        return false;
    for (qsizetype from = 0;;) {
        const qsizetype at = text.indexOf(term, from);
        if (at < 0)
            return false;
        const qsizetype end = at + term.size();

        bool boundBefore = true;
        if (at > 0) {
            char32_t before = text.at(at - 1).unicode();
            if (text.at(at - 1).isLowSurrogate() && at > 1 && text.at(at - 2).isHighSurrogate())
                before = QChar::surrogateToUcs4(text.at(at - 2), text.at(at - 1));
            boundBefore = !QChar::isLetterOrNumber(before);
        }
        bool boundAfter = true;
        if (end < text.size()) {
            int width = 1;
            boundAfter = !QChar::isLetterOrNumber(codePointAt(text, end, &width));
        }
        if (boundBefore && boundAfter)
            return true;
        from = at + 1;
    }
}

QStringList significantTerms(const QString &text)
{
    QStringList out;
    QSet<QString> seen;
    const QList<Token> tokens = tokenize(text);
    for (const Token &token : tokens) {
        if (token.folded.size() < 2 || isStopword(token.folded) || seen.contains(token.folded))
            continue;
        seen.insert(token.folded);
        out << token.folded;
    }
    return out;
}

QString snippet(const QString &body, const QList<KeywordTerm> &terms, const QList<IdentifierTerm> &identifiers,
                int maxChars)
{
    const QString plain = body.simplified();
    if (maxChars < 20)
        maxChars = 20;
    if (plain.size() <= maxChars)
        return plain;

    // Where the best match is: an identifier if one occurs, else the stretch of text with the
    // most different query terms in it.
    qsizetype anchorStart = -1;
    qsizetype anchorEnd = -1;
    const QString folded = caseFold(plain);
    const bool sameLength = folded.size() == plain.size(); // case folding can change lengths
    if (sameLength) {
        for (const IdentifierTerm &id : identifiers) {
            const qsizetype at = folded.indexOf(id.folded);
            if (at >= 0 && (anchorStart < 0 || id.folded.size() > anchorEnd - anchorStart)) {
                anchorStart = at;
                anchorEnd = at + id.folded.size();
            }
        }
    }
    if (anchorStart < 0 && !terms.isEmpty()) {
        // Each form leads back to the keyword it came from, so "issues" finds "issue".
        QHash<QString, QString> wanted;
        for (const KeywordTerm &term : terms) {
            wanted.insert(term.folded, term.folded);
            for (const auto &form : term.forms)
                wanted.insert(form, term.folded);
        }

        QList<Token> hits;
        const QList<Token> tokens = tokenize(plain);
        for (const Token &token : tokens) {
            if (const auto it = wanted.constFind(token.folded); it != wanted.constEnd())
                hits << Token{token.start, token.length, *it};
        }
        const qsizetype span = maxChars * 3 / 4;
        int best = 0;
        for (qsizetype i = 0; i < hits.size(); ++i) {
            QSet<QString> distinct;
            qsizetype end = hits.at(i).start;
            for (qsizetype j = i; j < hits.size(); ++j) {
                const qsizetype hitEnd = hits.at(j).start + hits.at(j).length;
                if (hitEnd - hits.at(i).start > span && j > i)
                    break;
                distinct.insert(hits.at(j).folded);
                end = hitEnd;
            }
            if (distinct.size() > best) {
                best = int(distinct.size());
                anchorStart = hits.at(i).start;
                anchorEnd = end;
            }
            if (best == terms.size())
                break;
        }
    }
    if (anchorStart < 0) {
        anchorStart = 0;
        anchorEnd = 0;
    }

    // Centre the window on the match, then move its ends to word boundaries when one is near.
    const qsizetype anchorLength = std::min<qsizetype>(anchorEnd - anchorStart, maxChars);
    qsizetype start = std::max<qsizetype>(0, anchorStart - (maxChars - anchorLength) / 2);
    qsizetype end = std::min<qsizetype>(plain.size(), start + maxChars);
    start = std::max<qsizetype>(0, end - maxChars);

    const qsizetype slack = 24;
    if (start > 0) {
        const qsizetype space = plain.indexOf(QLatin1Char(' '), start);
        if (space >= 0 && space - start <= slack && space < anchorStart)
            start = space + 1;
        else if (plain.at(start).isLowSurrogate())
            ++start;
    }
    if (end < plain.size()) {
        const qsizetype space = plain.lastIndexOf(QLatin1Char(' '), end);
        if (space >= 0 && end - space <= slack && space > std::max(anchorEnd, start))
            end = space;
        else if (plain.at(end - 1).isHighSurrogate())
            --end;
    }

    QString out = plain.mid(start, end - start).trimmed();
    if (start > 0)
        appendEllipsis(out, true);
    if (end < plain.size())
        appendEllipsis(out, false);
    return out;
}

static QString matchingSnippet(const QString &body, const QList<KeywordTerm> &terms,
                               const QList<IdentifierTerm> &identifiers, int maxChars);

QString recallSnippet(const QString &body, const QList<KeywordTerm> &terms,
                      const QList<IdentifierTerm> &identifiers, int maxChars)
{
    const auto found = matchingSnippet(body, terms, identifiers, maxChars);
    // A note's best match is often its description ("Two test VMs exist"). Its "How to apply"
    // line is what the agent should do, so it comes along when the match left it out.
    static const QRegularExpression marker(R"(\*{0,2}How to apply:\*{0,2}\s*)",
                                           QRegularExpression::CaseInsensitiveOption);
    const auto at = marker.match(body);
    if (!at.hasMatch())
        return found;
    static const QRegularExpression boundary(R"((?<=[.!?])\s+|\n+)");
    auto rule = body.mid(at.capturedEnd()).split(boundary, Qt::SkipEmptyParts).value(0).simplified();
    rule.remove(QStringLiteral("**"));
    if (rule.size() < 12 || found.contains(rule.left(40)))
        return found;
    const int room = 160;
    if (rule.size() > room) {
        const auto space = rule.lastIndexOf(QLatin1Char(' '), room - 1);
        rule = rule.left(space > room / 2 ? space : room - 1);
        appendEllipsis(rule, false);
    }
    return found + QStringLiteral(" How to apply: ") + rule;
}

static QString matchingSnippet(const QString &body, const QList<KeywordTerm> &terms,
                               const QList<IdentifierTerm> &identifiers, int maxChars)
{
    const auto plain = body.simplified();
    if (plain.size() <= maxChars)
        return plain;

    // A complete sentence often contains the answer. A centred window can
    // lose its subject or a qualifier when the matching word is near the end.
    static const QRegularExpression boundary(R"((?<=[.!?])\s+|\n+)");
    QString best;
    int bestScore = -1;
    for (const auto &part : body.split(boundary, Qt::SkipEmptyParts)) {
        const auto sentence = part.simplified();
        if (sentence.isEmpty())
            continue;
        const auto words = significantTerms(sentence);
        int score = 0;
        for (const auto &term : terms)
            score += hasForm(words, term);
        // Introductions often state the policy before a longer list of steps.
        if (bestScore == -1 && score >= 2 && sentence.size() <= maxChars)
            ++score;
        const auto folded = caseFold(sentence);
        for (const auto &id : identifiers)
            // Acronyms already contribute one word. Only prioritise literal codes and paths.
            if (!id.wholeWord && folded.contains(id.folded))
                score += terms.size() + 1;
        if (score > bestScore) {
            best = sentence;
            bestScore = score;
        }
    }
    if (bestScore > 0 && best.size() <= maxChars && best.size() >= 25)
        return best;
    // Allow room for both ellipses without clipping a final word in the hook.
    return snippet(bestScore > 0 && best.size() > maxChars ? best : body, terms, identifiers, maxChars - 2);
}

} // namespace brain::detail

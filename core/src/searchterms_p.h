#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// How a query or a text is cut into terms. Internal to brain-core.
namespace brain::detail {

struct Token
{
    qsizetype start = 0;  // position in the text
    qsizetype length = 0;
    QString folded;       // lowercase, without diacritics
};

// Splits the way FTS5's unicode61 tokenizer does: a token is a run of letters, digits and
// private-use characters, and combining marks stay inside the token they follow.
QList<Token> tokenize(QStringView text);

// Lowercase without diacritics. Close to what the keyword index stores; used to compare terms,
// never to build what is sent to FTS5.
QString foldTerm(QStringView text);

// The folding the identifier retriever uses on both sides: Unicode case folding and nothing else.
// The SQL function brain_fold() is this.
QString caseFold(const QString &text);

// A small English and Spanish list, matched on the folded form.
bool isStopword(const QString &folded);

struct SearchIntent
{
    QString subject;
    QString project;
    QStringList toolNames;
    bool implicitProject = false;
};

SearchIntent searchIntent(const QString &query, bool allowImplicit = true);

struct KeywordTerm
{
    QString text;   // as typed; FTS5 folds it the same way it folded the index
    QString folded;
    QStringList forms; // folded singular and plural forms, `folded` first; empty means just `folded`
};

// The folded forms a word may take in a note: "issues" -> issues, issue; "priority" -> priority,
// priorities; "versión" -> version, versions, versiones. Forms that are stopwords are left out.
QStringList wordForms(const QString &folded);

// Whether any form of `term` is among `words`.
bool hasForm(const QStringList &words, const KeywordTerm &term);

// The distinct terms of a query, in order, at most `maxTerms`.
QList<KeywordTerm> keywordTerms(const QString &query, bool dropStopwords, int maxTerms);

// "a" OR "b": every term is an FTS5 string, so nothing in it is read as query syntax.
QString ftsQuery(const QList<KeywordTerm> &terms, bool requireAll = false);

struct IdentifierTerm
{
    QString folded;         // case-folded, to be found literally
    bool wholeWord = false; // must not be glued to other letters or digits
};

// The words of a query that look like identifiers rather than prose: they contain a digit or one
// of - _ . / : # @ +, or are written in capitals, or (if `shortWords`) have three characters or
// fewer. Stopwords and one- or two-digit numbers never count.
QList<IdentifierTerm> identifierTerms(const QString &query, bool shortWords, int maxTerms);

// True when `term` occurs in `text` with no letter or digit directly before or after it.
bool containsWord(QStringView text, QStringView term);

// The distinct folded terms of a text that carry meaning: no stopwords, no single characters.
QStringList significantTerms(const QString &text);

// About `maxChars` characters of `body` around the best match, on one line.
QString snippet(const QString &body, const QList<KeywordTerm> &terms, const QList<IdentifierTerm> &identifiers,
                int maxChars);
QString recallSnippet(const QString &body, const QList<KeywordTerm> &terms,
                      const QList<IdentifierTerm> &identifiers, int maxChars);

} // namespace brain::detail

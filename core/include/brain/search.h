#pragma once

#include "brain/clock.h"
#include "brain/database.h"
#include "brain/embedder.h"
#include "brain/result.h"
#include "brain/scopes.h"
#include "brain/types.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace brain {

enum class SearchMode {
    Explicit,  // someone asked: `brain search`, the window
    Injection, // nobody asked: a hook adding context to a prompt. Stricter.
};

struct ModeValue
{
    double explicitSearch = 0.0;
    double injection = 0.0;
    double of(SearchMode mode) const { return mode == SearchMode::Injection ? injection : explicitSearch; }
};

struct ModeSwitch
{
    bool explicitSearch = false;
    bool injection = false;
    bool of(SearchMode mode) const { return mode == SearchMode::Injection ? injection : explicitSearch; }
};

// Every number the ranking depends on, in one place.
//
// Provisional. Local bilingual recall probes cover a single library and model.
// Recheck these cutoffs across collections before treating them as calibrated.
struct SearchTuning
{
    // A keyword hit makes a memory eligible when its BM25 score is at least this. Scores are
    // positive, higher is better, and depend on the size of the collection: with a handful of
    // memories they are close to zero, so in Injection mode a young database injects little.
    ModeValue bm25Threshold{0.0, 1.5};
    // A vector hit makes a memory eligible when its cosine similarity is at least this.
    ModeValue cosineThreshold{0.30, 0.55};
    // Whether a plain word of three characters or fewer counts as an identifier.
    ModeSwitch shortWordsExact{true, false};

    // BM25 column weights: title and keywords count for more than the body.
    double titleWeight = 4.0;
    double keywordsWeight = 3.0;
    double bodyWeight = 1.0;

    // Keep semantic neighbors within this cosine distance of the best match.
    double semanticWindow = 2.0;
    // Interactive retrieval can abstain. Internal duplicate checks need broad candidates.
    bool focused = false;
    bool requireTwoKeywords = false; // suppress incidental matches in long prompts
    int rrfK = 60;             // reciprocal rank fusion constant
    int candidateLimit = 100;  // how many rows each retriever may return
    int maxKeywordTerms = 64;  // distinct terms taken from the query, in order
    int maxIdentifierTerms = 16;
    int snippetChars = 200;
    // How long the embedder may take for the query.
    ModeValue embedTimeoutMs{2000, 40};
};

struct SearchRequest
{
    QString query;
    // What the caller may see. The default allows nothing; ScopeDecision::everything() is for
    // the window and for user commands.
    ScopeDecision scope;
    QString areaFilter;          // optional: only this area and everything under it
    bool includePrivate = false; // also needs scope.allowPrivate
    bool includeSealed = false;  // the window only. The CLI never sets it.
    SearchMode mode = SearchMode::Explicit;
    int limit = 10;              // 1 to 200; anything else means 10
    QDateTime now;               // for the validity window; invalid means the clock's time
};

// Why a memory was returned.
struct SearchEvidence
{
    std::optional<double> bm25;   // keyword score, positive, higher is better
    bool exact = false;           // an identifier from the query appears in it literally
    int exactTerms = 0;           // how many of the query's identifiers do
    QStringList matchedTerms;     // literal evidence for explicit searches
    std::optional<double> cosine; // similarity to the query, when a current vector exists
};

struct SearchResult
{
    QString id;
    int rev = 0;
    QString title;
    QString snippet; // about 200 characters of the body around the best match, plain text
    QString area;
    Kind kind = Kind::Fact;
    Sensitivity sensitivity = Sensitivity::Normal;
    Provenance provenance = Provenance::UserConfirmed;
    std::optional<QString> lastConfirmedAt;
    QString updatedAt;
    SearchEvidence evidence;
    double score = 0.0; // the fused rank score the results are ordered by
};

// Finds memories for a query.
//
// The filter comes first and is part of every retriever's SQL: only active memories, valid now,
// of an allowed sensitivity, in an allowed area. Nothing outside that set is ever looked at.
// Three retrievers then propose candidates: keywords (FTS5 with every term quoted), identifiers
// matched literally, and vectors. A candidate must pass the gate (an identifier hit, or a keyword
// or vector score above the mode's threshold) and the survivors are ordered by reciprocal rank
// fusion.
//
// Works on a read-only or a read-write Database. Never throws; a query without usable terms
// returns an empty list.
// A prompt read the way keyword search reads it: its meaningful words (no stopwords, no one- or
// two-digit numbers) and, apart, its identifiers such as PIVN-899 or #192.
struct PromptTerms
{
    QStringList words;
    QStringList identifiers;
};
PromptTerms promptTerms(const QString &text);

class Search
{
public:
    explicit Search(Database &db, const Clock &clock = SystemClock::instance());

    // Not owned; must outlive the Search. Null (the default) turns the vector retriever off.
    void setEmbedder(Embedder *embedder) { m_embedder = embedder; }
    void setTuning(const SearchTuning &tuning) { m_tuning = tuning; }
    const SearchTuning &tuning() const { return m_tuning; }

    Result<QList<SearchResult>> run(const SearchRequest &request);

private:
    Database &m_db;
    const Clock *m_clock;
    Embedder *m_embedder = nullptr;
    SearchTuning m_tuning;
};

} // namespace brain

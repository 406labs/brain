#include "brain/search.h"

#include "brain/area.h"
#include "searchterms_p.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace brain {

// ---- Embedder and vectors --------------------------------------------------------------------

Embedder::~Embedder() = default;

namespace embedding {

QByteArray encode(const std::vector<float> &vector)
{
    QByteArray blob;
    blob.resize(qsizetype(vector.size() * sizeof(float)));
    char *out = blob.data();
    for (const float value : vector) {
        quint32 bits;
        std::memcpy(&bits, &value, sizeof bits);
        qToLittleEndian(bits, out);
        out += sizeof bits;
    }
    return blob;
}

std::optional<std::vector<float>> decode(const QByteArray &blob)
{
    if (blob.isEmpty() || blob.size() % qsizetype(sizeof(float)) != 0)
        return std::nullopt;
    std::vector<float> vector(size_t(blob.size()) / sizeof(float));
    const char *in = blob.constData();
    for (float &value : vector) {
        const quint32 bits = qFromLittleEndian<quint32>(in);
        std::memcpy(&value, &bits, sizeof value);
        in += sizeof bits;
    }
    return vector;
}

std::optional<double> cosine(const std::vector<float> &a, const std::vector<float> &b)
{
    if (a.empty() || a.size() != b.size())
        return std::nullopt;
    double dot = 0.0, normA = 0.0, normB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += double(a[i]) * double(b[i]);
        normA += double(a[i]) * double(a[i]);
        normB += double(b[i]) * double(b[i]);
    }
    if (!(normA > 0.0) || !(normB > 0.0))
        return std::nullopt;
    const double value = dot / (std::sqrt(normA) * std::sqrt(normB));
    if (!std::isfinite(value))
        return std::nullopt;
    return std::clamp(value, -1.0, 1.0);
}

} // namespace embedding

// ---- Search ----------------------------------------------------------------------------------

namespace {

constexpr int kDefaultLimit = 10;
constexpr int kMaxLimit = 200;

// The filter every retriever's SQL carries. ?1 is now, ?2 and ?3 say whether private and sealed
// memories may be seen, ?4 is a JSON array of the areas that may. Statement-specific parameters
// start at ?5.
#define BRAIN_SEARCH_FILTER                                                                                   \
    "m.status = 'active' "                                                                                    \
    "AND (m.valid_from IS NULL OR m.valid_from <= ?1) "                                                       \
    "AND (m.valid_until IS NULL OR m.valid_until >= ?1) "                                                     \
    "AND (m.sensitivity = 'normal' OR (?2 = 1 AND m.sensitivity = 'private') "                                \
    "     OR (?3 = 1 AND m.sensitivity = 'sealed')) "                                                         \
    "AND m.area IN (SELECT value FROM json_each(?4)) "

struct Filter
{
    QString now;
    bool allowPrivate = false;
    bool allowSealed = false;
    QString areasJson;

    void bind(Statement &st) const
    {
        st.bind(1, now).bind(2, allowPrivate ? 1 : 0).bind(3, allowSealed ? 1 : 0).bind(4, areasJson);
    }
};

struct Candidate
{
    qint64 rowid = 0;
    QString id;
    QString updatedAt;
    std::optional<double> bm25;
    std::optional<double> cosine;
    int exactTerms = 0;
    int keywordRank = 0; // 1 is best; 0: that retriever did not return it
    int exactRank = 0;
    int vectorRank = 0;
    double score = 0.0;
};

using Candidates = QHash<qint64, Candidate>;

Candidate &candidateFor(Candidates &all, qint64 rowid, const QString &id, const QString &updatedAt)
{
    Candidate &c = all[rowid];
    c.rowid = rowid;
    c.id = id;
    c.updatedAt = updatedAt;
    return c;
}

Outcome keywordRetriever(Database &db, const Filter &filter, const QList<detail::KeywordTerm> &terms,
                         const SearchTuning &tuning, Candidates &all)
{
    if (terms.isEmpty())
        return Outcome::success();

    // bm25() is negative and lower is better; turned around here so higher is better.
    Statement st = db.prepare(
        "SELECT m.rowid, m.id, m.updated_at, -bm25(memories_fts, ?5, ?6, ?7) AS score, m.title, m.body, m.keywords "
        "FROM memories_fts JOIN memories m ON m.rowid = memories_fts.rowid "
        "WHERE memories_fts MATCH ?8 AND " BRAIN_SEARCH_FILTER
        "ORDER BY score DESC, m.updated_at DESC, m.id LIMIT ?9");
    filter.bind(st);
    st.bind(5, tuning.titleWeight)
        .bind(6, tuning.bodyWeight)
        .bind(7, tuning.keywordsWeight)
        .bind(8, detail::ftsQuery(terms))
        .bind(9, tuning.candidateLimit);

    int rank = 0;
    while (st.next()) {
        Candidate &c = candidateFor(all, st.int64Value(0), st.text(1), st.text(2));
        if (tuning.requireTwoKeywords && terms.size() > 1) {
            const auto tokens = detail::significantTerms(st.text(4) + ' ' + st.text(5) + ' ' + st.text(6));
            int matches = 0;
            for (const auto &term : terms) {
                if (tokens.contains(term.folded) && ++matches == 2)
                    break;
            }
            if (matches < 2)
                continue;
        }
        c.bm25 = st.doubleValue(3);
        c.keywordRank = ++rank;
    }
    return st.outcome();
}

Outcome exactRetriever(Database &db, const Filter &filter, const QList<detail::IdentifierTerm> &terms,
                       const SearchTuning &tuning, Candidates &all)
{
    if (terms.isEmpty())
        return Outcome::success();

    // Built from constants and numbered placeholders only; the terms themselves are bound.
    // The text is folded once per memory, then each term is looked for in it.
    QByteArray sql =
        "WITH c AS MATERIALIZED ("
        "  SELECT m.rowid AS rid, m.id AS id, m.updated_at AS u, "
        "         brain_fold(m.title || char(10) || m.keywords || char(10) || m.body) AS t "
        "  FROM memories m WHERE " BRAIN_SEARCH_FILTER
        ") SELECT rid, id, u, ";
    for (qsizetype i = 0; i < terms.size(); ++i) {
        const QByteArray parameter = "?" + QByteArray::number(6 + i);
        if (i > 0)
            sql += " + ";
        sql += terms.at(i).wholeWord ? "brain_has_word(t, " + parameter + ")"
                                     : "(instr(t, " + parameter + ") > 0)";
    }
    sql += " AS hits FROM c WHERE hits > 0 ORDER BY hits DESC, u DESC, id LIMIT ?5";

    Statement st = db.prepare(sql);
    filter.bind(st);
    st.bind(5, tuning.candidateLimit);
    for (qsizetype i = 0; i < terms.size(); ++i)
        st.bind(int(6 + i), terms.at(i).folded);

    int rank = 0;
    while (st.next()) {
        Candidate &c = candidateFor(all, st.int64Value(0), st.text(1), st.text(2));
        c.exactTerms = st.intValue(3);
        c.exactRank = ++rank;
    }
    return st.outcome();
}

Outcome vectorRetriever(Database &db, const Filter &filter, const QString &modelId,
                        const std::vector<float> &queryVector, const SearchTuning &tuning, Candidates &all)
{
    // Only vectors computed from the text the memory has now: a stale one describes other words.
    Statement st = db.prepare(
        "SELECT m.rowid, m.id, m.updated_at, e.vector "
        "FROM embeddings e JOIN memories m ON m.id = e.memory_id "
        "WHERE e.model_id = ?5 AND e.content_hash = m.content_hash AND " BRAIN_SEARCH_FILTER);
    filter.bind(st);
    st.bind(5, modelId);

    struct Scored
    {
        qint64 rowid;
        QString id;
        QString updatedAt;
        double cosine;
    };
    std::vector<Scored> scored;
    while (st.next()) {
        const auto vector = embedding::decode(st.blob(3));
        if (!vector)
            continue;
        const auto cosine = embedding::cosine(queryVector, *vector);
        if (!cosine)
            continue;
        scored.push_back({st.int64Value(0), st.text(1), st.text(2), *cosine});
    }
    if (st.failed())
        return st.outcome();

    std::sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
        if (a.cosine != b.cosine)
            return a.cosine > b.cosine;
        if (a.updatedAt != b.updatedAt)
            return a.updatedAt > b.updatedAt;
        return a.id < b.id;
    });

    int rank = 0;
    for (const Scored &s : scored) {
        // Pointing away from the query is not evidence of anything.
        if (s.cosine <= 0.0 || rank >= tuning.candidateLimit)
            break;
        Candidate &c = candidateFor(all, s.rowid, s.id, s.updatedAt);
        c.cosine = s.cosine;
        c.vectorRank = ++rank;
    }
    // Candidates the other retrievers found still show how close their vector is.
    for (const Scored &s : scored) {
        const auto it = all.find(s.rowid);
        if (it != all.end() && !it->cosine)
            it->cosine = s.cosine;
    }
    return Outcome::success();
}

} // namespace

Search::Search(Database &db, const Clock &clock) : m_db(db), m_clock(&clock) {}

Result<QList<SearchResult>> Search::run(const SearchRequest &request)
{
    if (!m_db.isOpen())
        return Outcome::error(QStringLiteral("the database is not open"));

    const SearchTuning &tuning = m_tuning;
    const SearchMode mode = request.mode;
    const int limit = request.limit >= 1 && request.limit <= kMaxLimit ? request.limit : kDefaultLimit;

    // Stopwords stay in an explicit search ("the who"); a prompt is full of them.
    const QList<detail::KeywordTerm> keywords =
        detail::keywordTerms(request.query, mode == SearchMode::Injection, tuning.maxKeywordTerms);
    const QList<detail::IdentifierTerm> identifiers =
        detail::identifierTerms(request.query, tuning.shortWordsExact.of(mode), tuning.maxIdentifierTerms);
    if (keywords.isEmpty() && identifiers.isEmpty())
        return QList<SearchResult>();
    if (request.scope.allowsNothing())
        return QList<SearchResult>();

    // Outside any transaction: the model may take a while.
    std::optional<std::vector<float>> queryVector;
    if (m_embedder) {
        const QDeadlineTimer deadline(qint64(std::max(0.0, tuning.embedTimeoutMs.of(mode))));
        queryVector = m_embedder->embed(request.query, deadline);
        if (queryVector && queryVector->empty())
            queryVector.reset();
    }

    // One snapshot for the whole search, unless the caller already holds a transaction.
    std::optional<Transaction> snapshot;
    if (!m_db.inTransaction()) {
        snapshot.emplace(m_db, Database::TransactionMode::Deferred);
        if (!snapshot->status())
            return snapshot->status();
    }

    Filter filter;
    filter.now = formatTime(request.now.isValid() ? request.now : m_clock->now());
    filter.allowPrivate = request.includePrivate && request.scope.allowPrivate;
    filter.allowSealed = request.includeSealed;
    {
        // The scope is applied to the areas that exist, by the same code that answers
        // ScopeDecision::allows() everywhere else, and handed to SQL as the list of areas to read.
        const QString areaFilter = area::normalized(request.areaFilter);
        if (!areaFilter.isEmpty() && !area::isValid(areaFilter))
            return QList<SearchResult>();
        QJsonArray areas;
        Statement st = m_db.prepare("SELECT DISTINCT area FROM memories WHERE status = 'active'");
        while (st.next()) {
            const QString areaName = st.text(0);
            if (!request.scope.allows(areaName))
                continue;
            if (!areaFilter.isEmpty() && !area::isAtOrUnder(areaName, areaFilter))
                continue;
            areas.append(areaName);
        }
        if (st.failed())
            return st.outcome();
        if (areas.isEmpty())
            return QList<SearchResult>();
        filter.areasJson = QString::fromUtf8(QJsonDocument(areas).toJson(QJsonDocument::Compact));
    }

    Candidates all;
    Outcome retrieved = keywordRetriever(m_db, filter, keywords, tuning, all);
    if (retrieved)
        retrieved = exactRetriever(m_db, filter, identifiers, tuning, all);
    if (retrieved && queryVector)
        retrieved = vectorRetriever(m_db, filter, m_embedder->modelId(), *queryVector, tuning, all);
    if (!retrieved)
        return retrieved;

    // The gate: weak evidence from every retriever does not add up to a result.
    const double bm25Threshold = tuning.bm25Threshold.of(mode);
    const double cosineThreshold = tuning.cosineThreshold.of(mode);
    const double k = double(std::max(1, tuning.rrfK));
    std::vector<Candidate> eligible;
    for (const Candidate &c : std::as_const(all)) {
        const bool passes = c.exactRank > 0 || (c.bm25 && *c.bm25 >= bm25Threshold)
                            || (c.cosine && *c.cosine >= cosineThreshold);
        if (!passes)
            continue;
        Candidate scored = c;
        for (const int rank : {c.keywordRank, c.exactRank, c.vectorRank}) {
            if (rank > 0)
                scored.score += 1.0 / (k + double(rank));
        }
        eligible.push_back(scored);
    }

    std::sort(eligible.begin(), eligible.end(), [](const Candidate &a, const Candidate &b) {
        if (a.score != b.score)
            return a.score > b.score;
        if ((a.exactRank > 0) != (b.exactRank > 0))
            return a.exactRank > 0;
        const double aBm25 = a.bm25.value_or(-1.0), bBm25 = b.bm25.value_or(-1.0);
        if (aBm25 != bBm25)
            return aBm25 > bBm25;
        const double aCosine = a.cosine.value_or(-2.0), bCosine = b.cosine.value_or(-2.0);
        if (aCosine != bCosine)
            return aCosine > bCosine;
        if (a.updatedAt != b.updatedAt)
            return a.updatedAt > b.updatedAt;
        return a.id < b.id;
    });
    if (eligible.size() > size_t(limit))
        eligible.resize(size_t(limit));

    QList<SearchResult> results;
    for (const Candidate &c : eligible) {
        Statement st = m_db.prepare(
            "SELECT m.id, m.rev, m.title, m.body, m.area, m.kind, m.sensitivity, m.provenance, "
            "m.last_confirmed_at, m.updated_at FROM memories m WHERE m.rowid = ?5 AND " BRAIN_SEARCH_FILTER);
        filter.bind(st);
        st.bind(5, c.rowid);
        if (!st.next()) {
            if (st.failed())
                return st.outcome();
            continue;
        }
        const auto kind = parseKind(st.text(5));
        const auto sensitivity = parseSensitivity(st.text(6));
        const auto provenance = parseProvenance(st.text(7));
        if (!kind || !sensitivity || !provenance) {
            return Outcome::error(
                QStringLiteral("memory %1 has a value this version of Brain does not know").arg(st.text(0)));
        }

        SearchResult r;
        r.id = st.text(0);
        r.rev = st.intValue(1);
        r.title = st.text(2);
        r.snippet = detail::snippet(st.text(3), keywords, identifiers, tuning.snippetChars);
        r.area = st.text(4);
        r.kind = *kind;
        r.sensitivity = *sensitivity;
        r.provenance = *provenance;
        r.lastConfirmedAt = st.optText(8);
        r.updatedAt = st.text(9);
        r.evidence.bm25 = c.bm25;
        r.evidence.exact = c.exactRank > 0;
        r.evidence.exactTerms = c.exactTerms;
        r.evidence.cosine = c.cosine;
        r.score = c.score;
        results << r;
    }
    return results;
}

} // namespace brain

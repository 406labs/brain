#include "brain/search.h"

#include "brain/area.h"
#include "brain/learning.h"
#include "brain/provider.h"
#include "brain/reconcile.h"
#include "searchterms_p.h"

#include <QDir>
#include <QHash>
#include <QRegularExpression>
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
// memories may be seen, ?4 is the allowed areas or a subset of their rows in this snapshot.
struct Filter
{
    QString now;
    bool allowPrivate = false;
    bool allowSealed = false;
    bool injection = false;
    QString allowedJson;
    bool narrowed = false;

    QByteArray sql() const
    {
        return QByteArray("m.status = 'active' "
                          "AND (m.valid_from IS NULL OR m.valid_from <= ?1) "
                          "AND (m.valid_until IS NULL OR m.valid_until >= ?1) "
                          "AND (m.sensitivity = 'normal' OR (?2 = 1 AND m.sensitivity = 'private') "
                          "     OR (?3 = 1 AND m.sensitivity = 'sealed')) ")
               + (injection ? "AND NOT EXISTS (SELECT 1 FROM documents WHERE memory_id=m.id) " : "")
               + (narrowed ? "AND m.rowid IN (SELECT value FROM json_each(?4)) "
                           : "AND m.area IN (SELECT value FROM json_each(?4)) ");
    }

    void bind(Statement &st) const
    {
        st.bind(1, now).bind(2, allowPrivate ? 1 : 0).bind(3, allowSealed ? 1 : 0).bind(4, allowedJson);
    }
};

Result<bool> allowedAreas(Database &db, const SearchRequest &request, Filter &filter)
{
    // The scope is applied to the areas that exist, by the same code that answers
    // ScopeDecision::allows() everywhere else, and handed to SQL as the list of areas to read.
    const QString areaFilter = area::normalized(request.areaFilter);
    if (!areaFilter.isEmpty() && !area::isValid(areaFilter))
        return false;
    QJsonArray areas;
    Statement st = db.prepare("SELECT DISTINCT area FROM memories WHERE status = 'active'");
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
        return false;
    filter.allowedJson = QString::fromUtf8(QJsonDocument(areas).toJson(QJsonDocument::Compact));
    return true;
}

QString projectKey(QString name)
{
    return name.replace('-', ' ').replace('_', ' ').simplified().toCaseFolded();
}

// Resolve project membership before any retriever takes its top candidates.
// In particular, different imported projects can all be stored in "general".
Result<bool> restrictProject(Database &db, Filter &filter, const QString &name)
{
    Statement st = db.prepare("SELECT m.rowid, m.area, m.kind, m.origin, m.source_agent, m.source_ref "
                              "FROM memories m WHERE " + filter.sql());
    filter.bind(st);
    const auto wanted = projectKey(name);
    bool known = false;
    QJsonArray rows;
    QHash<QString, QString> folders;
    QSet<QString> projects{wanted};
    QList<QPair<qint64, QString>> tasks;
    while (st.next()) {
        const auto areaName = st.text(1);
        const auto ref = QDir::fromNativeSeparators(st.text(5));
        auto project = memoryProject(areaName, st.text(4), ref, folders).section('/', 0, 0);
        const bool preference = area::isAtOrUnder(areaName, "prefs")
                                || (areaName == "general" && st.text(2) == "preference");
        if (project.isEmpty() && areaName == "general" && !preference)
            project = Learning::sourceProject(ref);
        project = projectKey(project);
        const auto provider = providerFor(st.text(4));
        if (areaName.startsWith("project/") && st.text(3) == "import" && provider
            && provider->format == ImportFormat::TaskSections) {
            tasks.append({st.int64Value(0), project});
            continue;
        }
        if (!project.isEmpty())
            projects.insert(project);
        known |= project == wanted;
        if (project == wanted || (project.isEmpty() && preference))
            rows.append(st.int64Value(0));
    }
    if (st.failed())
        return st.outcome();
    for (const auto &task : tasks) {
        if (projectForTask(task.second, projects) == wanted) {
            known = true;
            rows.append(task.first);
        }
    }
    filter.allowedJson = QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
    filter.narrowed = true;
    return known;
}

// Restrict all three retrievers before their candidate limits. A full match
// must be visible in the current scope to displace partial or semantic hits.
Outcome restrictTerms(Database &db, Filter &filter, const QList<detail::KeywordTerm> &terms, bool requireAll,
                      bool keepPartial = true)
{
    auto st = db.prepare("SELECT m.rowid FROM memories_fts JOIN memories m ON m.rowid = memories_fts.rowid "
                         "WHERE memories_fts MATCH ?5 AND " + filter.sql());
    filter.bind(st);
    st.bind(5, detail::ftsQuery(terms, requireAll));
    QJsonArray rows;
    while (st.next())
        rows.append(st.int64Value(0));
    if (st.failed())
        return st.outcome();
    if (!rows.isEmpty() || !requireAll || !keepPartial) {
        filter.allowedJson = QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
        filter.narrowed = true;
    }
    return Outcome::success();
}

struct Candidate
{
    qint64 rowid = 0;
    QString id;
    QString updatedAt;
    std::optional<double> bm25;
    std::optional<double> cosine;
    int exactTerms = 0;
    bool fullProjectMatch = false;
    int matchedWords = 0;
    bool phrase = false;
    int titleMatches = 0;
    bool localTitle = false;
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
                         const SearchTuning &tuning, bool preferTwo, Candidates &all, const QString &projectArea)
{
    if (terms.isEmpty())
        return Outcome::success();

    // bm25() is negative and lower is better; turned around here so higher is better.
    Statement st = db.prepare(
        "SELECT m.rowid, m.id, m.updated_at, -bm25(memories_fts, ?5, ?6, ?7) AS score, m.title, m.body, m.keywords, m.area "
        "FROM memories_fts JOIN memories m ON m.rowid = memories_fts.rowid "
        "WHERE memories_fts MATCH ?8 AND " + filter.sql() +
        "ORDER BY score DESC, m.updated_at DESC, m.id LIMIT ?9");
    filter.bind(st);
    st.bind(5, tuning.titleWeight)
        .bind(6, tuning.bodyWeight)
        .bind(7, tuning.keywordsWeight)
        .bind(8, detail::ftsQuery(terms))
        .bind(9, tuning.candidateLimit);

    int rank = 0;
    QList<qint64> singles;
    while (st.next()) {
        Candidate &c = candidateFor(all, st.int64Value(0), st.text(1), st.text(2));
        const bool local = !projectArea.isEmpty() && area::isAtOrUnder(st.text(7), projectArea);
        if (filter.injection && tuning.focused) {
            const auto title = detail::significantTerms(st.text(4) + ' ' + st.text(6));
            for (const auto &term : terms) {
                if (term.folded == projectArea.mid(8))
                    continue;
                if (detail::hasForm(title, term)) {
                    ++c.titleMatches;
                    c.localTitle |= local && term.folded.size() >= 5;
                } else if (local && term.folded == "development" && title.contains("dev"))
                    ++c.titleMatches;
            }
        }
        if ((preferTwo || tuning.requireTwoKeywords || local) && terms.size() > 1) {
            const auto tokens = detail::significantTerms(st.text(4) + ' ' + st.text(5) + ' ' + st.text(6));
            int matches = 0;
            for (const auto &term : terms) {
                if (detail::hasForm(tokens, term))
                    ++matches;
            }
            // BM25 approaches zero on small collections. A complete multiword
            // match inside an already allowed project is still useful there.
            c.fullProjectMatch = local && matches == terms.size();
            if (local)
                c.matchedWords = matches;
            if (local && matches >= 3 && rank == 0) {
                // Distinguish a phrase from words scattered across a long import.
                QStringList words;
                for (const auto &token : detail::tokenize(st.text(5)))
                    if (!detail::isStopword(token.folded))
                        words << token.folded;
                const auto body = ' ' + words.join(' ') + ' ';
                for (int i = 2; i < terms.size() && !c.phrase; ++i) {
                    const auto phrase = terms[i - 2].folded + ' ' + terms[i - 1].folded + ' ' + terms[i].folded;
                    c.phrase = body.contains(' ' + phrase + ' ');
                }
            }
            if (matches < 2 && (preferTwo || tuning.requireTwoKeywords)) {
                if (tuning.requireTwoKeywords)
                    continue;
                singles.append(c.rowid);
            }
        }
        c.bm25 = st.doubleValue(3);
        c.keywordRank = ++rank;
    }
    // Broad retrieval keeps single hits only when there is no stronger keyword candidate.
    if (singles.size() < rank) {
        for (auto rowid : singles) {
            auto &c = all[rowid];
            c.bm25.reset();
            c.keywordRank = 0;
        }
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
        "  FROM memories m WHERE " + filter.sql() +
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
        "WHERE e.model_id = ?5 AND e.content_hash = m.content_hash AND " + filter.sql());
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

    if (request.scope.allowsNothing())
        return QList<SearchResult>();
    Filter filter;
    filter.now = formatTime(request.now.isValid() ? request.now : m_clock->now());
    filter.injection = mode == SearchMode::Injection;
    filter.allowPrivate = !filter.injection && request.includePrivate && request.scope.allowPrivate;
    filter.allowSealed = !filter.injection && request.includeSealed;

    // Context-free acknowledgements are poor search subjects. Hook follow-ups
    // with actual conversation context already have that text appended.
    static const QRegularExpression acknowledgement(
        R"(^\s*(?:yes|yeah|ok(?:ay)?|sure|go ahead|continue|proceed|do it|what now|dale|hazlo|contin[uú]a)(?:[ ,]+do that)?[.?!\s]*$)",
        QRegularExpression::CaseInsensitiveOption);
    if (tuning.focused && acknowledgement.match(request.query).hasMatch())
        return QList<SearchResult>();
    auto intent = detail::searchIntent(request.query);
    const bool automatic = filter.injection && tuning.focused;
    static const QRegularExpression filler(
        R"(^\s*(?:go|ok(?:ay)? let'?s do it)[.?!\s]*$)",
        QRegularExpression::CaseInsensitiveOption);
    if (automatic && filler.match(request.query).hasMatch())
        return QList<SearchResult>();
    // Resolve ambiguous phrases like "in player" before embedding the subject.
    // Never reuse these row IDs after embedding, which can outlive a concurrent edit.
    if (intent.implicitProject && projectKey(request.scope.folder.projectPath().section('/',0,0)) != projectKey(intent.project)) {
        Filter probe = filter;
        auto allowed = allowedAreas(m_db, request, probe);
        if (!allowed)
            return allowed.outcome();
        if (!*allowed)
            return QList<SearchResult>();
        auto known = restrictProject(m_db, probe, intent.project);
        if (!known)
            return known.outcome();
        if (!*known)
            intent = detail::searchIntent(request.query, false);
    }

    // Allow deliberate lookups such as "the who", but never let "to" alone match a topic.
    auto keywords = detail::keywordTerms(intent.subject, true, tuning.maxKeywordTerms);
    // A reply such as "1" or "3 and 5" picks an option. It must not match "release 1.5.1".
    if (automatic)
        keywords.removeIf([](const detail::KeywordTerm &k) {
            return k.folded.size() < 3 && std::all_of(k.folded.cbegin(), k.folded.cend(), [](QChar c) { return c.isDigit(); });
        });
    auto addAlias = [&](const QString &word) {
        if (keywords.size() < tuning.maxKeywordTerms &&
            std::none_of(keywords.cbegin(), keywords.cend(), [&](const auto &k) { return k.folded == word; }))
            keywords.append({word, word, {}});
    };
    if (automatic) {
        // Pull requests are often written as PRs in saved engineering notes.
        static const QRegularExpression pullRequest(R"(\b(?:(dependent|stacked) )?pull requests?\b)",
                                                    QRegularExpression::CaseInsensitiveOption);
        const auto match = pullRequest.match(intent.subject);
        if (match.hasMatch()) {
            if (!match.captured(1).isEmpty())
                addAlias("stacked");
            addAlias("pr");
        }
    }
    const bool preferTwo = mode == SearchMode::Explicit && keywords.size() >= 4;
    const bool focused = tuning.focused && keywords.size() >= 3 && intent.toolNames.isEmpty();
    if (mode == SearchMode::Explicit && keywords.isEmpty())
        keywords = detail::keywordTerms(intent.subject, false, tuning.maxKeywordTerms);
    for (const auto &alias : intent.toolNames) {
        if (!alias.contains(' '))
            addAlias(alias);
    }
    QList<detail::IdentifierTerm> identifiers =
        detail::identifierTerms(intent.subject, tuning.shortWordsExact.of(mode) && !focused, tuning.maxIdentifierTerms);
    if (keywords.isEmpty() && identifiers.isEmpty())
        return QList<SearchResult>();
    static const QRegularExpression ticket(R"(^[\p{L}][\p{L}\d]*-\d+$)");
    const bool ticketLookup = tuning.focused && identifiers.size() == 1 && ticket.match(intent.subject.trimmed()).hasMatch();
    if (ticketLookup)
        identifiers.first().wholeWord = true;
    // A ticket or a path can pinpoint one note. A shared acronym such as API
    // in a longer question still needs evidence for the rest of the topic.
    static const QRegularExpression preciseId(R"([\d._/:#@+])");
    const bool precise = automatic && identifiers.size() == 1 &&
                         preciseId.match(identifiers.first().folded).hasMatch();
    if (precise && ticket.match(identifiers.first().folded).hasMatch())
        identifiers.first().wholeWord = true;
    // In a short lookup with a distinctive code, a semantic neighbor that
    // misses both the code and the other terms is too weak on its own.
    const bool codeLookup = focused && !identifiers.isEmpty() && keywords.size() <= 3;
    // Outside any transaction: the model may take a while.
    std::optional<std::vector<float>> queryVector;
    if (m_embedder) {
        const QDeadlineTimer deadline(qint64(std::max(0.0, tuning.embedTimeoutMs.of(mode))));
        queryVector = m_embedder->embed(intent.subject, deadline);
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

    {
        auto allowed = allowedAreas(m_db, request, filter);
        if (!allowed)
            return allowed.outcome();
        if (!*allowed)
            return QList<SearchResult>();
    }

    if (!intent.project.isEmpty()) {
        auto restricted = restrictProject(m_db, filter, intent.project);
        if (!restricted)
            return restricted.outcome();
    }
    if (!intent.toolNames.isEmpty()) {
        QList<detail::KeywordTerm> phrases;
        for (const auto &name : intent.toolNames)
            phrases.append({name, name, {}});
        if (auto ok = restrictTerms(m_db, filter, phrases, false); !ok)
            return ok;
    }

    // Short, plain lookups are refinements. Preserve aliases and literal
    // identifiers such as PIVN-899, which split into multiple FTS tokens.
    const bool plainLookup = intent.toolNames.isEmpty() || (intent.toolNames.size() == 1 && keywords.size() == 2);
    // Words folded into another word's keyword ("caches" into "cache") still count as words of
    // the lookup, so "cache caches encryption" is a complete two-keyword lookup.
    QSet<QString> distinctWords;
    for (const auto &token : detail::tokenize(intent.subject))
        if (!detail::isStopword(token.folded))
            distinctWords.insert(token.folded);
    const qsizetype merged = std::max<qsizetype>(0, distinctWords.size() - keywords.size());
    if (plainLookup && keywords.size() >= 2 && keywords.size() <= 3
        && intent.subject.simplified().split(' ').size() == keywords.size() + merged
        && std::all_of(keywords.cbegin(), keywords.cend(), [](const auto &k) { return k.text.size() > 1; })) {
        const bool needBoth = tuning.focused && intent.toolNames.size() == 1 && intent.toolNames.first().size() > 3;
        if (auto ok = restrictTerms(m_db, filter, keywords, true, !needBoth); !ok)
            return ok;
    }

    Candidates all;
    auto lexical = tuning;
    lexical.requireTwoKeywords |= focused;
    const auto projectArea = tuning.focused && mode == SearchMode::Injection && !request.scope.folder.repoName.isEmpty()
                                 ? "project/" + request.scope.folder.projectPath() : QString();
    Outcome retrieved = keywordRetriever(m_db, filter, keywords, lexical, preferTwo, all, projectArea);
    if (retrieved)
        retrieved = exactRetriever(m_db, filter, identifiers, tuning, all);
    if (retrieved && queryVector)
        retrieved = vectorRetriever(m_db, filter, m_embedder->modelId(), *queryVector, tuning, all);
    if (!retrieved)
        return retrieved;

    // The gate: weak evidence from every retriever does not add up to a result.
    const double bm25Threshold = tuning.bm25Threshold.of(mode);
    double cosineThreshold = tuning.cosineThreshold.of(mode);
    for (const auto &c : std::as_const(all))
        if (c.cosine)
            cosineThreshold = std::max(cosineThreshold, *c.cosine - tuning.semanticWindow);
    const double k = double(std::max(1, tuning.rrfK));
    std::vector<Candidate> eligible;
    for (const Candidate &c : std::as_const(all)) {
        if (!c.exactRank && (ticketLookup || (codeLookup && !c.bm25)))
            continue;
        bool titleEvidence = false;
        if (automatic) {
            if (precise && !c.exactRank && ticket.match(identifiers.first().folded).hasMatch())
                continue;
            titleEvidence = c.localTitle && (c.titleMatches >= 2 ||
                            (c.cosine && *c.cosine >= cosineThreshold - qMin(.04, tuning.semanticWindow * .5)));
            // A specific phrase can identify a detail buried in the body even
            // when the embedding mostly describes the rest of the note.
            const bool anchored = c.phrase || (c.fullProjectMatch && (!c.cosine || c.titleMatches)) || titleEvidence ||
                                  (c.exactRank && (precise || keywords.size() == 1));
            // Let agreement between independent retrievers rescue a paraphrase
            // just below the semantic cutoff, even when the title uses a synonym.
            const bool consensus = c.keywordRank == 1 && c.vectorRank == 1 && keywords.size() >= 2;
            const bool close = c.cosine && *c.cosine >=
                               cosineThreshold - (consensus ? qMin(.04, tuning.semanticWindow) : 0.);
            // Weak semantic neighbors used to slip through on a single
            // acronym or two incidental words buried in a long import.
            if (!anchored && !close && (c.cosine || (!c.bm25 && keywords.size() > 1)))
                continue;
            // One plain word ("skip", "cleanup") names a topic only when a note is about it.
            if (keywords.size() == 1 && identifiers.isEmpty() && !c.exactRank && !c.titleMatches && !close)
                continue;
        }
        const bool passes = titleEvidence || c.fullProjectMatch || c.exactRank > 0 || (c.bm25 && *c.bm25 >= bm25Threshold)
                            || (c.cosine && *c.cosine >= cosineThreshold);
        if (!passes)
            continue;
        Candidate scored = c;
        if (automatic && c.phrase)
            scored.score += 1.0 / (k + 1);
        if (tuning.focused && c.vectorRank && *c.cosine >= cosineThreshold && keywords.size() >= 3)
            scored.score += 1.0 / (k + c.vectorRank);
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
    if (automatic && eligible.size() > 1 && keywords.size() >= 2) {
        // Drop weaker neighbours before session deduplication. Otherwise the
        // same question can trickle in progressively less relevant notes.
        const auto &best = eligible.front();
        eligible.erase(std::remove_if(eligible.begin() + 1, eligible.end(), [&](const Candidate &other) {
            if (other.exactTerms > 0 && other.exactTerms >= best.exactTerms)
                return false;
            // Adjacent keyword ranks can hide a large gap in raw scores.
            if (!best.cosine && !other.cosine && best.bm25 && other.bm25 &&
                *other.bm25 < *best.bm25 * 0.6)
                return true;
            return other.score < best.score * 0.8 ||
                   (best.matchedWords >= 3 && other.matchedWords + 1 < best.matchedWords);
        }), eligible.end());
    }
    if (eligible.size() > size_t(limit))
        eligible.resize(size_t(limit));

    QList<SearchResult> results;
    for (const Candidate &c : eligible) {
        Statement st = m_db.prepare(
            "SELECT m.id, m.rev, m.title, m.body, m.area, m.kind, m.sensitivity, m.provenance, "
            "m.last_confirmed_at, m.updated_at, m.keywords FROM memories m WHERE m.rowid = ?5 AND " + filter.sql());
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
        r.snippet = automatic
            ? detail::recallSnippet(st.text(3), keywords, identifiers, std::min(180, tuning.snippetChars))
            : detail::snippet(st.text(3), keywords, identifiers, tuning.snippetChars);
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
        if (mode == SearchMode::Explicit && (c.bm25 || r.evidence.exact)) {
            const QString text = r.title + '\n' + st.text(10) + '\n' + st.text(3);
            QStringList words;
            for (const auto &word : detail::tokenize(text))
                words << word.folded;
            for (const auto &term : keywords) {
                if (detail::hasForm(words, term))
                    r.evidence.matchedTerms << term.text;
            }
            if (r.evidence.exact) {
                const auto folded = detail::caseFold(text);
                for (const auto &id : identifiers) {
                    if (!r.evidence.matchedTerms.contains(id.folded, Qt::CaseInsensitive)
                        && (id.wholeWord ? detail::containsWord(folded, id.folded) : folded.contains(id.folded)))
                        r.evidence.matchedTerms << id.folded;
                }
            }
        }
        r.score = c.score;
        results << r;
    }
    return results;
}

PromptTerms promptTerms(const QString &text)
{
    PromptTerms out;
    QSet<QString> insideIdentifiers;
    for (const auto &id : detail::identifierTerms(text, false, 16)) {
        out.identifiers << id.folded;
        for (const auto &token : detail::tokenize(id.folded))
            insideIdentifiers.insert(token.folded);
    }
    for (const auto &k : detail::keywordTerms(text, true, 64)) {
        const bool smallNumber = k.folded.size() < 3 &&
                                 std::all_of(k.folded.cbegin(), k.folded.cend(), [](QChar c) { return c.isDigit(); });
        if (!smallNumber && !insideIdentifiers.contains(k.folded))
            out.words << k.folded;
    }
    return out;
}

} // namespace brain

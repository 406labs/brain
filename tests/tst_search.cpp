// Search: the filter, the three retrievers, the gate, the ordering and the snippets.
#include "testsupport.h"

#include <brain/embedder.h>
#include <brain/search.h>

#include <QHash>
#include <QRandomGenerator>

#include <cmath>

using namespace brain;

namespace {

// Returns the vector registered for a text, or nothing.
class FakeEmbedder final : public Embedder
{
public:
    QString modelId() const override { return model; }

    std::optional<std::vector<float>> embed(const QString &text, const QDeadlineTimer &deadline) override
    {
        ++calls;
        lastText = text;
        sawExpiredDeadline = deadline.hasExpired();
        if (honourDeadline && deadline.hasExpired())
            return std::nullopt;
        const auto it = byText.constFind(text);
        if (it != byText.constEnd())
            return *it;
        return fallback;
    }

    QString model = QStringLiteral("fake-embedder-1");
    QHash<QString, std::vector<float>> byText;
    std::optional<std::vector<float>> fallback;
    bool honourDeadline = false;
    bool sawExpiredDeadline = false;
    int calls = 0;
    QString lastText;
};

ScopeDecision scopeOf(const QStringList &allowed, const QStringList &denied = {}, bool allowPrivate = false)
{
    ScopeDecision scope;
    scope.allowedAreas = allowed;
    scope.deniedAreas = denied;
    scope.allowPrivate = allowPrivate;
    return scope;
}

QStringList idsOf(const QList<SearchResult> &results)
{
    QStringList ids;
    for (const SearchResult &r : results)
        ids << r.id;
    return ids;
}

} // namespace

class SearchTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void findsByKeywordAndFillsTheResult();
    void aDefaultRequestSeesNothing();
    void privateNeverAppearsWithoutPermission();
    void sealedIsForTheWindowOnly();
    void outOfScopeNeverAppears();
    void areaFilterNarrowsTheScope();
    void onlyActiveMemories();
    void validityWindow();
    void ftsSyntaxIsJustText_data();
    void ftsSyntaxIsJustText();
    void ftsOperatorsAreWords();
    void identifiers_data();
    void identifiers();
    void identifiersAreFoundLiterally();
    void capitalsAndShortWordsStandAlone();
    void identifiersIgnoreCaseBeyondAscii();
    void likeWildcardsAreLiteral();
    void diacritics_data();
    void diacritics();
    void pluralForms_data();
    void pluralForms();
    void pluralFormsSkipStopwords();
    void pluralFormsStayDistinct();
    void pluralFormsInRecall();
    void stopwordOnlyQueries();
    void naturalLanguageLookup();
    void shortRefinements();
    void focusedSearch();
    void focusedRecall();
    void recallSentences();
    void implicitProjectNeedsVisibleEvidence();
    void projectAndSubject();
    void namedTool();
    void importedProjects();
    void scopedVectorSearch();
    void titleAndKeywordsOutweighTheBody();
    void theGate();
    void injectionIsStricterThanExplicit();
    void closeParaphraseNeedsAgreement();
    void exactHitsPassTheGate();
    void rrfOrdering();
    void exactFirstOnTies();
    void vectorsFromAFakeEmbedder();
    void vectorsRespectTheFilter();
    void staleVectorsAreIgnored();
    void vectorsOfOtherModelsAndShapesAreIgnored();
    void embedderThatGivesNothing();
    void vectorsJoinTheFusion();
    void vectorCodec();
    void snippets();
    void snippetsStayWhole();
    void nastyQueries_data();
    void nastyQueries();
    void tenThousandCharacters();
    void emojiAndRightToLeft();
    void limits();
    void readOnlyDatabase();
    void indexFollowsChanges();
    void reindexRepairsTheIndex();
    void searchInsideATransaction();

private:
    Memory add(const QString &body, const QString &area = QStringLiteral("general"), const QString &title = {},
               const QString &keywords = {}, std::optional<Sensitivity> sensitivity = {})
    {
        MemoryFields fields = draft(body, area);
        if (!title.isEmpty())
            fields.title = title;
        if (!keywords.isEmpty())
            fields.keywords = keywords;
        fields.sensitivity = sensitivity;
        const auto created = t->store->create(fields, theUser());
        if (!created.ok())
            qFatal("could not create a test memory: %s", qPrintable(describe(created)));
        return *created;
    }

    // Notes that share the word "common" and nothing else worth finding.
    void addFiller(int count)
    {
        for (int i = 0; i < count; ++i) {
            add(QStringLiteral("Filler note %1: the common garden has common plants, watered on day %1.").arg(i + 1000),
                QStringLiteral("general"));
        }
    }

    SearchRequest request(const QString &query, SearchMode mode = SearchMode::Explicit)
    {
        SearchRequest r;
        r.query = query;
        r.scope = ScopeDecision::everything();
        r.mode = mode;
        r.limit = 50;
        return r;
    }

    QList<SearchResult> run(Search &search, const SearchRequest &r)
    {
        const auto found = search.run(r);
        if (!found.ok())
            qFatal("search failed: %s", qPrintable(describe(found)));
        return *found;
    }

    QList<SearchResult> find(const QString &query, SearchMode mode = SearchMode::Explicit)
    {
        Search search(t->db, t->clock);
        return run(search, request(query, mode));
    }

    QStringList findIds(const QString &query, SearchMode mode = SearchMode::Explicit) { return idsOf(find(query, mode)); }

    std::unique_ptr<TestStore> t;
};

void SearchTest::init()
{
    t = std::make_unique<TestStore>();
    VERIFY_OK(t->opened);
}

void SearchTest::cleanup()
{
    t.reset();
}

void SearchTest::findsByKeywordAndFillsTheResult()
{
    MemoryFields fields = draft(QStringLiteral("The car insurance renews every March with Mapfre."), QStringLiteral("money/car"));
    fields.title = QStringLiteral("Car insurance renewal");
    fields.kind = Kind::Event;
    fields.sensitivity = Sensitivity::Normal;
    fields.keywords = QStringLiteral("seguro, coche");
    const auto created = t->store->create(fields, theUser());
    VERIFY_OK(created);
    add(QStringLiteral("Tabs, never spaces."), QStringLiteral("prefs"));

    const QList<SearchResult> results = find(QStringLiteral("insurance"));
    QCOMPARE(results.size(), 1);
    const SearchResult &r = results.first();
    QCOMPARE(r.id, created->id);
    QCOMPARE(r.rev, 1);
    QCOMPARE(r.title, QStringLiteral("Car insurance renewal"));
    QCOMPARE(r.snippet, QStringLiteral("The car insurance renews every March with Mapfre."));
    QCOMPARE(r.area, QStringLiteral("money/car"));
    QCOMPARE(r.kind, Kind::Event);
    QCOMPARE(r.sensitivity, Sensitivity::Normal);
    QCOMPARE(r.provenance, Provenance::UserConfirmed);
    QCOMPARE(r.lastConfirmedAt, created->lastConfirmedAt);
    QCOMPARE(r.updatedAt, created->updatedAt);
    QVERIFY(r.evidence.bm25.has_value());
    QVERIFY(*r.evidence.bm25 > 0.0);
    QVERIFY(!r.evidence.exact);
    QCOMPARE(r.evidence.exactTerms, 0);
    QVERIFY(!r.evidence.cosine.has_value());
    QVERIFY(r.score > 0.0);

    // Keywords and titles are searched too; several words are alternatives, not requirements.
    QCOMPARE(findIds(QStringLiteral("coche")), QStringList{created->id});
    QCOMPARE(findIds(QStringLiteral("renewal")), QStringList{created->id});
    QCOMPARE(findIds(QStringLiteral("insurance zebra")), QStringList{created->id});
    QVERIFY(find(QStringLiteral("zebra")).isEmpty());

    // After a change the result carries the new revision.
    MemoryPatch patch;
    patch.keywords = QStringLiteral("seguro, coche, mapfre");
    VERIFY_OK(t->store->update(created->id, 1, patch, theUser()));
    QCOMPARE(find(QStringLiteral("insurance")).first().rev, 2);
}

void SearchTest::aDefaultRequestSeesNothing()
{
    add(QStringLiteral("Visible to nobody by default: marker quokka."));

    Search search(t->db, t->clock);
    SearchRequest r;
    r.query = QStringLiteral("quokka");
    QVERIFY(run(search, r).isEmpty()); // no scope given: nothing, not everything

    r.scope = ScopeDecision::fallback();
    QCOMPARE(run(search, r).size(), 1);
}

void SearchTest::privateNeverAppearsWithoutPermission()
{
    // The private memory is the best match by far; the normal one barely matches.
    const Memory secret = add(QStringLiteral("Dentist dentist dentist: the dentist appointment is on Friday."),
                              QStringLiteral("health"), QStringLiteral("Dentist appointment"), QStringLiteral("dentist"));
    QCOMPARE(secret.sensitivity, Sensitivity::Private);
    const Memory open = add(QStringLiteral("A long note about many things, one of which is that the office is next to a dentist."));
    addFiller(5);

    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("dentist"));

    // Not asked for.
    r.includePrivate = false;
    QCOMPARE(idsOf(run(search, r)), QStringList{open.id});

    // Asked for, but the scope does not allow private.
    r.includePrivate = true;
    r.scope = scopeOf({QStringLiteral("*")}, {}, false);
    QCOMPARE(idsOf(run(search, r)), QStringList{open.id});

    // Allowed by the scope, but not asked for.
    r.includePrivate = false;
    r.scope = scopeOf({QStringLiteral("*")}, {}, true);
    QCOMPARE(idsOf(run(search, r)), QStringList{open.id});

    // Both: now it is there, and first.
    r.includePrivate = true;
    QCOMPARE(idsOf(run(search, r)), QStringList({secret.id, open.id}));

    // Even a precise identifier and a scope with private access cannot authorize injection.
    const Memory tagged = add(QStringLiteral("Policy number HX-20931 for the health insurance."), QStringLiteral("health"));
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        SearchRequest byId = request(QStringLiteral("HX-20931"), mode);
        QVERIFY(run(search, byId).isEmpty());
        byId.includePrivate = true;
        const auto expected = mode == SearchMode::Explicit ? QStringList{tagged.id} : QStringList{};
        QCOMPARE(idsOf(run(search, byId)), expected);
    }
}

void SearchTest::sealedIsForTheWindowOnly()
{
    const Memory sealed = add(QStringLiteral("The safe combination is written in the blue notebook."), QStringLiteral("home"),
                              {}, {}, Sensitivity::Sealed);
    const Memory open = add(QStringLiteral("The blue notebook is on the shelf."), QStringLiteral("home"));

    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("blue notebook"));
    r.includePrivate = true; // private access does not include sealed
    QCOMPARE(idsOf(run(search, r)), QStringList{open.id});

    r.includeSealed = true;
    QCOMPARE(run(search, r).size(), 2);
    QVERIFY(idsOf(run(search, r)).contains(sealed.id));

    // Sealed but not private: asking for sealed alone does not bring private along.
    const Memory priv = add(QStringLiteral("Blue notebook of blood pressure readings."), QStringLiteral("health"));
    r.includePrivate = false;
    const QStringList ids = idsOf(run(search, r));
    QVERIFY(ids.contains(sealed.id));
    QVERIFY(!ids.contains(priv.id));
    r.mode = SearchMode::Injection;
    r.includePrivate = true;
    const auto injected = idsOf(run(search, r));
    QVERIFY(!injected.contains(sealed.id));
    QVERIFY(!injected.contains(priv.id));
}

void SearchTest::outOfScopeNeverAppears()
{
    // The best match is outside the scope.
    const Memory outside = add(QStringLiteral("Wombat wombat wombat: everything about the wombat contract."),
                               QStringLiteral("work/secret-client"), QStringLiteral("Wombat contract"), QStringLiteral("wombat"));
    const Memory inside = add(QStringLiteral("Somebody once mentioned a wombat at lunch."), QStringLiteral("general"));
    const Memory nested = add(QStringLiteral("Wombat style guide."), QStringLiteral("work/selector/docs"));
    const Memory denied = add(QStringLiteral("Wombat salaries."), QStringLiteral("work/selector/hr"));
    const Memory lookalike = add(QStringLiteral("Wombat in an area that only looks alike."), QStringLiteral("generalstore"));

    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("wombat"));

    r.scope = ScopeDecision::fallback();
    QCOMPARE(idsOf(run(search, r)), QStringList{inside.id});

    r.scope = scopeOf({QStringLiteral("general"), QStringLiteral("work/selector")}, {QStringLiteral("work/selector/hr")});
    QStringList ids = idsOf(run(search, r));
    ids.sort();
    QStringList expected{inside.id, nested.id};
    expected.sort();
    QCOMPARE(ids, expected);

    // An identifier hit and a vector hit are held to the same scope.
    add(QStringLiteral("Ticket WMB-4411 is the wombat ticket."), QStringLiteral("work/secret-client"));
    r.query = QStringLiteral("WMB-4411");
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        r.mode = mode;
        QVERIFY(run(search, r).isEmpty());
    }

    r = request(QStringLiteral("wombat"));
    r.scope = ScopeDecision::everything();
    QCOMPARE(run(search, r).size(), 6); // includes WMB-4411
    QCOMPARE(run(search, r).first().id, outside.id);
    Q_UNUSED(denied);
    Q_UNUSED(lookalike);
}

void SearchTest::areaFilterNarrowsTheScope()
{
    const Memory car = add(QStringLiteral("Heron fact about the car."), QStringLiteral("money/car"), {}, {}, Sensitivity::Normal);
    const Memory house = add(QStringLiteral("Heron fact about the house."), QStringLiteral("money/house"), {}, {}, Sensitivity::Normal);
    const Memory general = add(QStringLiteral("Heron fact in general."), QStringLiteral("general"));

    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("heron"));
    QCOMPARE(run(search, r).size(), 3);

    r.areaFilter = QStringLiteral("money");
    QStringList ids = idsOf(run(search, r));
    ids.sort();
    QStringList expected{car.id, house.id};
    expected.sort();
    QCOMPARE(ids, expected);

    r.areaFilter = QStringLiteral(" Money/Car ");
    QCOMPARE(idsOf(run(search, r)), QStringList{car.id});
    r.areaFilter = QStringLiteral("money/c"); // a prefix of a name is not an area
    QVERIFY(run(search, r).isEmpty());
    r.areaFilter = QStringLiteral("nowhere");
    QVERIFY(run(search, r).isEmpty());
    r.areaFilter = QStringLiteral("../etc"); // not an area at all: nothing, and no error
    QVERIFY(run(search, r).isEmpty());

    // The filter narrows; it never widens the scope.
    r.scope = ScopeDecision::fallback();
    r.areaFilter = QStringLiteral("money");
    QVERIFY(run(search, r).isEmpty());
    r.areaFilter = QStringLiteral("general");
    QCOMPARE(idsOf(run(search, r)), QStringList{general.id});
}

void SearchTest::onlyActiveMemories()
{
    const Memory active = add(QStringLiteral("Pangolin note that stays."));
    const Memory archived = add(QStringLiteral("Pangolin note that gets archived."));
    const Memory old = add(QStringLiteral("Pangolin note that gets replaced."));
    VERIFY_OK(t->store->archive(archived.id, archived.rev, theUser()));
    const auto superseded = t->store->supersede(old.id, old.rev, draft(QStringLiteral("Pangolin note, second edition."), {}), theUser());
    VERIFY_OK(superseded);

    QStringList ids = findIds(QStringLiteral("pangolin"));
    ids.sort();
    QStringList expected{active.id, superseded->current.id};
    expected.sort();
    QCOMPARE(ids, expected);

    // A proposal is not a memory.
    VERIFY_OK(t->store->propose(addRequest(QStringLiteral("Pangolin proposal waiting in the inbox."), QStringLiteral("general")), claude()));
    QCOMPARE(findIds(QStringLiteral("pangolin")).size(), 2);

    VERIFY_OK(t->store->restore(archived.id, theUser()));
    QCOMPARE(findIds(QStringLiteral("pangolin")).size(), 3);
}

void SearchTest::validityWindow()
{
    const auto timed = [this](const QString &body, const QString &from, const QString &until) {
        MemoryFields fields = draft(body, QStringLiteral("general"));
        if (!from.isEmpty())
            fields.validFrom = from;
        if (!until.isEmpty())
            fields.validUntil = until;
        const auto created = t->store->create(fields, theUser());
        if (!created.ok())
            qFatal("%s", qPrintable(describe(created)));
        return created->id;
    };
    // The test clock says 2026-12-18T14:03:22Z.
    const QString always = timed(QStringLiteral("Ocelot always."), {}, {});
    const QString past = timed(QStringLiteral("Ocelot expired."), {}, QStringLiteral("2026-12-18T14:03:21Z"));
    const QString future = timed(QStringLiteral("Ocelot not yet."), QStringLiteral("2026-12-18T14:03:23Z"), {});
    const QString current = timed(QStringLiteral("Ocelot current."), QStringLiteral("2026-01-01T00:00:00Z"), QStringLiteral("2027-01-01T00:00:00Z"));
    const QString endsNow = timed(QStringLiteral("Ocelot ends this second."), {}, QStringLiteral("2026-12-18T14:03:22Z"));
    const QString startsNow = timed(QStringLiteral("Ocelot starts this second."), QStringLiteral("2026-12-18T14:03:22Z"), {});

    const auto sorted = [](QStringList list) {
        list.sort();
        return list;
    };
    QCOMPARE(sorted(findIds(QStringLiteral("ocelot"))), sorted({always, current, endsNow, startsNow}));

    // The request's own time wins over the clock.
    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("ocelot"));
    r.now = QDateTime(QDate(2026, 12, 18), QTime(14, 3, 21), QTimeZone::UTC);
    QCOMPARE(sorted(idsOf(run(search, r))), sorted({always, current, past, endsNow}));
    r.now = QDateTime(QDate(2030, 1, 1), QTime(0, 0, 0), QTimeZone::UTC);
    QCOMPARE(sorted(idsOf(run(search, r))), sorted({always, future, startsNow}));
    // A local time is converted, not compared as text.
    r.now = QDateTime(QDate(2026, 12, 18), QTime(16, 3, 21), QTimeZone::fromSecondsAheadOfUtc(2 * 3600));
    QCOMPARE(sorted(idsOf(run(search, r))), sorted({always, current, past, endsNow}));

    // When the clock moves, so does the answer.
    t->clock.advanceSecs(1);
    QCOMPARE(sorted(findIds(QStringLiteral("ocelot"))), sorted({always, current, future, startsNow}));
}

void SearchTest::ftsSyntaxIsJustText_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<bool>("findsTheNote"); // the note about apples and bananas

    QTest::newRow("double quote") << "\"" << false;
    QTest::newRow("unbalanced quote") << "\"apple" << true;
    QTest::newRow("quoted phrase") << "\"apple banana\"" << true;
    QTest::newRow("doubled quotes") << "\"\"apple\"\"" << true;
    QTest::newRow("star") << "*" << false;
    QTest::newRow("prefix star") << "appl*" << false; // not a prefix search: "appl" is not a word in it
    QTest::newRow("star after a word") << "apple*" << true;
    QTest::newRow("open paren") << "(" << false;
    QTest::newRow("unbalanced parens") << "apple AND (banana OR" << true;
    QTest::newRow("close paren first") << ") apple (" << true;
    QTest::newRow("colon") << ":" << false;
    QTest::newRow("column filter") << "title:banana" << true; // banana is only in the body
    QTest::newRow("unknown column") << "nosuchcolumn:apple" << true;
    QTest::newRow("column set") << "{title body}: apple" << true;
    QTest::newRow("minus") << "-" << false;
    QTest::newRow("excluded word") << "apple -banana" << true; // not an exclusion
    QTest::newRow("column exclusion") << "-title:apple" << true;
    QTest::newRow("NEAR") << "NEAR" << false;
    QTest::newRow("NEAR call") << "NEAR(apple banana, 2)" << true;
    QTest::newRow("NEAR unbalanced") << "NEAR(apple" << true;
    QTest::newRow("AND") << "AND" << false;
    QTest::newRow("AND dangling") << "apple AND" << true;
    QTest::newRow("AND NOT") << "apple AND NOT banana" << true;
    QTest::newRow("NOT alone") << "NOT" << false;
    QTest::newRow("OR alone") << "OR" << false;
    QTest::newRow("OR OR OR") << "OR OR OR" << false;
    QTest::newRow("caret") << "^apple" << true;
    QTest::newRow("plus") << "apple + banana" << true;
    QTest::newRow("backslash") << "apple\\" << true;
    QTest::newRow("backslash quote") << "\\\"apple" << true;
    QTest::newRow("sql comment") << "apple'; DROP TABLE memories; --" << true;
    QTest::newRow("sql quote") << "' OR 1=1 --" << false;
    QTest::newRow("percent and underscore") << "% _" << false;
    QTest::newRow("semicolon") << ";" << false;
    QTest::newRow("brackets") << "[apple] {banana} <cherry>" << true;
    QTest::newRow("fts5 special command") << "memories_fts" << false;
    QTest::newRow("rank column") << "rank:apple" << true;
}

void SearchTest::ftsSyntaxIsJustText()
{
    QFETCH(QString, query);
    QFETCH(bool, findsTheNote);

    const Memory note = add(QStringLiteral("An apple a day; a banana at night."), QStringLiteral("general"), QStringLiteral("Fruit"));
    add(QStringLiteral("Nothing to do with fruit."), QStringLiteral("general"), QStringLiteral("Other"));

    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        Search search(t->db, t->clock);
        SearchTuning tuning;
        tuning.bm25Threshold = ModeValue{0.0, 0.0}; // this test is about parsing, not the gate
        search.setTuning(tuning);
        const auto found = search.run(request(query, mode));
        VERIFY_OK(found);
        QCOMPARE(idsOf(*found).contains(note.id), findsTheNote);
    }
    // The table is still there.
    QCOMPARE(t->store->list()->size(), 2);
}

void SearchTest::ftsOperatorsAreWords()
{
    const Memory near = add(QStringLiteral("The cafe is near the station and not far from the park."), QStringLiteral("general"), QStringLiteral("Cafe"));
    add(QStringLiteral("Unrelated."), QStringLiteral("general"), QStringLiteral("Other"));

    QCOMPARE(findIds(QStringLiteral("NEAR")), QStringList{near.id});
    QCOMPARE(findIds(QStringLiteral("AND")), QStringList{near.id});
    QCOMPARE(findIds(QStringLiteral("NOT")), QStringList{near.id});
    QCOMPARE(findIds(QStringLiteral("near AND far")), QStringList{near.id});
    // In Injection mode "and" and "not" are stopwords; "near" is an ordinary word.
    QVERIFY(findIds(QStringLiteral("AND NOT"), SearchMode::Injection).isEmpty());
}

void SearchTest::identifiers_data()
{
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("query");

    QTest::newRow("ticket") << "Ticket PIVN-899 is about billing." << "PIVN-899";
    QTest::newRow("ticket, lower case") << "Ticket PIVN-899 is about billing." << "pivn-899";
    QTest::newRow("ticket in a sentence") << "Ticket PIVN-899 is about billing." << "what was PIVN-899 about?";
    QTest::newRow("ticket in brackets") << "Ticket PIVN-899 is about billing." << "(PIVN-899)";
    QTest::newRow("c++") << "Prefers C++ over Rust for the engine." << "C++";
    QTest::newRow("c++ lower") << "Prefers C++ over Rust for the engine." << "c++";
    QTest::newRow("c#") << "The plugin is written in C# for Unity." << "C#";
    QTest::newRow("path") << "The module lives at a.b/c in the tree." << "a.b/c";
    QTest::newRow("file path") << "Config is read from ~/.config/brain/settings.toml first." << "~/.config/brain/settings.toml";
    QTest::newRow("dotted name") << "Uses node.js 22 on the server." << "node.js";
    QTest::newRow("version") << "Pinned to v2.3.1 until the bug is fixed." << "v2.3.1";
    QTest::newRow("issue number") << "See issue #1234 for the discussion." << "#1234";
    QTest::newRow("handle") << "Ask @maria_dev about the pipeline." << "@maria_dev";
    QTest::newRow("snake case") << "The flag is called max_retry_count in the config." << "max_retry_count";
    QTest::newRow("key and value") << "Set timeout:30 in the header." << "timeout:30";
    QTest::newRow("email") << "Invoices go to billing@example.com every month." << "billing@example.com";
    QTest::newRow("number") << "The alarm code ends in 4471." << "4471";
    QTest::newRow("mixed") << "Runs on k8s in production." << "k8s";
    QTest::newRow("acronym") << "The public API is versioned." << "API";
    QTest::newRow("short word") << "Connect over ssh first." << "ssh";
    QTest::newRow("two letters") << "The tv is in the living room." << "tv";
    QTest::newRow("flag") << "Always pass --no-verify there." << "--no-verify";
    QTest::newRow("memory id") << "Replaces m_abcd2345 from last year." << "m_abcd2345";
    QTest::newRow("spanish") << "El expediente EXP-2026/0042 sigue abierto." << "EXP-2026/0042";
}

void SearchTest::identifiers()
{
    QFETCH(QString, stored);
    QFETCH(QString, query);

    const Memory wanted = add(stored);
    add(QStringLiteral("A note without any identifier in it."));
    addFiller(3);

    const QList<SearchResult> results = find(query);
    QVERIFY2(!results.isEmpty(), qPrintable(query));
    QCOMPARE(results.first().id, wanted.id);
    QVERIFY(results.first().evidence.exact);
    QVERIFY(results.first().evidence.exactTerms >= 1);
    for (qsizetype i = 1; i < results.size(); ++i)
        QVERIFY2(!results.at(i).evidence.exact, qPrintable(results.at(i).title));
}

void SearchTest::identifiersAreFoundLiterally()
{
    // Each of these shares the pieces of the identifier but not the identifier.
    const Memory exact = add(QStringLiteral("Ticket PIVN-899 is about billing."));
    const Memory pieces = add(QStringLiteral("PIVN is the project key; there were 899 tickets last year."));
    const Memory onlyNumber = add(QStringLiteral("Room 899 is on the eighth floor."));
    const Memory longer = add(QStringLiteral("Ticket PIVN-8990 is something else."));

    QList<SearchResult> results = find(QStringLiteral("PIVN-899"));
    QCOMPARE(results.first().id, exact.id);
    QHash<QString, SearchEvidence> evidence;
    for (const SearchResult &r : std::as_const(results))
        evidence.insert(r.id, r.evidence);
    QVERIFY(evidence.value(exact.id).exact);
    QVERIFY(evidence.contains(pieces.id) && !evidence.value(pieces.id).exact); // found by its words only
    QVERIFY(evidence.contains(onlyNumber.id) && !evidence.value(onlyNumber.id).exact);
    QVERIFY(evidence.value(longer.id).exact); // a substring, as specified

    // C++ is not "c", and a.b/c is not "a", "b" and "c".
    const Memory cpp = add(QStringLiteral("Prefers C++ for the engine."));
    const Memory vitamin = add(QStringLiteral("Takes vitamin C with breakfast."));
    const Memory path = add(QStringLiteral("The module lives at a.b/c in the tree."));
    const Memory letters = add(QStringLiteral("Plan B: option a or option c."));

    results = find(QStringLiteral("C++"));
    QCOMPARE(results.first().id, cpp.id);
    QVERIFY(results.first().evidence.exact);
    for (const SearchResult &r : std::as_const(results)) {
        if (r.id != cpp.id)
            QVERIFY2(!r.evidence.exact, qPrintable(r.title));
    }
    results = find(QStringLiteral("a.b/c"));
    QCOMPARE(results.first().id, path.id);
    QVERIFY(results.first().evidence.exact);
    for (const SearchResult &r : std::as_const(results)) {
        if (r.id != path.id)
            QVERIFY2(!r.evidence.exact, qPrintable(r.title));
    }
    Q_UNUSED(vitamin);
    Q_UNUSED(letters);

    // Two identifiers: the memory with both comes first.
    const Memory both = add(QStringLiteral("PIVN-899 was fixed in v2.3.1."));
    const Memory one = add(QStringLiteral("v2.3.1 shipped on Monday."));
    results = find(QStringLiteral("PIVN-899 v2.3.1"));
    QCOMPARE(results.first().id, both.id);
    QCOMPARE(results.first().evidence.exactTerms, 2);
    Q_UNUSED(one);

    // Identifiers in the title and in the keywords count.
    const Memory inTitle = add(QStringLiteral("Body without it."), QStringLiteral("general"), QStringLiteral("About ZX-81"));
    const Memory inKeywords = add(QStringLiteral("Body without it either."), QStringLiteral("general"), {}, QStringLiteral("retro, QL-1984"));
    QVERIFY(find(QStringLiteral("zx-81")).first().evidence.exact);
    QCOMPARE(find(QStringLiteral("zx-81")).first().id, inTitle.id);
    QCOMPARE(find(QStringLiteral("ql-1984")).first().id, inKeywords.id);
    // But a term does not match across the title, keywords and body glued together.
    add(QStringLiteral("81 is the start of the body."), QStringLiteral("general"), QStringLiteral("Ends with ZX-"));
    for (const SearchResult &r : find(QStringLiteral("ZX-81")))
        QVERIFY(r.id == inTitle.id || !r.evidence.exact);
}

void SearchTest::capitalsAndShortWordsStandAlone()
{
    const Memory api = add(QStringLiteral("The public API is versioned."));
    const Memory capital = add(QStringLiteral("The capital of France is Paris; rapid transit is good there."));
    QCOMPARE(findIds(QStringLiteral("API")), QStringList{api.id}); // not inside "capital" or "rapid"
    Q_UNUSED(capital);

    const Memory go = add(QStringLiteral("The backend is written in Go."));
    const Memory category = add(QStringLiteral("Every category is going to be reviewed long ago."));
    QCOMPARE(findIds(QStringLiteral("go")), QStringList{go.id});
    Q_UNUSED(category);

    // A number stands alone too; one or two digits are not an identifier at all.
    const Memory year = add(QStringLiteral("Moved to Madrid in 2019."));
    const Memory serial = add(QStringLiteral("Serial 120193 on the back."));
    QList<SearchResult> results = find(QStringLiteral("2019"));
    QCOMPARE(idsOf(results), QStringList{year.id});
    QVERIFY(results.first().evidence.exact);
    Q_UNUSED(serial);
    const Memory three = add(QStringLiteral("There are 3 steps."));
    results = find(QStringLiteral("3"));
    QCOMPARE(idsOf(results), QStringList{three.id}); // found as a word
    QVERIFY(!results.first().evidence.exact);

    // Stopwords are never identifiers, however short or loud.
    add(QStringLiteral("Note that mentions the weather."));
    for (const SearchResult &r : find(QStringLiteral("THE")))
        QVERIFY(!r.evidence.exact);
    for (const SearchResult &r : find(QStringLiteral("el")))
        QVERIFY(!r.evidence.exact);

    // Shouting is not a list of acronyms.
    const Memory login = add(QStringLiteral("Blogins and weblogin are not the login page."));
    for (const SearchResult &r : find(QStringLiteral("FIX THE LOGIN BUG NOW")))
        QVERIFY2(!r.evidence.exact, qPrintable(r.title));
    // ...but one acronym in a normal sentence is.
    QVERIFY(find(QStringLiteral("how does the API work")).first().evidence.exact);
    Q_UNUSED(login);

    // In Injection mode a short plain word is not an identifier; one with a symbol or in capitals is.
    const Memory app = add(QStringLiteral("The app icon is blue."));
    for (const SearchResult &r : find(QStringLiteral("fix the bug in the app"), SearchMode::Injection))
        QVERIFY2(!r.evidence.exact, qPrintable(r.title));
    QVERIFY(find(QStringLiteral("fix the bug in the app")).first().evidence.exact); // Explicit
    QCOMPARE(find(QStringLiteral("fix the bug in the app")).first().id, app.id);
    QVERIFY(find(QStringLiteral("what does the API return"), SearchMode::Injection).first().evidence.exact);
    const Memory cpp = add(QStringLiteral("Prefers C++ for the engine."));
    const QList<SearchResult> injected = find(QStringLiteral("how should I write this in c++"), SearchMode::Injection);
    QCOMPARE(injected.first().id, cpp.id);
    QVERIFY(injected.first().evidence.exact);
}

void SearchTest::identifiersIgnoreCaseBeyondAscii()
{
    const Memory lower = add(QStringLiteral("el cañón-7 está en el almacén"));
    const Memory upper = add(QStringLiteral("REFERENCIA ÑU-42 PENDIENTE"));
    const Memory greek = add(QStringLiteral("Το μοντέλο ΣΊΓΜΑ-9 είναι παλιό"));

    QList<SearchResult> results = find(QStringLiteral("CAÑÓN-7"));
    QCOMPARE(results.first().id, lower.id);
    QVERIFY(results.first().evidence.exact);

    results = find(QStringLiteral("ñu-42"));
    QCOMPARE(results.first().id, upper.id);
    QVERIFY(results.first().evidence.exact);

    results = find(QStringLiteral("σίγμα-9"));
    QCOMPARE(results.first().id, greek.id);
    QVERIFY(results.first().evidence.exact);
}

void SearchTest::likeWildcardsAreLiteral()
{
    const Memory literal = add(QStringLiteral("Coupon 50%_off is valid today."));
    const Memory lookalike = add(QStringLiteral("Coupon 50XYoff and 500 off are different."));

    const QList<SearchResult> results = find(QStringLiteral("50%_off"));
    QCOMPARE(results.first().id, literal.id);
    QVERIFY(results.first().evidence.exact);
    for (const SearchResult &r : results) {
        if (r.id == lookalike.id)
            QVERIFY(!r.evidence.exact);
    }
}

void SearchTest::diacritics_data()
{
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("query");

    QTest::newRow("poliza finds póliza") << QStringLiteral("La póliza del coche vence en marzo.") << QStringLiteral("poliza");
    QTest::newRow("póliza finds poliza") << QStringLiteral("La poliza del coche vence en marzo.") << QStringLiteral("póliza");
    QTest::newRow("upper case") << QStringLiteral("La póliza del coche vence en marzo.") << QStringLiteral("PÓLIZA");
    QTest::newRow("upper case stored") << QStringLiteral("LA PÓLIZA DEL COCHE VENCE EN MARZO.") << QStringLiteral("poliza");
    QTest::newRow("ñ") << QStringLiteral("El cañón está en el garaje.") << QStringLiteral("canon");
    QTest::newRow("ü") << QStringLiteral("El pingüino del logo.") << QStringLiteral("pinguino");
    QTest::newRow("decomposed query") << QStringLiteral("La póliza del coche vence en marzo.") << QStringLiteral("po\u0301liza");
    QTest::newRow("decomposed stored") << QStringLiteral("La po\u0301liza del coche vence en marzo.") << QStringLiteral("p\u00F3liza");
    QTest::newRow("french") << QStringLiteral("Le rendez-vous chez le médecin généraliste.") << QStringLiteral("medecin");
    QTest::newRow("german") << QStringLiteral("Die Müllabfuhr kommt dienstags.") << QStringLiteral("mullabfuhr");
}

void SearchTest::diacritics()
{
    QFETCH(QString, stored);
    QFETCH(QString, query);

    const Memory wanted = add(stored);
    add(QStringLiteral("Otra nota sin relación."));
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        Search search(t->db, t->clock);
        SearchTuning tuning;
        tuning.bm25Threshold = ModeValue{0.0, 0.0};
        search.setTuning(tuning);
        QCOMPARE(idsOf(run(search, request(query, mode))), QStringList{wanted.id});
    }
}

void SearchTest::pluralForms_data()
{
    QTest::addColumn<QString>("stored");
    QTest::addColumn<QString>("query");

    QTest::newRow("issues finds issue") << QStringLiteral("Set the issue type with the API.") << QStringLiteral("issues");
    QTest::newRow("issue finds issues") << QStringLiteral("Triage new issues every week.") << QStringLiteral("issue");
    QTest::newRow("labels finds label") << QStringLiteral("Never create a priority label.") << QStringLiteral("labels");
    QTest::newRow("priority finds priorities") << QStringLiteral("Assign priorities after triage.") << QStringLiteral("priority");
    QTest::newRow("priorities finds priority") << QStringLiteral("Every bug gets a priority.") << QStringLiteral("priorities");
    QTest::newRow("branch finds branches") << QStringLiteral("Delete merged branches.") << QStringLiteral("branch");
    QTest::newRow("boxes finds box") << QStringLiteral("The spare box is in the attic.") << QStringLiteral("boxes");
    QTest::newRow("notas finds nota") << QStringLiteral("Guarda la nota en el cajón.") << QStringLiteral("notas");
    QTest::newRow("versiones finds versión") << QStringLiteral("La versión mínima es macOS 15.") << QStringLiteral("versiones");
    QTest::newRow("papel finds papeles") << QStringLiteral("Los papeles del coche están en la guantera.") << QStringLiteral("papel");
}

void SearchTest::pluralForms()
{
    QFETCH(QString, stored);
    QFETCH(QString, query);

    const Memory wanted = add(stored);
    add(QStringLiteral("Otra nota sin relación."));
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        Search search(t->db, t->clock);
        SearchTuning tuning;
        tuning.bm25Threshold = ModeValue{0.0, 0.0};
        search.setTuning(tuning);
        QVERIFY2(idsOf(run(search, request(query, mode))).contains(wanted.id), qPrintable(query));
    }
}

void SearchTest::pluralFormsStayDistinct()
{
    addFiller(25);
    const auto rule = add("This project keeps a long list of conventions for its tracker, its releases, its builds, its "
                          "nightly jobs and its documentation, collected over several years of work. An issue must "
                          "have a label before triage.", "general", "Tracker conventions");
    const auto cache = add("The build tool keeps its cache in the home folder.", "general", "Build tool");
    const auto fresh = add("Start each new repository from the template.", "general", "New repository setup");
    Search search(t->db, t->clock);
    auto tuning = search.tuning();
    tuning.focused = true;
    search.setTuning(tuning);
    // The excerpt shows the sentence the plural forms matched.
    const auto found = run(search, request("issues labels", SearchMode::Explicit));
    QVERIFY(idsOf(found).contains(rule.id));
    QVERIFY(found.first().snippet.contains("label before triage"));
    // Two forms of one word are one keyword, so the one-word rule still asks for a note about it.
    QVERIFY(!idsOf(run(search, request("cache", SearchMode::Injection))).contains(cache.id));
    QVERIFY(!idsOf(run(search, request("cache caches", SearchMode::Injection))).contains(cache.id));
    // "news" is not a plural of "new", in either direction, and "windows" is usually the platform.
    QVERIFY(!idsOf(run(search, request("news", SearchMode::Injection))).contains(fresh.id));
    const auto digest = add("Read the weekly digest on Mondays.", "general", "News digest");
    const auto window = add("Remember where each window was.", "general", "Window positions");
    for (const auto mode : {SearchMode::Explicit, SearchMode::Injection}) {
        QVERIFY(!idsOf(run(search, request("new", mode))).contains(digest.id));
        QVERIFY(!idsOf(run(search, request("windows", mode))).contains(window.id));
    }
    // Overlapping forms are one keyword whichever comes first.
    const auto styles = add("Every widget inherits one base class from the theme module.", "general", "Theme module");
    for (const auto &query : {"class classes", "classes class"})
        QVERIFY2(!idsOf(run(search, request(query, SearchMode::Injection))).contains(styles.id), query);
    // A word that bridges two others joins all three into one keyword, in any order.
    const auto travel = add("The plan is in the folder.", "general", "Travel documents");
    for (const auto &query : {"plans plane planes", "planes plane plans", "plans planes plane"})
        QVERIFY2(!idsOf(run(search, request(query, SearchMode::Injection))).contains(travel.id), query);
    const auto release = add("La version mínima depende del instalador.", "general", "Instalador");
    QCOMPARE(idsOf(run(search, request("versions versiones", SearchMode::Injection))).contains(release.id),
             idsOf(run(search, request("version", SearchMode::Injection))).contains(release.id));
}

void SearchTest::pluralFormsSkipStopwords()
{
    // "notes" less its ending is "not", which nearly every note contains.
    add(QStringLiteral("It is not ready yet."));
    const Memory notes = add(QStringLiteral("Meeting notes live in the shared folder."));
    Search search(t->db, t->clock);
    SearchTuning open;
    open.bm25Threshold = ModeValue{0.0, 0.0};
    search.setTuning(open);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("notes"), SearchMode::Injection))), QStringList{notes.id});
}

void SearchTest::pluralFormsInRecall()
{
    // A long prompt needs two of its words in a note. Here only "label" is written the same way.
    addFiller(25);
    const auto fields = add("In the org, issue type and Priority are org-level fields. Never create a priority label.",
                            "project/player", "GitHub issue type and priority are org fields");
    add("Window size is restored on launch.", "project/player", "Window settings");
    Search search(t->db, t->clock);
    auto tuning = search.tuning();
    tuning.focused = true;
    search.setTuning(tuning);
    auto q = request("list me the issues to triage in this repo (triage label)", SearchMode::Injection);
    q.scope.folder.repoName = "player";
    QCOMPARE(idsOf(run(search, q)), QStringList{fields.id});
}

void SearchTest::stopwordOnlyQueries()
{
    const Memory english = add(QStringLiteral("What is it that the cat is on? It is the mat."));
    const Memory spanish = add(QStringLiteral("¿Qué es lo que hay en la mesa? Es el libro de la casa."));
    addFiller(3);

    Search search(t->db, t->clock);
    SearchTuning open;
    open.bm25Threshold = ModeValue{0.0, 0.0}; // even with the gate wide open
    search.setTuning(open);

    const QStringList stopwordOnly{
        QStringLiteral("the"), QStringLiteral("what is it"), QStringLiteral("What is THE, and of it?"),
        QStringLiteral("to be or not to be"), QStringLiteral("¿qué es lo que hay en la?"), QStringLiteral("el de la y que"),
        QStringLiteral("Qué"), QStringLiteral("don't you"), QStringLiteral("I"), QStringLiteral("a"),
    };
    for (const QString &query : stopwordOnly) {
        const auto found = search.run(request(query, SearchMode::Injection));
        VERIFY_OK(found);
        QVERIFY2(found->isEmpty(), qPrintable(query));
    }

    // Someone who searches for them explicitly gets them.
    QVERIFY(idsOf(run(search, request(QStringLiteral("the"), SearchMode::Explicit))).contains(english.id));
    QVERIFY(idsOf(run(search, request(QStringLiteral("qué es"), SearchMode::Explicit))).contains(spanish.id));

    // One real word among stopwords is enough, and the stopwords do not drag other notes in.
    QCOMPARE(idsOf(run(search, request(QStringLiteral("what is on the mat"), SearchMode::Injection))), QStringList{english.id});
    QCOMPARE(idsOf(run(search, request(QStringLiteral("¿qué hay en la mesa?"), SearchMode::Injection))), QStringList{spanish.id});
}

void SearchTest::naturalLanguageLookup()
{
    add("Use nettop to track VPN traffic.");
    add("Grant access to the calendar.");
    const auto device = add("Connect the phone over USB.", "general", "Samsung");
    const auto debug = add("Enable adb first.");
    const auto model = add("Spare device", "general", "Hardware", "FE23");
    const auto hits = find("adb access to samsung phone fe23");
    QCOMPARE(hits.size(), 3);
    for (const auto &hit : hits) {
        if (hit.id == device.id)
            QCOMPARE(hit.evidence.matchedTerms, QStringList({"samsung", "phone"}));
        else if (hit.id == debug.id)
            QCOMPARE(hit.evidence.matchedTerms, QStringList{"adb"});
        else {
            QCOMPARE(hit.id, model.id);
            QCOMPARE(hit.evidence.matchedTerms, QStringList{"fe23"});
        }
    }
    QCOMPARE(findIds("how to connect"), QStringList{device.id});
    add("Revisa la caja de herramientas.");
    const auto phone = add("Configuración del teléfono.");
    QCOMPARE(findIds("¿qué hay en el telefono?"), QStringList{phone.id});
}

void SearchTest::focusedSearch()
{
    const auto match = add("The CLI can edit notes.", "general", "Brain direction");
    add("Brain layout");
    add("PIVN-901 is an unrelated ticket");
    add("PIVN-9001 is a different ticket");
    const auto ticket = add("PIVN-900 is a release ticket");
    add("Continue processing the weekly report on Friday.");
    Search search(t->db, t->clock);
    auto tuning = search.tuning();
    tuning.focused = true;
    search.setTuning(tuning);
    auto lookup = [&](QString query) { return idsOf(run(search, request(query))); };
    QCOMPARE(lookup("brain cli usage"), QStringList{match.id});
    QCOMPARE(lookup("PIVN-900"), QStringList{ticket.id});
    QVERIFY(lookup("continue").isEmpty());
    QVERIFY(lookup("weekly sailing lessons").isEmpty());
    QVERIFY(lookup("brain MRI appointment").isEmpty());
    QVERIFY(lookup("Friday jazz rehearsal").isEmpty());
    add("Orchard layout");
    QVERIFY(lookup("orchard cli usage").isEmpty());
    const auto neighbor = add("Galaxy photo album");
    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1, 0};
    VERIFY_OK(t->store->putEmbedding(neighbor.id, embedder.model, neighbor.contentHash, {1, 0}));
    search.setEmbedder(&embedder);
    QVERIFY(lookup("Galaxy USB adapter").isEmpty());
    QCOMPARE(lookup("fotos espaciales"), QStringList{neighbor.id});
}

void SearchTest::focusedRecall()
{
    const auto target = add("Release 2 restored window size and position.", "project/orchard", "Stable version");
    const auto neighbour = add("Keep the window open.", "project/orchard", "Window settings");
    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1, 0};
    VERIFY_OK(t->store->putEmbedding(target.id, embedder.model, target.contentHash, {.6f, .8f}));
    VERIFY_OK(t->store->putEmbedding(neighbour.id, embedder.model, neighbour.contentHash, {1, 0}));
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    auto tuning = search.tuning();
    tuning.focused = true;
    tuning.bm25Threshold.injection = 0;
    tuning.cosineThreshold.injection = .85;
    tuning.semanticWindow = .04;
    tuning.rrfK = 5;
    search.setTuning(tuning);
    auto q = request("Which version restored window size and position?", SearchMode::Injection);
    q.scope.folder.repoName = "orchard";
    QCOMPARE(idsOf(run(search, q)), QStringList{target.id});
    q.mode = SearchMode::Explicit;
    QVERIFY(idsOf(run(search, q)).contains(neighbour.id));
    search.setEmbedder(nullptr);
    const auto stack = add("Retarget the stacked PR before merging.", "project/orchard");
    q.mode = SearchMode::Injection;
    q.query = "Why did my dependent pull request close?";
    QCOMPARE(idsOf(run(search, q)), QStringList{stack.id});
    addFiller(25);
    const auto policy = add("Review all deployment requests.", "project/orchard", "Production deployment requests");
    add("The process applies to production and deployment tooling.", "project/orchard", "Old notes");
    q.query = "How do I handle production deployment requests?";
    QCOMPARE(idsOf(run(search, q)), QStringList{policy.id});
}

void SearchTest::recallSentences()
{
    const auto names = QStringLiteral("Two VMs run our tests, Blue and Green.");
    const auto trigger = QStringLiteral("A v1.2.3 tag starts the publishing job.");
    const auto filler = QStringLiteral("Always check with the team before launching a new build. ").repeated(5);
    add(names + " " + filler + "Test the other VMs in a separate folder.", "general", "Test environments");
    add(filler + trigger + " The APK also works locally. " + filler, "general", "Build system");
    addFiller(20);
    Search search(t->db, t->clock);
    auto tuning = search.tuning();
    tuning.focused = true;
    tuning.bm25Threshold.injection = 0;
    search.setTuning(tuning);
    auto excerpt = [&](const QString &prompt) {
        return run(search, request(prompt, SearchMode::Injection)).value(0).snippet;
    };
    QCOMPARE(excerpt("Which VMs run our tests?"), names);
    QCOMPARE(excerpt("How do I trigger the APK publishing job?"), trigger);
}

void SearchTest::shortRefinements()
{
    const auto both = add("The CLI can edit notes.", "general", "Brain app direction");
    add("Brain main view");
    add("Brain feature ideas");
    const auto other = add("Use the GitHub CLI for issues", "prefs");
    const auto unrelated = add("A high vector score alone");
    QCOMPARE(find("brain").size(), 3);
    QCOMPARE(findIds("brain cli"), QStringList{both.id});
    QCOMPARE(findIds("CLI brain"), QStringList{both.id});

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1, 0};
    for (const auto &m : {other, unrelated})
        VERIFY_OK(t->store->putEmbedding(m.id, embedder.model, m.contentHash, {1, 0}));
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    auto tuning = search.tuning();
    tuning.candidateLimit = 1;
    tuning.bm25Threshold.injection = 0;
    search.setTuning(tuning);
    for (auto mode : {SearchMode::Explicit, SearchMode::Injection}) {
        const auto hits = run(search, request("brain cli", mode));
        QCOMPARE(idsOf(hits), QStringList{both.id});
        if (mode == SearchMode::Explicit)
            QCOMPARE(hits.first().evidence.matchedTerms, QStringList({"brain", "cli"}));
    }

    const auto winter = add("Mountain train route", "travel", "Winter journey");
    add("Winter timetable", "travel");
    add("Train delay alerts", "travel");
    QCOMPARE(findIds("winter train"), QStringList{winter.id});
    QCOMPARE(findIds("winter train route"), QStringList{winter.id});
    add("Winter train fares", "travel", {}, {}, Sensitivity::Private);
    QVERIFY(findIds("winter fares").contains(winter.id));
}

void SearchTest::implicitProjectNeedsVisibleEvidence()
{
    const auto general = add("Spring planting calendar", "general");
    add("Seasonal guide", "project/spring", {}, {}, Sensitivity::Private);
    FakeEmbedder embedder;
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    auto r = request("planting in spring");
    QCOMPARE(idsOf(run(search, r)), QStringList{general.id});
    QCOMPARE(embedder.lastText, r.query);
    r.includePrivate = true;
    QVERIFY(run(search, r).isEmpty());
    QCOMPARE(embedder.lastText, "planting");
    r.scope = scopeOf({"general"});
    QCOMPARE(idsOf(run(search, r)), QStringList{general.id});
    QCOMPARE(embedder.lastText, r.query);
}

void SearchTest::projectAndSubject()
{
    const auto player = add("Use gh pr merge here.", "project/player/releases");
    auto fields = draft("Always use the GitHub CLI for repository operations.", "prefs");
    fields.kind = Kind::Preference;
    const auto pref = t->store->create(fields, theUser());
    VERIFY_OK(pref);
    const auto other = add("gh cli usage on Player repo", "project/player-tools");
    add("CLI usage and flags for another tool.", "project/player");
    add("Player repository layout", "project/player");
    add("Usage data for the week.");
    auto ids = findIds("gh cli usage");
    ids.sort();
    auto expected = QStringList{player.id, pref->id, other.id};
    expected.sort();
    QCOMPARE(ids, expected);
    expected.removeAll(other.id);
    for (const auto &query : {"gh cli usage on player repo", "GitHub CLI in the Player repository",
                              "gh cli usage for 406labs/player project", "repo:player gh cli usage",
                              "uso de gh cli en el proyecto Player", "gh cli usage in player", "gh cli usage on Player?",
                              "gh cli usage for 406labs/player", "uso de gh cli en Player", "player gh cli usage"}) {
        ids = findIds(query);
        ids.sort();
        QCOMPARE(ids, expected);
    }
    QCOMPARE(findIds("gh cli usage on unknown repo"), QStringList{pref->id});
    Search search(t->db, t->clock);
    auto r = request("gh cli usage on player repo");
    r.areaFilter = "project";
    QCOMPARE(idsOf(run(search, r)), QStringList{player.id});
    r.scope = scopeOf({"project"}, {"project/player"});
    QVERIFY(run(search, r).isEmpty());
    QVERIFY(findIds("gh cli usage in this repo").contains(other.id));
}

void SearchTest::namedTool()
{
    const auto local = add("aws s3 sync copies the assets", "project/shop");
    const auto other = add("AWS CLI usage for deployments", "project/docs");
    add("Check CLI usage for the build script", "project/shop");
    add("Old commands for flaws", "project/shop");
    QCOMPARE(findIds("aws CLI usage").size(), 2);
    QCOMPARE(findIds("AWS cli commands on shop repo"), QStringList{local.id});
    QCOMPARE(findIds("aws cli examples repo:docs"), QStringList{other.id});
    QCOMPARE(findIds("cli").size(), 2);
    const auto named = add("Command for synchronizing assets", "project/local");
    QCOMPARE(findIds("assets repo:local"), QStringList{named.id});
}

void SearchTest::importedProjects()
{
    auto imported = [&](QString area, QString agent, QString ref, QString body) {
        auto p = t->store->propose(addRequest(body, area), Actor::forImport(ref, agent));
        VERIFY_OK(p);
        VERIFY_OK(t->store->accept(p->id, theUser()));
    };
    imported("general", "claude", "/projects/player/memory/test.md", "Shortcut for navigating chapters.");
    imported("general", "claude", "/projects/reader/memory/test.md", "Shortcut for navigating books.");
    imported("project/player-fullscreen-resume-history", "codex", "task", "Shortcut in fullscreen.");
    imported("project/player-tools", "codex", "task", "Shortcut in a sibling project.");
    imported("project/player-tools-build-settings", "codex", "task", "Shortcut in a related tool.");
    add("Known tool", "project/player-tools");
    auto r = request("shortcut in the player project");
    r.includePrivate = true;
    Search search(t->db, t->clock);
    const auto hits = run(search, r);
    QCOMPARE(hits.size(), 2);
    r.query = "shortcut in player";
    QCOMPARE(idsOf(run(search, r)), idsOf(hits));
    for (const auto &hit : hits)
        QVERIFY(hit.snippet.contains("chapters") || hit.snippet.contains("fullscreen"));
}

void SearchTest::scopedVectorSearch()
{
    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1, 0};
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    auto tuning = search.tuning();
    tuning.candidateLimit = 1;
    search.setTuning(tuning);
    const auto visible = add("Bring back subtitles", "project/media-player");
    VERIFY_OK(t->store->putEmbedding(visible.id, embedder.model, visible.contentHash, {0.8f, 0.6f}));
    for (const auto &m : {add("Restore captions", "project/reader"),
                          add("Old settings", "project/media-player", {}, {}, Sensitivity::Private),
                          add("Account details", "project/media-player", {}, {}, Sensitivity::Sealed),
                          add("Caption prefs", "prefs", {}, {}, Sensitivity::Private)}) {
        VERIFY_OK(t->store->putEmbedding(m.id, embedder.model, m.contentHash, {1, 0}));
    }
    for (auto mode : {SearchMode::Explicit, SearchMode::Injection}) {
        auto r = request("restore captions on media-player repo", mode);
        QCOMPARE(idsOf(run(search, r)), QStringList{visible.id});
        QCOMPARE(embedder.lastText, "restore captions");
        r.query = "restore captions in media-player";
        QCOMPARE(idsOf(run(search, r)), QStringList{visible.id});
        QCOMPARE(embedder.lastText, "restore captions");
        r.query = "gh cli usage on media-player repo";
        QVERIFY(run(search, r).isEmpty());
        r.query = "restore captions project:media-player";
        r.scope = scopeOf({"project/reader", "prefs"});
        r.includePrivate = true;
        QVERIFY(run(search, r).isEmpty());
    }
}

void SearchTest::titleAndKeywordsOutweighTheBody()
{
    // The same word once in each; the rest of the text has the same length.
    const Memory inBody = add(QStringLiteral("alpha beta zanahoria delta epsilon"), QStringLiteral("general"),
                              QStringLiteral("uno dos tres"), QStringLiteral("k1, k2"));
    const Memory inTitle = add(QStringLiteral("alpha beta gamma delta epsilon"), QStringLiteral("general"),
                               QStringLiteral("uno zanahoria tres"), QStringLiteral("k1, k2"));
    const Memory inKeywords = add(QStringLiteral("alpha beta gamma delta epsilon"), QStringLiteral("general"),
                                  QStringLiteral("uno dos tres"), QStringLiteral("k1, zanahoria"));
    addFiller(5);

    const QList<SearchResult> results = find(QStringLiteral("zanahoria"));
    QCOMPARE(idsOf(results), QStringList({inTitle.id, inKeywords.id, inBody.id}));
    QVERIFY(*results.at(0).evidence.bm25 > *results.at(1).evidence.bm25);
    QVERIFY(*results.at(1).evidence.bm25 > *results.at(2).evidence.bm25);
}

void SearchTest::theGate()
{
    // Forty notes share "common"; one of them also has the rare word.
    addFiller(40);
    const Memory rare = add(QStringLiteral("The common garden also has a quetzal feeder."));

    Search search(t->db, t->clock);
    SearchTuning tuning;
    tuning.candidateLimit = 100;
    search.setTuning(tuning);
    // Keep both groups eligible so this test isolates the raw score gate.
    SearchRequest r = request(QStringLiteral("quetzal or common"));
    r.limit = 100;

    // Explicit, default thresholds: every keyword match is eligible, best first.
    QList<SearchResult> results = run(search, r);
    QCOMPARE(results.size(), 41);
    QCOMPARE(results.first().id, rare.id);
    const double best = *results.first().evidence.bm25;
    const double worst = *results.last().evidence.bm25;
    QVERIFY(best > worst);

    // A threshold between the two keeps the strong match and drops the weak ones.
    tuning.bm25Threshold = ModeValue{(best + worst) / 2.0, (best + worst) / 2.0};
    search.setTuning(tuning);
    QCOMPARE(idsOf(run(search, r)), QStringList{rare.id});

    // "At least": exactly at the threshold is eligible, just above it is not.
    tuning.bm25Threshold = ModeValue{best, best};
    search.setTuning(tuning);
    QCOMPARE(idsOf(run(search, r)), QStringList{rare.id});
    tuning.bm25Threshold = ModeValue{std::nextafter(best, best + 1.0), 0.0};
    search.setTuning(tuning);
    QVERIFY(run(search, r).isEmpty());

    // The thresholds are per mode.
    r.mode = SearchMode::Injection;
    QCOMPARE(run(search, r).size(), 41);

    // Weak evidence does not add up: the limit is not filled with ineligible candidates.
    tuning.bm25Threshold = ModeValue{(best + worst) / 2.0, (best + worst) / 2.0};
    search.setTuning(tuning);
    r.limit = 10;
    QCOMPARE(run(search, r).size(), 1);
}

void SearchTest::closeParaphraseNeedsAgreement()
{
    const auto best = add("The shed has violet lanterns.", "general", "Orchard");
    const auto incidental = add("Notes about the lake and a long walk past violet lanterns.", "general", "Trail");
    addFiller(10);
    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.f, 0.f};
    VERIFY_OK(t->store->putEmbedding(best.id, embedder.model, best.contentHash, {.83f, .5578f}));
    VERIFY_OK(t->store->putEmbedding(incidental.id, embedder.model, incidental.contentHash, {.82f, .5724f}));
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    SearchTuning tuning;
    tuning.focused = true;
    tuning.requireTwoKeywords = true;
    tuning.cosineThreshold.injection = .85;
    tuning.semanticWindow = .04;
    tuning.bm25Threshold.injection = 0;
    search.setTuning(tuning);
    auto query = request("Find the violet lanterns", SearchMode::Injection);
    QCOMPARE(idsOf(run(search, query)), QStringList{best.id});
    // Both candidates are close, but the two retrievers now disagree on the winner.
    VERIFY_OK(t->store->putEmbedding(incidental.id, embedder.model, incidental.contentHash, {.84f, .5426f}));
    QVERIFY(run(search, query).isEmpty());
}

void SearchTest::injectionIsStricterThanExplicit()
{
    const SearchTuning defaults;
    QVERIFY(defaults.bm25Threshold.injection > defaults.bm25Threshold.explicitSearch);
    QVERIFY(defaults.cosineThreshold.injection > defaults.cosineThreshold.explicitSearch);
    QVERIFY(defaults.shortWordsExact.explicitSearch && !defaults.shortWordsExact.injection);
    QCOMPARE(defaults.rrfK, 60);

    addFiller(40);
    const Memory rare = add(QStringLiteral("The common garden also has a quetzal feeder."));

    // With the default tuning: a word that is in nearly every note injects nothing, a rare word
    // does, and an explicit search finds both.
    QVERIFY(find(QStringLiteral("common"), SearchMode::Injection).isEmpty());
    QVERIFY(find(QStringLiteral("tell me about the common things"), SearchMode::Injection).isEmpty());
    QCOMPARE(findIds(QStringLiteral("where is the quetzal feeder"), SearchMode::Injection), QStringList{rare.id});
    QVERIFY(find(QStringLiteral("common")).size() > 10);

    // Whatever the query, Injection never returns something Explicit would not.
    const QStringList queries{QStringLiteral("common"), QStringLiteral("quetzal"), QStringLiteral("garden plants day"),
                              QStringLiteral("filler note 1003"), QStringLiteral("the quetzal and the common garden")};
    for (const QString &query : queries) {
        Search search(t->db, t->clock);
        SearchRequest r = request(query, SearchMode::Explicit);
        r.limit = 200;
        SearchTuning wide;
        wide.candidateLimit = 200;
        search.setTuning(wide);
        const QStringList explicitIds = idsOf(run(search, r));
        r.mode = SearchMode::Injection;
        for (const QString &id : idsOf(run(search, r)))
            QVERIFY2(explicitIds.contains(id), qPrintable(query));
    }
}

void SearchTest::exactHitsPassTheGate()
{
    addFiller(10);
    const Memory ticket = add(QStringLiteral("Common ticket PIVN-899 about the common garden."));

    Search search(t->db, t->clock);
    SearchTuning tuning;
    tuning.bm25Threshold = ModeValue{1e9, 1e9}; // no keyword score can pass
    tuning.cosineThreshold = ModeValue{2.0, 2.0};
    search.setTuning(tuning);

    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        QVERIFY(run(search, request(QStringLiteral("common garden"), mode)).isEmpty());
        const QList<SearchResult> results = run(search, request(QStringLiteral("common PIVN-899"), mode));
        QCOMPARE(idsOf(results), QStringList{ticket.id});
        QVERIFY(results.first().evidence.exact);
        QVERIFY(results.first().evidence.bm25.has_value()); // reported even though it did not pass
    }
}

void SearchTest::rrfOrdering()
{
    // Keyword order: `words` first (the terms are in its title), `literal` second.
    // Identifier order: only `literal` has the identifier as written.
    const Memory words = add(QStringLiteral("Deploy notes."), QStringLiteral("general"), QStringLiteral("PIVN 899 deploy deploy"));
    const Memory literal = add(QStringLiteral("Some unrelated sentences first. Then: see PIVN-899 for the deploy."));
    const Memory weak = add(QStringLiteral("A long note about many other things that mentions a deploy once near the end of it."));
    addFiller(6);

    // Keyword retriever alone.
    Search search(t->db, t->clock);
    SearchTuning keywordsOnly;
    keywordsOnly.maxIdentifierTerms = 0;
    search.setTuning(keywordsOnly);
    QList<SearchResult> results = run(search, request(QStringLiteral("deploy PIVN-899")));
    QCOMPARE(idsOf(results), QStringList({words.id, literal.id, weak.id}));
    QCOMPARE(results.at(0).score, 1.0 / 61.0);
    QCOMPARE(results.at(1).score, 1.0 / 62.0);
    QCOMPARE(results.at(2).score, 1.0 / 63.0);

    // With the identifier retriever, `literal` is second on one list and first on the other,
    // which beats first on one list only.
    search.setTuning(SearchTuning());
    results = run(search, request(QStringLiteral("deploy PIVN-899")));
    QCOMPARE(idsOf(results), QStringList({literal.id, words.id, weak.id}));
    QCOMPARE(results.at(0).score, 1.0 / 62.0 + 1.0 / 61.0);
    QCOMPARE(results.at(1).score, 1.0 / 61.0);
    QCOMPARE(results.at(2).score, 1.0 / 63.0);
    QVERIFY(results.at(0).evidence.exact);
    QVERIFY(!results.at(1).evidence.exact);

    // k is the tuning's.
    SearchTuning smallK;
    smallK.rrfK = 1;
    search.setTuning(smallK);
    results = run(search, request(QStringLiteral("deploy PIVN-899")));
    QCOMPARE(results.at(0).score, 1.0 / 3.0 + 1.0 / 2.0);
}

void SearchTest::exactFirstOnTies()
{
    // `byWord` is first on the keyword list and absent from the identifier list; `byId` is the
    // reverse (the identifier sits inside longer tokens, so no keyword matches it). Same score.
    const Memory byWord = add(QStringLiteral("The deploy checklist."));
    const Memory byId = add(QStringLiteral("Label printed as REFQX-7B on the box."));
    addFiller(4);

    const QList<SearchResult> results = find(QStringLiteral("deploy QX-7"));
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.at(0).score, results.at(1).score);
    QCOMPARE(idsOf(results), QStringList({byId.id, byWord.id}));
    QVERIFY(results.at(0).evidence.exact);
    QVERIFY(!results.at(0).evidence.bm25.has_value());
    QVERIFY(results.at(1).evidence.bm25.has_value());

    // Whichever was created first.
    const Memory laterWord = add(QStringLiteral("Rollback checklist."));
    const Memory earlierId = add(QStringLiteral("Stamped REFZK-3B underneath."));
    Q_UNUSED(laterWord);
    QCOMPARE(find(QStringLiteral("ZK-3 rollback")).first().id, earlierId.id);
}

void SearchTest::vectorsFromAFakeEmbedder()
{
    const Memory close = add(QStringLiteral("We renew the vehicle cover each spring."));
    const Memory far = add(QStringLiteral("The bread recipe needs 500 g of flour."));
    const Memory middle = add(QStringLiteral("Tyres were changed in autumn."));
    const Memory none = add(QStringLiteral("A note that was never embedded."));

    FakeEmbedder embedder;
    VERIFY_OK(t->store->putEmbedding(close.id, embedder.model, close.contentHash, {1.0f, 0.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(far.id, embedder.model, far.contentHash, {0.0f, 1.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(middle.id, embedder.model, middle.contentHash, {0.6f, 0.8f, 0.0f}));
    // None of the query's words is in any note: only the vectors can find something.
    embedder.byText.insert(QStringLiteral("seguro automovil"), {1.0f, 0.0f, 0.0f});

    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    SearchTuning tuning;
    tuning.cosineThreshold = ModeValue{0.5, 0.9};
    tuning.embedTimeoutMs = ModeValue{1e9, 1e9};
    search.setTuning(tuning);

    QList<SearchResult> results = run(search, request(QStringLiteral("seguro automovil")));
    QCOMPARE(embedder.calls, 1);
    QCOMPARE(embedder.lastText, QStringLiteral("seguro automovil"));
    QVERIFY(!embedder.sawExpiredDeadline);
    QCOMPARE(idsOf(results), QStringList({close.id, middle.id})); // cosine 1.0 and 0.6; 0.0 is no evidence
    QVERIFY(!results.at(0).evidence.bm25.has_value());
    QVERIFY(!results.at(0).evidence.exact);
    QVERIFY(std::abs(*results.at(0).evidence.cosine - 1.0) < 1e-6);
    QVERIFY(std::abs(*results.at(1).evidence.cosine - 0.6) < 1e-6);
    QCOMPARE(results.at(0).score, 1.0 / 61.0);
    QCOMPARE(results.at(1).score, 1.0 / 62.0);

    // Injection asks for more.
    results = run(search, request(QStringLiteral("seguro automovil"), SearchMode::Injection));
    QCOMPARE(idsOf(results), QStringList{close.id});

    // A query the embedder knows nothing about, and no embedder at all.
    QVERIFY(run(search, request(QStringLiteral("palabra desconocida"))).isEmpty());
    search.setEmbedder(nullptr);
    QVERIFY(run(search, request(QStringLiteral("seguro automovil"))).isEmpty());

    // A query without a usable word is not embedded.
    search.setEmbedder(&embedder);
    embedder.fallback = std::vector<float>{1.0f, 0.0f, 0.0f};
    const int callsBefore = embedder.calls;
    QVERIFY(run(search, request(QStringLiteral("?!"))).isEmpty());
    QVERIFY(run(search, request(QStringLiteral("what is it"), SearchMode::Injection)).isEmpty());
    QCOMPARE(embedder.calls, callsBefore);
    Q_UNUSED(none);
}

void SearchTest::vectorsRespectTheFilter()
{
    // Perfect vector matches that must not be seen.
    const Memory priv = add(QStringLiteral("Blood test results."), QStringLiteral("health"));
    const Memory outside = add(QStringLiteral("Client pricing."), QStringLiteral("work/secret-client"));
    const Memory sealed = add(QStringLiteral("Safe combination."), QStringLiteral("general"), {}, {}, Sensitivity::Sealed);
    const Memory archived = add(QStringLiteral("Old address."), QStringLiteral("general"));
    const Memory visible = add(QStringLiteral("Favourite colour."), QStringLiteral("general"));

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{0.0f, 1.0f};
    for (const Memory &m : {priv, outside, sealed, archived})
        VERIFY_OK(t->store->putEmbedding(m.id, embedder.model, m.contentHash, {0.0f, 1.0f}));
    VERIFY_OK(t->store->putEmbedding(visible.id, embedder.model, visible.contentHash, {0.6f, 0.8f}));
    VERIFY_OK(t->store->archive(archived.id, archived.rev, theUser()));

    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    SearchRequest r = request(QStringLiteral("xyzzy"));
    r.scope = ScopeDecision::fallback();
    r.includePrivate = true; // asked for, but this scope does not allow it
    QCOMPARE(idsOf(run(search, r)), QStringList{visible.id});

    r.scope = ScopeDecision::everything();
    QCOMPARE(run(search, r).size(), 3); // private and the client now; never sealed or archived
    QVERIFY(!idsOf(run(search, r)).contains(sealed.id));
    QVERIFY(!idsOf(run(search, r)).contains(archived.id));
}

void SearchTest::staleVectorsAreIgnored()
{
    const Memory memory = add(QStringLiteral("We renew the vehicle cover each spring."));
    const Memory other = add(QStringLiteral("Tyres were changed in autumn."));

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    VERIFY_OK(t->store->putEmbedding(memory.id, embedder.model, memory.contentHash, {1.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(other.id, embedder.model, other.contentHash, {0.8f, 0.6f}));

    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList({memory.id, other.id}));

    // The text changes; the vector still describes the old text and must not be used.
    MemoryPatch patch;
    patch.body = QStringLiteral("We cancelled the vehicle cover.");
    const auto updated = t->store->update(memory.id, memory.rev, patch, theUser());
    VERIFY_OK(updated);
    QVERIFY(updated->contentHash != memory.contentHash);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList{other.id});
    // Found by its words, it shows no cosine either.
    const QList<SearchResult> byWord = run(search, request(QStringLiteral("cancelled")));
    QCOMPARE(byWord.first().id, memory.id);
    QVERIFY(!byWord.first().evidence.cosine.has_value());

    // A change that leaves the text alone keeps the vector.
    MemoryPatch meta;
    meta.keywords = QStringLiteral("tyres");
    VERIFY_OK(t->store->update(other.id, other.rev, meta, theUser()));
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList{other.id});

    // An embedding computed from the old text arrives late: dropped, not stored.
    const Outcome late = t->store->putEmbedding(memory.id, embedder.model, memory.contentHash, {1.0f, 0.0f});
    QCOMPARE(late.code(), ResultCode::Conflict);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList{other.id});

    // Re-embedding the current text brings it back.
    VERIFY_OK(t->store->putEmbedding(memory.id, embedder.model, updated->contentHash, {1.0f, 0.0f}));
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList({memory.id, other.id}));

    // Restoring the old text does not resurrect a vector that was replaced.
    QCOMPARE(t->store->putEmbedding(QStringLiteral("m_nosuchid"), embedder.model, memory.contentHash, {1.0f}).code(),
             ResultCode::NotFound);
    QCOMPARE(t->store->putEmbedding(memory.id, QString(), updated->contentHash, {1.0f}).code(), ResultCode::Rejected);
    QCOMPARE(t->store->putEmbedding(memory.id, embedder.model, updated->contentHash, {}).code(), ResultCode::Rejected);
    QCOMPARE(t->store->putEmbedding(memory.id, embedder.model, updated->contentHash, {std::nanf("")}).code(), ResultCode::Rejected);
}

void SearchTest::vectorsOfOtherModelsAndShapesAreIgnored()
{
    const Memory otherModel = add(QStringLiteral("Embedded by an older model."));
    const Memory otherSize = add(QStringLiteral("Embedded with another dimension."));
    const Memory zero = add(QStringLiteral("Embedded as all zeros."));
    const Memory broken = add(QStringLiteral("Embedding blob is damaged."));
    const Memory good = add(QStringLiteral("Embedded properly."));

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    VERIFY_OK(t->store->putEmbedding(otherModel.id, QStringLiteral("older-model"), otherModel.contentHash, {1.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(otherSize.id, embedder.model, otherSize.contentHash, {1.0f, 0.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(zero.id, embedder.model, zero.contentHash, {0.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(broken.id, embedder.model, broken.contentHash, {1.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(good.id, embedder.model, good.contentHash, {1.0f, 0.0f}));
    {
        Statement st = t->db.prepare("UPDATE embeddings SET vector = x'010203' WHERE memory_id = ?1");
        st.bind(1, broken.id);
        QVERIFY(st.run());
    }

    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("xyzzy")))), QStringList{good.id});

    // A query vector that is unusable finds nothing and breaks nothing.
    for (const std::vector<float> &bad : {std::vector<float>{}, std::vector<float>{0.0f, 0.0f},
                                           std::vector<float>{std::nanf(""), 1.0f},
                                           std::vector<float>{std::numeric_limits<float>::infinity(), 1.0f}}) {
        embedder.fallback = bad;
        const auto found = search.run(request(QStringLiteral("xyzzy")));
        VERIFY_OK(found);
        QVERIFY(found->isEmpty());
    }
}

void SearchTest::embedderThatGivesNothing()
{
    const Memory memory = add(QStringLiteral("The heron lives by the river."));
    FakeEmbedder embedder;
    VERIFY_OK(t->store->putEmbedding(memory.id, embedder.model, memory.contentHash, {1.0f, 0.0f}));

    // No vector for the query: the other retrievers carry on.
    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    QList<SearchResult> results = run(search, request(QStringLiteral("heron")));
    QCOMPARE(idsOf(results), QStringList{memory.id});
    QVERIFY(!results.first().evidence.cosine.has_value());
    QCOMPARE(embedder.calls, 1);

    // The deadline is the tuning's. With none left, an embedder that honours it gives nothing.
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    embedder.honourDeadline = true;
    SearchTuning tuning;
    tuning.embedTimeoutMs = ModeValue{0.0, 0.0};
    search.setTuning(tuning);
    results = run(search, request(QStringLiteral("heron")));
    QVERIFY(embedder.sawExpiredDeadline);
    QVERIFY(!results.first().evidence.cosine.has_value());
    QVERIFY(run(search, request(QStringLiteral("xyzzy"))).isEmpty());

    tuning.embedTimeoutMs = ModeValue{1e9, 1e9};
    search.setTuning(tuning);
    results = run(search, request(QStringLiteral("heron")));
    QVERIFY(!embedder.sawExpiredDeadline);
    QVERIFY(results.first().evidence.cosine.has_value());
}

void SearchTest::vectorsJoinTheFusion()
{
    // Keyword order: wordy, then both. Vector order: both, then meaning.
    const Memory wordy = add(QStringLiteral("Notes."), QStringLiteral("general"), QStringLiteral("Insurance insurance"));
    const Memory both = add(QStringLiteral("Somewhere in a longer text the word insurance appears once."));
    const Memory meaning = add(QStringLiteral("We renew the vehicle cover each spring."));
    addFiller(4);

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    VERIFY_OK(t->store->putEmbedding(both.id, embedder.model, both.contentHash, {1.0f, 0.0f}));
    VERIFY_OK(t->store->putEmbedding(meaning.id, embedder.model, meaning.contentHash, {0.8f, 0.6f}));
    VERIFY_OK(t->store->putEmbedding(wordy.id, embedder.model, wordy.contentHash, {-1.0f, 0.0f}));

    Search search(t->db, t->clock);
    search.setEmbedder(&embedder);
    const QList<SearchResult> results = run(search, request(QStringLiteral("insurance")));
    QCOMPARE(idsOf(results), QStringList({both.id, wordy.id, meaning.id}));
    QCOMPARE(results.at(0).score, 1.0 / 62.0 + 1.0 / 61.0);
    QCOMPARE(results.at(1).score, 1.0 / 61.0);
    QCOMPARE(results.at(2).score, 1.0 / 62.0);
    // A candidate found by its words shows its cosine even when the vectors did not propose it.
    QVERIFY(std::abs(*results.at(1).evidence.cosine + 1.0) < 1e-6);
    QVERIFY(!results.at(2).evidence.bm25.has_value());

    // With every threshold out of reach nothing is eligible, whatever the ranks say.
    SearchTuning closed;
    closed.bm25Threshold = ModeValue{1e9, 1e9};
    closed.cosineThreshold = ModeValue{1.5, 1.5};
    search.setTuning(closed);
    QVERIFY(run(search, request(QStringLiteral("insurance"))).isEmpty());

    // Only the vector threshold open: the two with a good cosine pass; the keyword rank of
    // `both` still counts towards its place.
    closed.cosineThreshold = ModeValue{0.5, 0.5};
    search.setTuning(closed);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("insurance")))), QStringList({both.id, meaning.id}));
}

void SearchTest::vectorCodec()
{
    const std::vector<float> vector{0.0f, 1.0f, -2.5f, 3.4028235e38f, 1e-30f};
    const QByteArray blob = embedding::encode(vector);
    QCOMPARE(blob.size(), qsizetype(vector.size() * 4));
    // Little-endian IEEE 754: 1.0f is 00 00 80 3f.
    QCOMPARE(blob.mid(4, 4), QByteArray::fromHex("0000803f"));
    QCOMPARE(*embedding::decode(blob), vector);

    QVERIFY(!embedding::decode(QByteArray()).has_value());
    QVERIFY(!embedding::decode(QByteArray("abc")).has_value());
    QVERIFY(!embedding::decode(QByteArray("abcde")).has_value());

    QVERIFY(std::abs(*embedding::cosine({1.0f, 0.0f}, {1.0f, 0.0f}) - 1.0) < 1e-9);
    QVERIFY(std::abs(*embedding::cosine({1.0f, 0.0f}, {0.0f, 1.0f})) < 1e-9);
    QVERIFY(std::abs(*embedding::cosine({1.0f, 0.0f}, {-3.0f, 0.0f}) + 1.0) < 1e-9);
    QVERIFY(std::abs(*embedding::cosine({2.0f, 0.0f}, {5.0f, 0.0f}) - 1.0) < 1e-9); // length does not matter
    QVERIFY(!embedding::cosine({1.0f}, {1.0f, 0.0f}).has_value());
    QVERIFY(!embedding::cosine({}, {}).has_value());
    QVERIFY(!embedding::cosine({0.0f, 0.0f}, {1.0f, 0.0f}).has_value());
    QVERIFY(!embedding::cosine({std::nanf(""), 0.0f}, {1.0f, 0.0f}).has_value());
}

void SearchTest::snippets()
{
    QStringList before, after;
    for (int i = 0; i < 80; ++i) {
        before << QStringLiteral("before%1").arg(i);
        after << QStringLiteral("after%1").arg(i);
    }
    const QString body = before.join(QLatin1Char(' ')) + QStringLiteral("\n\nthe unique   marker\txylophone appears here\n")
                         + after.join(QLatin1Char(' '));
    const Memory memory = add(body, QStringLiteral("general"), QStringLiteral("Long note"));

    QString snippet = find(QStringLiteral("xylophone")).first().snippet;
    QVERIFY2(snippet.contains(QStringLiteral("unique marker xylophone appears here")), qPrintable(snippet)); // one line, single spaces
    QVERIFY(!snippet.contains(QLatin1Char('\n')) && !snippet.contains(QLatin1Char('\t')));
    QVERIFY(snippet.startsWith(QChar(0x2026)) && snippet.endsWith(QChar(0x2026)));
    QVERIFY2(snippet.size() <= 202 && snippet.size() >= 150, qPrintable(QString::number(snippet.size())));
    // Cut at word boundaries: every word in it is a whole word of the body.
    const QStringList bodyWords = body.simplified().split(QLatin1Char(' '));
    for (const QString &word : snippet.mid(1, snippet.size() - 2).split(QLatin1Char(' '), Qt::SkipEmptyParts))
        QVERIFY2(bodyWords.contains(word), qPrintable(word));
    // The match is roughly in the middle.
    const qsizetype at = snippet.indexOf(QStringLiteral("xylophone"));
    QVERIFY2(at > 50 && at < 150, qPrintable(QString::number(at)));

    // A match near the start or the end: no ellipsis on that side.
    snippet = find(QStringLiteral("before0")).first().snippet;
    QVERIFY(snippet.startsWith(QStringLiteral("before0 before1")));
    QVERIFY(snippet.endsWith(QChar(0x2026)));
    snippet = find(QStringLiteral("after79")).first().snippet;
    QVERIFY(snippet.startsWith(QChar(0x2026)));
    QVERIFY(snippet.endsWith(QStringLiteral("after78 after79")));

    // An identifier is the anchor when there is one, wherever the other words are.
    const Memory withId = add(before.join(QLatin1Char(' ')) + QStringLiteral(" ticket PIVN-899 here ") + after.join(QLatin1Char(' ')),
                              QStringLiteral("general"), QStringLiteral("Ticket note"));
    snippet = find(QStringLiteral("before3 pivn-899")).first().snippet;
    QVERIFY2(snippet.contains(QStringLiteral("PIVN-899")), qPrintable(snippet));

    // The match is in the title only: the start of the body.
    snippet = find(QStringLiteral("\"Long note\"")).first().snippet;
    QVERIFY(snippet.startsWith(QStringLiteral("before0 before1")));
    QVERIFY(snippet.size() <= 201);

    // Several query words: the stretch with most of them.
    const Memory spread = add(QStringLiteral("gamma ") + before.join(QLatin1Char(' ')) + QStringLiteral(" alpha beta gamma together ")
                                  + after.join(QLatin1Char(' ')) + QStringLiteral(" alpha"),
                              QStringLiteral("general"), QStringLiteral("Spread"));
    snippet = find(QStringLiteral("alpha beta gamma")).first().snippet;
    QVERIFY2(snippet.contains(QStringLiteral("alpha beta gamma together")), qPrintable(snippet));

    // A short body is returned whole; the length is tunable.
    add(QStringLiteral("Short   and\nsweet zebra."), QStringLiteral("general"), QStringLiteral("Short"));
    QCOMPARE(find(QStringLiteral("zebra")).first().snippet, QStringLiteral("Short and sweet zebra."));
    Search search(t->db, t->clock);
    SearchTuning tuning;
    tuning.snippetChars = 60;
    search.setTuning(tuning);
    snippet = run(search, request(QStringLiteral("xylophone"))).first().snippet;
    QVERIFY(snippet.contains(QStringLiteral("xylophone")));
    QVERIFY(snippet.size() <= 62);
    Q_UNUSED(memory);
    Q_UNUSED(withId);
    Q_UNUSED(spread);
}

void SearchTest::snippetsStayWhole()
{
    // No spaces to cut at, and every character is a surrogate pair.
    QString emoji;
    for (int i = 0; i < 300; ++i)
        emoji += QString::fromUcs4(U"\U0001F600");
    add(emoji + QStringLiteral(" kiwi ") + emoji, QStringLiteral("general"), QStringLiteral("Emoji wall"));

    QString snippet = find(QStringLiteral("kiwi")).first().snippet;
    QVERIFY(snippet.contains(QStringLiteral("kiwi")));
    QVERIFY(snippet.size() <= 202);
    for (qsizetype i = 0; i < snippet.size(); ++i) {
        if (snippet.at(i).isHighSurrogate()) {
            QVERIFY2(i + 1 < snippet.size() && snippet.at(i + 1).isLowSurrogate(), "half an emoji at the end");
            ++i;
        } else {
            QVERIFY2(!snippet.at(i).isLowSurrogate(), "half an emoji at the start");
        }
    }
    QVERIFY(snippet.toUtf8() == QString::fromUtf8(snippet.toUtf8()).toUtf8()); // valid text

    // One enormous word.
    add(QString(5000, QLatin1Char('x')) + QStringLiteral(" mango"), QStringLiteral("general"), QStringLiteral("Wall of x"));
    snippet = find(QStringLiteral("mango")).first().snippet;
    QVERIFY(snippet.endsWith(QStringLiteral("mango")));
    QVERIFY(snippet.size() <= 202);

    // Right-to-left text.
    const QString arabic = QStringLiteral("هذه ملاحظة طويلة عن التأمين على السيارة ");
    add(arabic.repeated(20) + QStringLiteral("الكلمة المميزة زرافة هنا ") + arabic.repeated(20), QStringLiteral("general"),
        QStringLiteral("ملاحظة"));
    snippet = find(QStringLiteral("زرافة")).first().snippet;
    QVERIFY(snippet.contains(QStringLiteral("زرافة")));
    QVERIFY(snippet.size() <= 202);
}

void SearchTest::nastyQueries_data()
{
    QTest::addColumn<QString>("query");

    QTest::newRow("empty") << QString();
    QTest::newRow("null string") << QString(static_cast<const char *>(nullptr));
    QTest::newRow("space") << " ";
    QTest::newRow("white space") << " \t\r\n\v\f ";
    QTest::newRow("no-break spaces") << QStringLiteral("\u00A0\u2003\u3000");
    QTest::newRow("punctuation") << "!?.,;:-_()[]{}<>/\\|@#$%^&*+=~`'\"";
    QTest::newRow("only dashes") << "--- -- -";
    QTest::newRow("only dots") << "...";
    QTest::newRow("only quotes") << "\"\"\"\"\"\"";
    QTest::newRow("only emoji") << QString::fromUcs4(U"\U0001F600\U0001F680\U0001F1EA\U0001F1F8");
    QTest::newRow("emoji with joiners") << QString::fromUcs4(U"\U0001F468\u200D\U0001F469\u200D\U0001F467");
    QTest::newRow("nul") << QString(1, QChar(0));
    QTest::newRow("nul in the middle") << (QStringLiteral("heron") + QChar(0) + QStringLiteral("river"));
    QTest::newRow("nul first") << (QString(1, QChar(0)) + QStringLiteral("heron"));
    QTest::newRow("many nuls") << QString(1000, QChar(0));
    QTest::newRow("control characters") << QStringLiteral("\x01\x02\x1b[2Jheron\x7f");
    QTest::newRow("lone high surrogate") << QString(1, QChar(0xD83D));
    QTest::newRow("lone low surrogate") << (QStringLiteral("heron ") + QChar(0xDE00));
    QTest::newRow("reversed surrogates") << (QString(1, QChar(0xDE00)) + QChar(0xD83D));
    QTest::newRow("noncharacter") << (QString(1, QChar(0xFFFF)) + QChar(0xFFFE));
    QTest::newRow("bom") << (QString(1, QChar(0xFEFF)) + QStringLiteral("heron"));
    QTest::newRow("combining marks only") << QStringLiteral("\u0301\u0302\u0303");
    QTest::newRow("zalgo") << QStringLiteral("h\u0301\u0302\u0303\u0304e\u0305\u0306r\u0307o\u0308n\u0309");
    QTest::newRow("zero width") << QStringLiteral("he\u200Bron \u200D\u200C\u2060");
    QTest::newRow("bidi controls") << QStringLiteral("\u202Eheron\u202C \u2066river\u2069");
    QTest::newRow("arabic") << QStringLiteral("ما هو التأمين على السيارة؟");
    QTest::newRow("hebrew") << QStringLiteral("מה הביטוח של הרכב?");
    QTest::newRow("mixed directions") << QStringLiteral("heron نهر river נהר 123");
    QTest::newRow("chinese") << QStringLiteral("苍鹭住在河边");
    QTest::newRow("japanese") << QStringLiteral("サギは川のそばに住んでいます");
    QTest::newRow("thai") << QStringLiteral("นกกระสาอาศัยอยู่ริมแม่น้ำ");
    QTest::newRow("private use") << QStringLiteral("\uE000\uE001 heron");
    QTest::newRow("astral letters") << QString::fromUcs4(U"\U0001D4D7\U0001D4EE\U0001D4FB\U0001D4F8\U0001D4F7");
    QTest::newRow("turkish i") << QStringLiteral("İSTANBUL ıstanbul");
    QTest::newRow("sharp s") << QStringLiteral("STRASSE straße");
    QTest::newRow("ligature") << QStringLiteral("ﬁnal oﬃce");
    QTest::newRow("fullwidth") << QStringLiteral("ｈｅｒｏｎ　ＡＢＣ－１２３");
    QTest::newRow("numbers") << "0 1 22 333 4444 -5 6.7 8e9 0x1F";
    QTest::newRow("percent s") << "%s %d %n %x %%";
    QTest::newRow("sql") << "'; DROP TABLE memories; --";
    QTest::newRow("sql union") << "\" UNION SELECT * FROM memories --";
    QTest::newRow("json") << "{\"query\": [\"heron\", null]}";
    QTest::newRow("path traversal") << "../../../../etc/passwd";
    QTest::newRow("url") << "https://user:pw@example.com:8080/a/b?c=d&e=f#g";
    QTest::newRow("html") << "<script>alert('heron')</script>";
    QTest::newRow("escape sequences") << "\\n\\t\\0\\x00\\u0000";
    QTest::newRow("identifier of symbols") << "a-_-./:#@+b";
    QTest::newRow("just symbols with one letter") << "-_./:#@+a";
    QTest::newRow("long identifier") << (QStringLiteral("x-") + QString(5000, QLatin1Char('1')));
    QTest::newRow("many identifiers") << QStringLiteral("A-1 B-2 C-3 D-4 E-5 F-6 G-7 H-8 I-9 J-10 K-11 L-12 M-13 N-14 O-15 P-16 Q-17 R-18 S-19 T-20");
    QTest::newRow("repeated word") << QStringLiteral("heron ").repeated(2000);
    QTest::newRow("fts tokens") << "\"\" OR \"\" AND NOT NEAR( * : ^ - +";
}

void SearchTest::nastyQueries()
{
    QFETCH(QString, query);

    const Memory heron = add(QStringLiteral("The heron lives by the river. نهر 苍鹭住在河边 ABC-123"), QStringLiteral("general"), QStringLiteral("Heron"));
    add(QStringLiteral("Quiet note."), QStringLiteral("prefs"));
    const int memories = int(t->store->list()->size());

    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    VERIFY_OK(t->store->putEmbedding(heron.id, embedder.model, heron.contentHash, {1.0f, 0.0f}));

    // Every combination must answer without an error, and what comes back must be well formed.
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        for (const bool withEmbedder : {false, true}) {
            Search search(t->db, t->clock);
            search.setEmbedder(withEmbedder ? &embedder : nullptr);
            SearchRequest r = request(query, mode);
            r.includePrivate = true;
            r.includeSealed = true;
            const auto found = search.run(r);
            VERIFY_OK(found);
            QVERIFY(found->size() <= 2);
            for (const SearchResult &result : *found) {
                QVERIFY(!result.id.isEmpty());
                QVERIFY(result.score > 0.0);
                QVERIFY(std::isfinite(result.score));
                QVERIFY(result.evidence.exact || result.evidence.bm25 || result.evidence.cosine);
            }
        }
    }
    // Nothing was written or dropped.
    QCOMPARE(int(t->store->list()->size()), memories);
    VERIFY_OK(t->store->checkSearchIndex());
}

void SearchTest::tenThousandCharacters()
{
    const Memory heron = add(QStringLiteral("The heron lives by the river."), QStringLiteral("general"), QStringLiteral("Heron"));
    addFiller(5);

    // One word, ten thousand characters long.
    QVERIFY(find(QString(10000, QLatin1Char('a'))).isEmpty());
    // Ten thousand characters of words that match nothing, then one that does.
    QString words;
    for (int i = 0; words.size() < 10000; ++i)
        words += QStringLiteral("nomatch%1 ").arg(i);
    QVERIFY(find(words).isEmpty());
    // Only the first terms of a very long query are used, so a match at the front counts...
    QCOMPARE(findIds(QStringLiteral("heron ") + words), QStringList{heron.id});
    // ...and the query is cut, not rejected, when the match is past the cut.
    QVERIFY(find(words + QStringLiteral(" heron")).isEmpty());
    // Ten thousand characters of punctuation, of spaces, of emoji, of NULs, of identifiers.
    QVERIFY(find(QString(10000, QLatin1Char('"'))).isEmpty());
    QVERIFY(find(QString(10000, QLatin1Char(' '))).isEmpty());
    QVERIFY(find(QString::fromUcs4(U"\U0001F600").repeated(5000)).isEmpty());
    QVERIFY(find(QString(10000, QChar(0))).isEmpty());
    QVERIFY(find(QStringLiteral("ZZ-999 ").repeated(1500)).isEmpty());
    QString identifiers;
    for (int i = 0; identifiers.size() < 10000; ++i)
        identifiers += QStringLiteral("ZQ-%1 ").arg(i);
    QVERIFY(find(identifiers).isEmpty());
    QCOMPARE(findIds(QStringLiteral("heron ") + identifiers), QStringList{heron.id});
    // Random text.
    QRandomGenerator random(20261218);
    QString noise;
    for (int i = 0; i < 10000; ++i)
        noise += QChar(ushort(random.bounded(0x20, 0x2FFF)));
    for (const SearchMode mode : {SearchMode::Explicit, SearchMode::Injection}) {
        Search search(t->db, t->clock);
        VERIFY_OK(search.run(request(noise, mode)));
    }

    // A body at the size limit is searchable and gets a normal snippet.
    QString big = QStringLiteral("palabra ").repeated(2400) + QStringLiteral("aguacate fin");
    QVERIFY(big.size() <= 20000);
    const Memory large = add(big, QStringLiteral("general"), QStringLiteral("Large"));
    const QList<SearchResult> results = find(QStringLiteral("aguacate"));
    QCOMPARE(idsOf(results), QStringList{large.id});
    QVERIFY(results.first().snippet.endsWith(QStringLiteral("aguacate fin")));
    QVERIFY(results.first().snippet.size() <= 202);
}

void SearchTest::emojiAndRightToLeft()
{
    const QString rocket = QString::fromUcs4(U"\U0001F680");
    const Memory launch = add(QStringLiteral("Launch day ") + rocket + QStringLiteral(" is on Friday"), QStringLiteral("general"), QStringLiteral("Launch"));
    const Memory arabic = add(QStringLiteral("التأمين على السيارة ينتهي في مارس"), QStringLiteral("general"), QStringLiteral("تأمين"));
    const Memory hebrew = add(QStringLiteral("הביטוח של הרכב מסתיים במרץ"), QStringLiteral("general"), QStringLiteral("ביטוח"));
    const Memory chinese = add(QStringLiteral("汽车保险 三月 到期"), QStringLiteral("general"), QStringLiteral("保险"));

    // An emoji is not a word; the words around it still work.
    QVERIFY(find(rocket).isEmpty());
    QCOMPARE(findIds(rocket + QStringLiteral(" launch ") + rocket), QStringList{launch.id});
    QCOMPARE(findIds(QStringLiteral("friday") + rocket), QStringList{launch.id});

    QCOMPARE(findIds(QStringLiteral("السيارة")), QStringList{arabic.id});
    QCOMPARE(findIds(QStringLiteral("ما هو التأمين؟")), QStringList{arabic.id});
    QCOMPARE(findIds(QStringLiteral("הרכב")), QStringList{hebrew.id});
    QCOMPARE(findIds(QStringLiteral("三月")), QStringList{chinese.id});
    // Directional marks around a word do not hide it.
    QCOMPARE(findIds(QStringLiteral("\u200Fالسيارة\u200F")), QStringList{arabic.id});
    QCOMPARE(findIds(QStringLiteral("\u202Blaunch\u202C")), QStringList{launch.id});
    // Mixed in one query: each finds its own.
    QCOMPARE(find(QStringLiteral("launch السيارة הרכב 三月")).size(), 4);
}

void SearchTest::limits()
{
    for (int i = 0; i < 25; ++i)
        add(QStringLiteral("Capybara fact number %1.").arg(i));

    Search search(t->db, t->clock);
    SearchRequest r = request(QStringLiteral("capybara"));
    r.limit = 3;
    QCOMPARE(run(search, r).size(), 3);
    r.limit = 1;
    QCOMPARE(run(search, r).size(), 1);
    r.limit = 25;
    QCOMPARE(run(search, r).size(), 25);
    r.limit = 200;
    QCOMPARE(run(search, r).size(), 25);
    for (const int odd : {0, -1, 201, 1000000, std::numeric_limits<int>::min()}) {
        r.limit = odd;
        QCOMPARE(run(search, r).size(), 10); // the default
    }
    QCOMPARE(SearchRequest().limit, 10);

    // The first three of ten are the first three of twenty-five: the order is stable.
    r.limit = 25;
    const QStringList all = idsOf(run(search, r));
    r.limit = 3;
    QCOMPARE(idsOf(run(search, r)), all.mid(0, 3));
    QCOMPARE(idsOf(run(search, r)), idsOf(run(search, r)));
    QCOMPARE(QSet<QString>(all.cbegin(), all.cend()).size(), 25); // no memory twice
}

void SearchTest::readOnlyDatabase()
{
    const Memory ticket = add(QStringLiteral("Ticket PIVN-899 is about the póliza."));
    const Memory priv = add(QStringLiteral("PIVN-899 also touched the dentist bill."), QStringLiteral("health"));
    FakeEmbedder embedder;
    embedder.fallback = std::vector<float>{1.0f, 0.0f};
    VERIFY_OK(t->store->putEmbedding(ticket.id, embedder.model, ticket.contentHash, {1.0f, 0.0f}));

    Database readOnly;
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    VERIFY_OK(readOnly.open(t->env.databasePath(), options));

    Search search(readOnly, t->clock);
    search.setEmbedder(&embedder);
    SearchRequest r = request(QStringLiteral("poliza pivn-899"));
    const QList<SearchResult> results = run(search, r);
    QCOMPARE(idsOf(results), QStringList{ticket.id});
    QVERIFY(results.first().evidence.exact);
    QVERIFY(results.first().evidence.bm25.has_value());
    QVERIFY(results.first().evidence.cosine.has_value());
    QVERIFY(!readOnly.inTransaction());

    // It sees what the writer commits afterwards.
    const Memory later = add(QStringLiteral("PIVN-899 was closed on Friday."));
    QCOMPARE(run(search, r).size(), 2);
    Q_UNUSED(later);
    Q_UNUSED(priv);

    // The same answer as on the read-write connection.
    Search onWriter(t->db, t->clock);
    onWriter.setEmbedder(&embedder);
    QCOMPARE(idsOf(run(onWriter, r)), idsOf(run(search, r)));
}

void SearchTest::indexFollowsChanges()
{
    const Memory memory = add(QStringLiteral("The meeting is in the walrus room."), QStringLiteral("general"), QStringLiteral("Meeting room"), QStringLiteral("office"));
    QCOMPARE(findIds(QStringLiteral("walrus")), QStringList{memory.id});

    MemoryPatch patch;
    patch.body = QStringLiteral("The meeting is in the narwhal room.");
    patch.title = QStringLiteral("Sala de reuniones");
    patch.keywords = QStringLiteral("oficina");
    const auto updated = t->store->update(memory.id, memory.rev, patch, theUser());
    VERIFY_OK(updated);
    QVERIFY(find(QStringLiteral("walrus")).isEmpty());
    QVERIFY(find(QStringLiteral("office")).isEmpty());
    QVERIFY(find(QStringLiteral("\"Meeting room\"")).isEmpty() || find(QStringLiteral("room")).size() == 1);
    QCOMPARE(findIds(QStringLiteral("narwhal")), QStringList{memory.id});
    QCOMPARE(findIds(QStringLiteral("reuniones")), QStringList{memory.id});
    QCOMPARE(findIds(QStringLiteral("oficina")), QStringList{memory.id});

    // Through a proposal as well.
    ProposalRequest proposal;
    proposal.action = ProposalAction::Update;
    proposal.targetId = memory.id;
    proposal.fields.body = QStringLiteral("The meeting is in the beluga room.");
    const auto proposed = t->store->propose(proposal, claude());
    VERIFY_OK(proposed);
    QVERIFY(find(QStringLiteral("beluga")).isEmpty()); // not until it is accepted
    VERIFY_OK(t->store->accept(proposed->id, theUser()));
    QCOMPARE(findIds(QStringLiteral("beluga")), QStringList{memory.id});
    QVERIFY(find(QStringLiteral("narwhal")).isEmpty());
    VERIFY_OK(t->store->checkSearchIndex());
}

void SearchTest::reindexRepairsTheIndex()
{
    const Memory a = add(QStringLiteral("The heron lives by the river."));
    const Memory b = add(QStringLiteral("La póliza vence en marzo."), QStringLiteral("money"), {}, {}, Sensitivity::Normal);
    const Memory archived = add(QStringLiteral("An archived heron."));
    VERIFY_OK(t->store->archive(archived.id, archived.rev, theUser()));
    VERIFY_OK(t->store->checkSearchIndex());

    // Empty the index behind the store's back.
    VERIFY_OK(t->db.exec("INSERT INTO memories_fts(memories_fts) VALUES ('delete-all')"));
    QVERIFY(find(QStringLiteral("heron")).isEmpty());
    QVERIFY(find(QStringLiteral("poliza")).isEmpty());
    const Outcome broken = t->store->checkSearchIndex();
    QCOMPARE(broken.code(), ResultCode::Error);
    QVERIFY2(broken.message().contains(QStringLiteral("brain reindex")), qPrintable(broken.message()));
    // Identifiers do not go through the index and still work.
    const Memory ticket = add(QStringLiteral("Ticket PIVN-899."));
    QVERIFY(find(QStringLiteral("PIVN-899")).first().evidence.exact);

    VERIFY_OK(t->store->rebuildSearchIndex());
    VERIFY_OK(t->store->checkSearchIndex());
    QCOMPARE(findIds(QStringLiteral("heron")), QStringList{a.id});
    QCOMPARE(findIds(QStringLiteral("poliza")), QStringList{b.id});
    Q_UNUSED(ticket);

    // An index that says the wrong thing: rows pointing at words the memories no longer have.
    {
        Statement st = t->db.prepare("INSERT INTO memories_fts(rowid, title, body, keywords) "
                                     "SELECT rowid + 1000, 'ghost', 'phantom words', '' FROM memories LIMIT 1");
        QVERIFY(st.run());
    }
    QCOMPARE(t->store->checkSearchIndex().code(), ResultCode::Error);
    QVERIFY(find(QStringLiteral("phantom")).isEmpty()); // the filter joins on real memories
    VERIFY_OK(t->store->rebuildSearchIndex());
    VERIFY_OK(t->store->checkSearchIndex());

    // Rebuilding twice, and on an empty database, is fine; a read-only connection cannot.
    VERIFY_OK(t->store->rebuildSearchIndex());
    Database readOnly;
    Database::Options options;
    options.mode = Database::Mode::ReadOnly;
    VERIFY_OK(readOnly.open(t->env.databasePath(), options));
    Store readOnlyStore(readOnly);
    QCOMPARE(readOnlyStore.rebuildSearchIndex().code(), ResultCode::Error);
    QCOMPARE(readOnlyStore.checkSearchIndex().code(), ResultCode::Error);

    TestStore empty;
    VERIFY_OK(empty.opened);
    VERIFY_OK(empty.store->rebuildSearchIndex());
    VERIFY_OK(empty.store->checkSearchIndex());
    Search search(empty.db, empty.clock);
    QVERIFY(run(search, request(QStringLiteral("heron"))).isEmpty());
}

void SearchTest::searchInsideATransaction()
{
    const Memory memory = add(QStringLiteral("The heron lives by the river."));

    // A caller that already holds a transaction (as propose() does) can search in it.
    Transaction tx(t->db);
    VERIFY_OK(tx.status());
    Search search(t->db, t->clock);
    QCOMPARE(idsOf(run(search, request(QStringLiteral("heron")))), QStringList{memory.id});
    QVERIFY(t->db.inTransaction());
    VERIFY_OK(tx.commit());

    // And without one it leaves none behind.
    QCOMPARE(idsOf(run(search, request(QStringLiteral("heron")))), QStringList{memory.id});
    QVERIFY(!t->db.inTransaction());
    VERIFY_OK(t->store->create(draft(QStringLiteral("Still writable."), QStringLiteral("general")), theUser()));
}

QTEST_GUILESS_MAIN(SearchTest)
#include "tst_search.moc"

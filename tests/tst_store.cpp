// The user operations: create, update, supersede, archive, restore, with revisions, validation,
// default sensitivity and the secret filter.
#include "testsupport.h"

#include <brain/contenthash.h>
#include <brain/ids.h>
#include <brain/review.h>
#include <brain/scopes.h>
#include <brain/search.h>

#include <QJsonDocument>
#include <QJsonObject>

using namespace brain;

namespace {

int count(Database &db, const char *sql)
{
    Statement st = db.prepare(sql);
    return st.next() ? st.intValue(0) : -1;
}

} // namespace

class StoreTest : public QObject
{
    Q_OBJECT

private slots:
    void unusableAreaIsRejected();
    void olderAreaStaysUsable();
    void init();
    void cleanup();

    void createFillsInTheDefaults();
    void createKeepsWhatIsGiven();
    void createDerivesTheTitle_data();
    void createDerivesTheTitle();
    void createWritesRevisionOne();
    void updateChangesFieldsAndBumpsTheRevision();
    void updateWithAStaleRevisionIsAConflict();
    void updateThatChangesNothingKeepsTheRevision();
    void updateOfAMissingMemoryIsNotFound();
    void updateCanClearTheValidityWindow();
    void userEditOfAgentTextBecomesUserConfirmed();
    void archiveAndRestore();
    void supersedeCreatesTheReplacementAndRetiresTheOld();
    void supersedeCarriesOverAndOverrides();
    void supersedeWithAStaleRevisionChangesNothing();
    void supersedeIsAtomic();
    void supersedeOnlyWorksOnActiveMemories();
    void validation_data();
    void validation();
    void limitsAreInclusive();
    void inputIsNormalised();
    void defaultSensitivityFollowsPrivateAreas_data();
    void defaultSensitivityFollowsPrivateAreas();
    void privateAreasComeFromSettings();
    void movingIntoAPrivateAreaRaisesSensitivity();
    void userMaySetAnySensitivity();
    void agentReadsRequireActiveAndCurrent();
    void agentReadsNeverShowSealedOrUnallowedPrivate();
    void secretsAreRefusedEverywhere();
    void onlyTheUserChangesMemoriesDirectly();
    void historyHoldsEveryRevisionInFull();
    void nothingIsEverDeleted();
    void listFiltersByStatusAndArea();
    void idCollisionsAreRetried();
    void settingsRoundTrip();

private:
    std::unique_ptr<TestStore> t;
    Store &store() { return *t->store; }
};

void StoreTest::init()
{
    t = std::make_unique<TestStore>();
    VERIFY_OK(t->opened);
}

void StoreTest::cleanup()
{
    t.reset();
}

void StoreTest::createFillsInTheDefaults()
{
    const auto created = store().create(draft(QStringLiteral("Carlos prefers pnpm over npm."), QStringLiteral("prefs")), theUser());
    VERIFY_OK(created);
    const Memory &m = *created;

    QVERIFY2(ids::isMemoryId(m.id), qPrintable(m.id));
    QCOMPARE(m.rev, 1);
    QCOMPARE(m.title, QStringLiteral("Carlos prefers pnpm over npm."));
    QCOMPARE(m.body, QStringLiteral("Carlos prefers pnpm over npm."));
    QCOMPARE(m.kind, Kind::Fact);
    QCOMPARE(m.area, QStringLiteral("prefs"));
    QCOMPARE(m.sensitivity, Sensitivity::Normal);
    QCOMPARE(m.status, MemoryStatus::Active);
    QCOMPARE(m.origin, Origin::User);
    QCOMPARE(m.provenance, Provenance::UserConfirmed);
    QVERIFY(!m.sourceAgent && !m.sourceSession && !m.sourceRef && !m.sourceHash && !m.importBatchId);
    QCOMPARE(m.contentHash, contentHash(m.title, m.body));
    QCOMPARE(m.keywords, QString());
    QVERIFY(!m.validFrom && !m.validUntil);
    QCOMPARE(m.createdAt, QStringLiteral("2026-12-18T14:03:22Z"));
    QCOMPARE(m.updatedAt, m.createdAt);
    QCOMPARE(m.lastConfirmedAt, std::optional<QString>(m.createdAt));
    QVERIFY(!m.supersedesId);

    // What was returned is what was stored.
    const auto loaded = store().get(m.id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), m.toJson());
}

void StoreTest::createKeepsWhatIsGiven()
{
    MemoryFields fields = draft(QStringLiteral("Use the staging cluster for load tests.\nNever production."),
                                QStringLiteral("work/selector"));
    fields.title = QStringLiteral("Load tests run on staging");
    fields.kind = Kind::Decision;
    fields.sensitivity = Sensitivity::Private;
    fields.keywords = QStringLiteral("k6, staging");
    fields.validFrom = QStringLiteral("2026-01-01T00:00:00Z");
    fields.validUntil = QStringLiteral("2027-01-01T00:00:00Z");

    const auto created = store().create(fields, theUser(), QStringLiteral("typed in the window"));
    VERIFY_OK(created);
    QCOMPARE(created->title, QStringLiteral("Load tests run on staging"));
    QCOMPARE(created->body, QStringLiteral("Use the staging cluster for load tests.\nNever production."));
    QCOMPARE(created->kind, Kind::Decision);
    QCOMPARE(created->sensitivity, Sensitivity::Private);
    QCOMPARE(created->keywords, QStringLiteral("k6, staging"));
    QCOMPARE(created->validFrom, std::optional<QString>(QStringLiteral("2026-01-01T00:00:00Z")));
    QCOMPARE(created->validUntil, std::optional<QString>(QStringLiteral("2027-01-01T00:00:00Z")));
}

void StoreTest::createDerivesTheTitle_data()
{
    QTest::addColumn<QString>("body");
    QTest::addColumn<QString>("title");

    QTest::newRow("first line") << "Dentist appointment\nEvery six months with Dr. Ortega." << "Dentist appointment";
    QTest::newRow("leading blank lines") << "\n\n  The car is a 2019 Seat León.\nMore." << "The car is a 2019 Seat León.";
    QTest::newRow("markdown heading") << "## Deploy checklist\n- build\n- tag" << "Deploy checklist";
    QTest::newRow("list item") << "- first thing to remember\n- second" << "first thing to remember";
    QTest::newRow("exactly 80")
        << QString(80, QLatin1Char('x')) << QString(80, QLatin1Char('x'));
    QTest::newRow("long line cut at a word")
        << "The quarterly planning meeting for the selector project moved to Thursdays at ten because of the new office hours"
        << QString::fromUtf8("The quarterly planning meeting for the selector project moved to Thursdays at\u2026");
    QTest::newRow("long line without spaces")
        << QString(200, QLatin1Char('y')) << (QString(79, QLatin1Char('y')) + QChar(0x2026));
}

void StoreTest::createDerivesTheTitle()
{
    QFETCH(QString, body);
    QFETCH(QString, title);

    const auto created = store().create(draft(body, QStringLiteral("general")), theUser());
    VERIFY_OK(created);
    QCOMPARE(created->title, title);
    QVERIFY(created->title.size() <= 80);

    // An empty title asks for the same thing.
    MemoryFields fields = draft(body + QStringLiteral(" again"), QStringLiteral("general"));
    fields.title = QStringLiteral("   ");
    const auto again = store().create(fields, theUser());
    VERIFY_OK(again);
    QVERIFY(!again->title.isEmpty());
}

void StoreTest::createWritesRevisionOne()
{
    const auto created = store().create(draft(QStringLiteral("First."), QStringLiteral("general")), theUser(),
                                        QStringLiteral("because"));
    VERIFY_OK(created);

    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 1);
    const Revision &r = history->first();
    QCOMPARE(r.memoryId, created->id);
    QCOMPARE(r.rev, 1);
    QCOMPARE(r.changedBy, QStringLiteral("user"));
    QCOMPARE(r.reason, QStringLiteral("because"));
    QCOMPARE(r.at, created->createdAt);
    QCOMPARE(r.snapshot.toJson(), created->toJson());
}

void StoreTest::updateChangesFieldsAndBumpsTheRevision()
{
    const auto created = store().create(draft(QStringLiteral("The office is in Zaragoza."), QStringLiteral("work")), theUser());
    VERIFY_OK(created);

    t->clock.advanceSecs(3600);
    MemoryFields patch;
    patch.body = QStringLiteral("The office moved to Madrid.");
    patch.kind = Kind::Event;
    patch.keywords = QStringLiteral("office,  madrid ,office");
    const auto updated = store().update(created->id, 1, patch, theUser(), QStringLiteral("they moved"));
    VERIFY_OK(updated);

    QCOMPARE(updated->id, created->id);
    QCOMPARE(updated->rev, 2);
    QCOMPARE(updated->body, QStringLiteral("The office moved to Madrid."));
    QCOMPARE(updated->title, created->title); // untouched fields stay
    QCOMPARE(updated->area, QStringLiteral("work"));
    QCOMPARE(updated->kind, Kind::Event);
    QCOMPARE(updated->keywords, QStringLiteral("office, madrid"));
    QCOMPARE(updated->contentHash, contentHash(updated->title, updated->body));
    QVERIFY(updated->contentHash != created->contentHash);
    QCOMPARE(updated->createdAt, QStringLiteral("2026-12-18T14:03:22Z"));
    QCOMPARE(updated->updatedAt, QStringLiteral("2026-12-18T15:03:22Z"));
    QCOMPARE(updated->lastConfirmedAt, std::optional<QString>(QStringLiteral("2026-12-18T15:03:22Z")));

    const auto loaded = store().get(created->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), updated->toJson());

    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 2);
    QCOMPARE(history->at(0).snapshot.body, QStringLiteral("The office is in Zaragoza."));
    QCOMPARE(history->at(1).rev, 2);
    QCOMPARE(history->at(1).reason, QStringLiteral("they moved"));
    QCOMPARE(history->at(1).at, QStringLiteral("2026-12-18T15:03:22Z"));
    QCOMPARE(history->at(1).snapshot.toJson(), updated->toJson());

    // A change of metadata only does not count as confirming the text.
    t->clock.advanceSecs(60);
    MemoryFields meta;
    meta.kind = Kind::Fact;
    const auto third = store().update(created->id, 2, meta, theUser());
    VERIFY_OK(third);
    QCOMPARE(third->rev, 3);
    QCOMPARE(third->contentHash, updated->contentHash);
    QCOMPARE(third->lastConfirmedAt, updated->lastConfirmedAt);
    QCOMPARE(third->updatedAt, QStringLiteral("2026-12-18T15:04:22Z"));
}

void StoreTest::updateWithAStaleRevisionIsAConflict()
{
    const auto created = store().create(draft(QStringLiteral("Original."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);
    MemoryFields first;
    first.body = QStringLiteral("First edit.");
    VERIFY_OK(store().update(created->id, 1, first, theUser()));

    // A second editor still holds revision 1.
    MemoryFields second;
    second.body = QStringLiteral("Second edit, based on the original.");
    const auto stale = store().update(created->id, 1, second, theUser());
    QVERIFY(!stale.ok());
    QCOMPARE(stale.code(), ResultCode::Conflict);
    QCOMPARE(stale.currentRev(), 2);
    QVERIFY2(stale.message().contains(created->id), qPrintable(stale.message()));

    // Too new is just as wrong as too old.
    QCOMPARE(store().update(created->id, 3, second, theUser()).code(), ResultCode::Conflict);
    QCOMPARE(store().archive(created->id, 1, theUser()).code(), ResultCode::Conflict);

    const auto loaded = store().get(created->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->rev, 2);
    QCOMPARE(loaded->body, QStringLiteral("First edit."));
    QCOMPARE(loaded->status, MemoryStatus::Active);
    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 2);

    // With the right revision the same edit goes through.
    VERIFY_OK(store().update(created->id, stale.currentRev(), second, theUser()));
}

void StoreTest::updateThatChangesNothingKeepsTheRevision()
{
    MemoryFields fields = draft(QStringLiteral("Same."), QStringLiteral("general"));
    fields.keywords = QStringLiteral("a, b");
    const auto created = store().create(fields, theUser());
    VERIFY_OK(created);

    MemoryFields same;
    same.body = QStringLiteral("  Same.  ");
    same.area = QStringLiteral("General");
    same.keywords = QStringLiteral("a,b");
    const auto unchanged = store().update(created->id, 1, same, theUser());
    VERIFY_OK(unchanged);
    QCOMPARE(unchanged->rev, 1);

    VERIFY_OK(store().update(created->id, 1, MemoryFields(), theUser()));
    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 1);
}

void StoreTest::updateOfAMissingMemoryIsNotFound()
{
    MemoryFields patch;
    patch.body = QStringLiteral("x");
    const auto missing = store().update(QStringLiteral("m_nothere2"), 1, patch, theUser());
    QCOMPARE(missing.code(), ResultCode::NotFound);
    QVERIFY2(missing.message().contains(QStringLiteral("m_nothere2")), qPrintable(missing.message()));

    QCOMPARE(store().get(QStringLiteral("m_nothere2")).code(), ResultCode::NotFound);
    QCOMPARE(store().get(QString()).code(), ResultCode::NotFound);
    QCOMPARE(store().archive(QStringLiteral("m_nothere2"), 1, theUser()).code(), ResultCode::NotFound);
    QCOMPARE(store().restore(QStringLiteral("m_nothere2"), theUser()).code(), ResultCode::NotFound);
    QCOMPARE(store().supersede(QStringLiteral("m_nothere2"), 1, draft(QStringLiteral("x"), QString()), theUser()).code(),
             ResultCode::NotFound);
    QCOMPARE(store().history(QStringLiteral("m_nothere2")).code(), ResultCode::NotFound);

    // Whatever is passed as an id is treated as data.
    QCOMPARE(store().get(QStringLiteral("' OR 1=1 --")).code(), ResultCode::NotFound);
}

void StoreTest::updateCanClearTheValidityWindow()
{
    MemoryFields fields = draft(QStringLiteral("Parking permit."), QStringLiteral("home"));
    fields.validFrom = QStringLiteral("2026-01-01T00:00:00Z");
    fields.validUntil = QStringLiteral("2026-12-31T23:59:59Z");
    const auto created = store().create(fields, theUser());
    VERIFY_OK(created);

    MemoryFields clear;
    clear.validUntil = QString();
    const auto cleared = store().update(created->id, 1, clear, theUser());
    VERIFY_OK(cleared);
    QCOMPARE(cleared->rev, 2);
    QVERIFY(!cleared->validUntil.has_value());
    QCOMPARE(cleared->validFrom, std::optional<QString>(QStringLiteral("2026-01-01T00:00:00Z")));

    // The window is checked against what is already stored.
    MemoryFields before;
    before.validUntil = QStringLiteral("2025-06-01T00:00:00Z");
    const auto inverted = store().update(created->id, 2, before, theUser());
    QCOMPARE(inverted.rejectReason(), RejectReason::Validation);
}

void StoreTest::userEditOfAgentTextBecomesUserConfirmed()
{
    const auto proposed = store().propose(addRequest(QStringLiteral("The API rate limit is 100 requests a minute."),
                                                     QStringLiteral("work")), claude());
    VERIFY_OK(proposed);
    const auto accepted = store().accept(proposed->id, theUser());
    VERIFY_OK(accepted);
    QCOMPARE(accepted->memory.provenance, Provenance::AgentAsserted);
    QVERIFY(!accepted->memory.lastConfirmedAt.has_value());

    // Changing only the area leaves the agent as the author of the text.
    MemoryFields meta;
    meta.area = QStringLiteral("work/api");
    const auto moved = store().update(accepted->memory.id, 1, meta, theUser());
    VERIFY_OK(moved);
    QCOMPARE(moved->provenance, Provenance::AgentAsserted);
    QVERIFY(!moved->lastConfirmedAt.has_value());

    t->clock.advanceSecs(10);
    MemoryFields text;
    text.body = QStringLiteral("The API rate limit is 120 requests a minute.");
    const auto edited = store().update(accepted->memory.id, 2, text, theUser());
    VERIFY_OK(edited);
    QCOMPARE(edited->provenance, Provenance::UserConfirmed);
    QCOMPARE(edited->lastConfirmedAt, std::optional<QString>(QStringLiteral("2026-12-18T14:03:32Z")));
    QCOMPARE(edited->origin, Origin::Agent); // where it first came from does not change
}

void StoreTest::archiveAndRestore()
{
    const auto created = store().create(draft(QStringLiteral("Old gym schedule."), QStringLiteral("health")), theUser());
    VERIFY_OK(created);

    const auto archived = store().archive(created->id, 1, theUser(), QStringLiteral("cancelled the gym"));
    VERIFY_OK(archived);
    QCOMPARE(archived->status, MemoryStatus::Archived);
    QCOMPARE(archived->rev, 2);
    QCOMPARE(archived->body, created->body);

    // Not twice.
    const auto again = store().archive(created->id, 2, theUser());
    QCOMPARE(again.code(), ResultCode::Rejected);
    QCOMPARE(again.rejectReason(), RejectReason::InvalidState);

    // Restore checks the revision only when asked to.
    QCOMPARE(store().restore(created->id, theUser(), 1).code(), ResultCode::Conflict);
    const auto restored = store().restore(created->id, theUser());
    VERIFY_OK(restored);
    QCOMPARE(restored->status, MemoryStatus::Active);
    QCOMPARE(restored->rev, 3);

    const auto notArchived = store().restore(created->id, theUser(), 3);
    QCOMPARE(notArchived.rejectReason(), RejectReason::InvalidState);

    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 3);
    QCOMPARE(history->at(1).snapshot.status, MemoryStatus::Archived);
    QCOMPARE(history->at(1).reason, QStringLiteral("cancelled the gym"));
    QCOMPARE(history->at(2).snapshot.status, MemoryStatus::Active);

    // An archived memory can still be corrected.
    VERIFY_OK(store().archive(created->id, 3, theUser()));
    MemoryFields patch;
    patch.body = QStringLiteral("Old gym schedule (Mondays).");
    const auto corrected = store().update(created->id, 4, patch, theUser());
    VERIFY_OK(corrected);
    QCOMPARE(corrected->status, MemoryStatus::Archived);
}

void StoreTest::supersedeCreatesTheReplacementAndRetiresTheOld()
{
    MemoryFields fields = draft(QStringLiteral("Insured with Mapfre, policy 123."), QStringLiteral("money/car"));
    fields.title = QStringLiteral("Car insurance");
    const auto old = store().create(fields, theUser());
    VERIFY_OK(old);

    t->clock.advanceSecs(86400);
    MemoryFields replacement;
    replacement.body = QStringLiteral("Insured with Allianz since December, policy 456.");
    const auto result = store().supersede(old->id, 1, replacement, theUser(), QStringLiteral("switched insurer"));
    VERIFY_OK(result);

    const Memory &current = result->current;
    const Memory &retired = result->superseded;
    QVERIFY(current.id != old->id);
    QCOMPARE(current.rev, 1);
    QCOMPARE(current.status, MemoryStatus::Active);
    QCOMPARE(current.supersedesId, std::optional<QString>(old->id));
    QCOMPARE(current.body, QStringLiteral("Insured with Allianz since December, policy 456."));
    QCOMPARE(current.createdAt, QStringLiteral("2026-12-19T14:03:22Z"));
    QCOMPARE(current.provenance, Provenance::UserConfirmed);

    QCOMPARE(retired.id, old->id);
    QCOMPARE(retired.status, MemoryStatus::Superseded);
    QCOMPARE(retired.rev, 2);
    QCOMPARE(retired.body, old->body); // the old text is kept as it was
    QCOMPARE(retired.updatedAt, QStringLiteral("2026-12-19T14:03:22Z"));

    // Both sides have their revision row.
    const auto newHistory = store().history(current.id);
    VERIFY_OK(newHistory);
    QCOMPARE(newHistory->size(), 1);
    QCOMPARE(newHistory->first().reason, QStringLiteral("switched insurer"));
    QCOMPARE(newHistory->first().snapshot.supersedesId, std::optional<QString>(old->id));
    const auto oldHistory = store().history(old->id);
    VERIFY_OK(oldHistory);
    QCOMPARE(oldHistory->size(), 2);
    QCOMPARE(oldHistory->last().snapshot.status, MemoryStatus::Superseded);
    QVERIFY2(oldHistory->last().reason.contains(current.id), qPrintable(oldHistory->last().reason));
    QVERIFY2(oldHistory->last().reason.contains(QStringLiteral("switched insurer")), qPrintable(oldHistory->last().reason));

    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 2);
}

void StoreTest::supersedeCarriesOverAndOverrides()
{
    MemoryFields fields = draft(QStringLiteral("Blood type A+."), QStringLiteral("health"));
    fields.title = QStringLiteral("Blood type");
    fields.kind = Kind::Reference;
    fields.keywords = QStringLiteral("blood, medical");
    const auto old = store().create(fields, theUser());
    VERIFY_OK(old);
    QCOMPARE(old->sensitivity, Sensitivity::Private);

    // Only text given: area, kind, keywords and sensitivity carry over; the title comes from the new text.
    MemoryFields onlyText;
    onlyText.body = QStringLiteral("Blood type is A negative, confirmed by the lab.");
    const auto first = store().supersede(old->id, 1, onlyText, theUser());
    VERIFY_OK(first);
    QCOMPARE(first->current.area, QStringLiteral("health"));
    QCOMPARE(first->current.kind, Kind::Reference);
    QCOMPARE(first->current.keywords, QStringLiteral("blood, medical"));
    QCOMPARE(first->current.sensitivity, Sensitivity::Private);
    QCOMPARE(first->current.title, QStringLiteral("Blood type is A negative, confirmed by the lab."));

    // Everything given: everything overridden.
    MemoryFields all;
    all.title = QStringLiteral("Blood type (lab)");
    all.body = QStringLiteral("A negative.");
    all.area = QStringLiteral("general");
    all.kind = Kind::Fact;
    all.keywords = QStringLiteral("lab");
    all.sensitivity = Sensitivity::Normal;
    const auto second = store().supersede(first->current.id, 1, all, theUser());
    VERIFY_OK(second);
    QCOMPARE(second->current.title, QStringLiteral("Blood type (lab)"));
    QCOMPARE(second->current.area, QStringLiteral("general"));
    QCOMPARE(second->current.kind, Kind::Fact);
    QCOMPARE(second->current.keywords, QStringLiteral("lab"));
    QCOMPARE(second->current.sensitivity, Sensitivity::Normal); // the user decides
    QCOMPARE(second->current.supersedesId, std::optional<QString>(first->current.id));
}

void StoreTest::supersedeWithAStaleRevisionChangesNothing()
{
    const auto old = store().create(draft(QStringLiteral("Version one."), QStringLiteral("general")), theUser());
    VERIFY_OK(old);
    MemoryFields patch;
    patch.keywords = QStringLiteral("touched");
    VERIFY_OK(store().update(old->id, 1, patch, theUser()));

    const auto stale = store().supersede(old->id, 1, draft(QStringLiteral("Version two."), QString()), theUser());
    QCOMPARE(stale.code(), ResultCode::Conflict);
    QCOMPARE(stale.currentRev(), 2);

    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 1);
    QCOMPARE(count(t->db, "SELECT count(*) FROM revisions"), 2);
    const auto loaded = store().get(old->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->status, MemoryStatus::Active);
    QCOMPARE(loaded->rev, 2);
}

void StoreTest::supersedeIsAtomic()
{
    const auto old = store().create(draft(QStringLiteral("Stays as it is."), QStringLiteral("general")), theUser());
    VERIFY_OK(old);

    // Make the second half of supersede fail: the new memory is inserted first, then the old one
    // is marked superseded. If that mark fails, the new memory must not survive.
    VERIFY_OK(t->db.exec("CREATE TRIGGER refuse_supersede BEFORE UPDATE OF status ON memories "
                         "WHEN new.status = 'superseded' BEGIN SELECT RAISE(ABORT, 'injected failure'); END"));

    const auto failed = store().supersede(old->id, 1, draft(QStringLiteral("Must not appear."), QString()), theUser());
    QVERIFY(!failed.ok());
    QCOMPARE(failed.code(), ResultCode::Error);
    QVERIFY2(failed.message().contains(QStringLiteral("injected failure")), qPrintable(failed.message()));

    QVERIFY(!t->db.inTransaction());
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 1);
    QCOMPARE(count(t->db, "SELECT count(*) FROM revisions"), 1);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories_fts WHERE memories_fts MATCH '\"appear\"'"), 0);
    const auto loaded = store().get(old->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), old->toJson());

    // Without the injected failure the same call works, so the failure was the only obstacle.
    VERIFY_OK(t->db.exec("DROP TRIGGER refuse_supersede"));
    const auto worked = store().supersede(old->id, 1, draft(QStringLiteral("Must not appear."), QString()), theUser());
    VERIFY_OK(worked);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 2);
}

void StoreTest::supersedeOnlyWorksOnActiveMemories()
{
    const auto old = store().create(draft(QStringLiteral("One."), QStringLiteral("general")), theUser());
    VERIFY_OK(old);
    const auto replaced = store().supersede(old->id, 1, draft(QStringLiteral("Two."), QString()), theUser());
    VERIFY_OK(replaced);

    // The old one already has a successor.
    const auto twice = store().supersede(old->id, 2, draft(QStringLiteral("Three."), QString()), theUser());
    QCOMPARE(twice.rejectReason(), RejectReason::InvalidState);
    QCOMPARE(store().archive(old->id, 2, theUser()).rejectReason(), RejectReason::InvalidState);
    QCOMPARE(store().restore(old->id, theUser()).rejectReason(), RejectReason::InvalidState);

    VERIFY_OK(store().archive(replaced->current.id, 1, theUser()));
    const auto archived = store().supersede(replaced->current.id, 2, draft(QStringLiteral("Four."), QString()), theUser());
    QCOMPARE(archived.rejectReason(), RejectReason::InvalidState);

    // Supersede needs text.
    const auto third = store().create(draft(QStringLiteral("Five."), QStringLiteral("general")), theUser());
    VERIFY_OK(third);
    MemoryFields noText;
    noText.title = QStringLiteral("Only a title");
    QCOMPARE(store().supersede(third->id, 1, noText, theUser()).rejectReason(), RejectReason::Validation);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 3);
}

void StoreTest::validation_data()
{
    QTest::addColumn<QString>("title");
    QTest::addColumn<QString>("body");
    QTest::addColumn<QString>("area");
    QTest::addColumn<QString>("validFrom");
    QTest::addColumn<QString>("validUntil");

    const QString ok = QStringLiteral("Fine text.");
    QTest::newRow("empty body") << "" << "" << "general" << "" << "";
    QTest::newRow("blank body") << "" << " \n\t " << "general" << "" << "";
    QTest::newRow("body too long") << "" << QString(20001, QLatin1Char('a')) << "general" << "" << "";
    QTest::newRow("title too long") << QString(201, QLatin1Char('t')) << ok << "general" << "" << "";
    QTest::newRow("no area") << "" << ok << "" << "" << "";
    QTest::newRow("area with space") << "" << ok << "my area" << "" << "";
    QTest::newRow("area with dots") << "" << ok << "../../etc" << "" << "";
    QTest::newRow("area trailing slash") << "" << ok << "work/" << "" << "";
    QTest::newRow("area with accent") << "" << ok << "pólizas" << "" << "";
    QTest::newRow("valid_from not a time") << "" << ok << "general" << "next week" << "";
    QTest::newRow("valid_from date only") << "" << ok << "general" << "2026-12-18" << "";
    QTest::newRow("valid_until local time") << "" << ok << "general" << "" << "2026-12-18T14:03:22+01:00";
    QTest::newRow("window reversed") << "" << ok << "general" << "2027-01-01T00:00:00Z" << "2026-01-01T00:00:00Z";
}

void StoreTest::validation()
{
    QFETCH(QString, title);
    QFETCH(QString, body);
    QFETCH(QString, area);
    QFETCH(QString, validFrom);
    QFETCH(QString, validUntil);

    MemoryFields fields;
    if (!title.isEmpty())
        fields.title = title;
    fields.body = body;
    if (!area.isEmpty())
        fields.area = area;
    if (!validFrom.isEmpty())
        fields.validFrom = validFrom;
    if (!validUntil.isEmpty())
        fields.validUntil = validUntil;

    const auto created = store().create(fields, theUser());
    QVERIFY(!created.ok());
    QCOMPARE(created.code(), ResultCode::Rejected);
    QCOMPARE(created.rejectReason(), RejectReason::Validation);
    QVERIFY(!created.message().isEmpty());
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 0);
    QCOMPARE(count(t->db, "SELECT count(*) FROM revisions"), 0);

    // The same rules apply to an update, and a rejected update changes nothing.
    const auto existing = store().create(draft(QStringLiteral("Existing."), QStringLiteral("general")), theUser());
    VERIFY_OK(existing);
    MemoryFields patch;
    if (!title.isEmpty())
        patch.title = title;
    if (QTest::currentDataTag() != QByteArray("no area"))
        patch.body = body;
    patch.area = area;
    if (!validFrom.isEmpty())
        patch.validFrom = validFrom;
    if (!validUntil.isEmpty())
        patch.validUntil = validUntil;
    const auto updated = store().update(existing->id, 1, patch, theUser());
    QCOMPARE(updated.code(), ResultCode::Rejected);
    QCOMPARE(updated.rejectReason(), RejectReason::Validation);
    const auto loaded = store().get(existing->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), existing->toJson());
}

void StoreTest::limitsAreInclusive()
{
    MemoryFields fields = draft(QString(20000, QLatin1Char('a')), QStringLiteral("general"));
    fields.title = QString(200, QLatin1Char('t'));
    const auto created = store().create(fields, theUser());
    VERIFY_OK(created);
    QCOMPARE(created->body.size(), 20000);
    QCOMPARE(created->title.size(), 200);

    // Limits count characters, not UTF-16 units: 200 emoji are 400 units.
    MemoryFields emoji = draft(QStringLiteral("Emoji title."), QStringLiteral("general"));
    emoji.title = QString::fromUcs4(std::u32string(200, U'\U0001F600').c_str());
    QCOMPARE(emoji.title->size(), 400);
    VERIFY_OK(store().create(emoji, theUser()));

    // An explicit empty title on update is an error, not "derive it".
    MemoryFields patch;
    patch.title = QStringLiteral("  ");
    QCOMPARE(store().update(created->id, 1, patch, theUser()).rejectReason(), RejectReason::Validation);

    // Closed sets cannot be bypassed: text is parsed before it reaches the store.
    QCOMPARE(parseKind(QStringLiteral("rumour")).rejectReason(), RejectReason::Validation);
    QCOMPARE(parseSensitivity(QStringLiteral("public")).rejectReason(), RejectReason::Validation);
    QCOMPARE(parseMemoryStatus(QStringLiteral("deleted")).rejectReason(), RejectReason::Validation);
    QCOMPARE(MemoryFields::fromJson(QJsonObject{{QStringLiteral("kind"), QStringLiteral("rumour")}}).rejectReason(),
             RejectReason::Validation);
}

void StoreTest::inputIsNormalised()
{
    MemoryFields fields;
    fields.title = QStringLiteral("  Spaced \t out\n title ");
    fields.body = QStringLiteral("\r\n\r\nLine one\r\nLine two\rLine three\n\n  ");
    fields.area = QStringLiteral("  Work/Selector ");
    fields.keywords = QStringLiteral(" alpha ,, Beta,alpha , gamma  delta ");
    fields.validFrom = QStringLiteral(" 2026-01-01T00:00:00Z ");
    const auto created = store().create(fields, theUser());
    VERIFY_OK(created);

    QCOMPARE(created->title, QStringLiteral("Spaced out title"));
    QCOMPARE(created->body, QStringLiteral("Line one\nLine two\nLine three"));
    QCOMPARE(created->area, QStringLiteral("work/selector"));
    QCOMPARE(created->keywords, QStringLiteral("alpha, Beta, gamma delta"));
    QCOMPARE(created->validFrom, std::optional<QString>(QStringLiteral("2026-01-01T00:00:00Z")));

    // Control characters do not get into the body.
    const auto control = store().create(draft(QStringLiteral("a") + QChar(0) + QChar(7) + QStringLiteral("b\tc"),
                                              QStringLiteral("general")), theUser());
    VERIFY_OK(control);
    QCOMPARE(control->body, QStringLiteral("ab\tc"));
}

void StoreTest::defaultSensitivityFollowsPrivateAreas_data()
{
    QTest::addColumn<QString>("area");
    QTest::addColumn<bool>("isPrivate");

    QTest::newRow("health") << "health" << true;
    QTest::newRow("under health") << "health/dentist" << true;
    QTest::newRow("money") << "money" << true;
    QTest::newRow("deep under money") << "money/car/insurance" << true;
    QTest::newRow("people") << "people/ana" << true;
    QTest::newRow("prefs") << "prefs" << false;
    QTest::newRow("general") << "general" << false;
    QTest::newRow("work") << "work/selector" << false;
    QTest::newRow("looks like health") << "healthy-recipes" << false;
    QTest::newRow("health below something else") << "work/health" << false;
    QTest::newRow("moneybox") << "moneybox" << false;
}

void StoreTest::defaultSensitivityFollowsPrivateAreas()
{
    QFETCH(QString, area);
    QFETCH(bool, isPrivate);
    const Sensitivity expected = isPrivate ? Sensitivity::Private : Sensitivity::Normal;

    QCOMPARE(store().defaultSensitivity(area), expected);
    const auto created = store().create(draft(QStringLiteral("Something about ") + area, area), theUser());
    VERIFY_OK(created);
    QCOMPARE(created->sensitivity, expected);
}

void StoreTest::privateAreasComeFromSettings()
{
    QCOMPARE(store().privateAreas(),
             QStringList({QStringLiteral("health"), QStringLiteral("money"), QStringLiteral("people")}));

    VERIFY_OK(store().setSetting(settings::privateAreasKey(), QStringLiteral("work/secret-client, Journal")));
    QCOMPARE(store().privateAreas(), QStringList({QStringLiteral("work/secret-client"), QStringLiteral("journal")}));

    const auto journal = store().create(draft(QStringLiteral("Dear diary."), QStringLiteral("journal/2026")), theUser());
    VERIFY_OK(journal);
    QCOMPARE(journal->sensitivity, Sensitivity::Private);
    const auto client = store().create(draft(QStringLiteral("Client detail."), QStringLiteral("work/secret-client")), theUser());
    VERIFY_OK(client);
    QCOMPARE(client->sensitivity, Sensitivity::Private);
    // Health is no longer in the list.
    const auto health = store().create(draft(QStringLiteral("Vitamin D in winter."), QStringLiteral("health")), theUser());
    VERIFY_OK(health);
    QCOMPARE(health->sensitivity, Sensitivity::Normal);

    // An empty list means no area is private by default.
    VERIFY_OK(store().setSetting(settings::privateAreasKey(), QString()));
    QVERIFY(store().privateAreas().isEmpty());
    QCOMPARE(store().defaultSensitivity(QStringLiteral("journal")), Sensitivity::Normal);
}

void StoreTest::movingIntoAPrivateAreaRaisesSensitivity()
{
    const auto created = store().create(draft(QStringLiteral("Ana's birthday is in May."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);
    QCOMPARE(created->sensitivity, Sensitivity::Normal);

    MemoryFields toPeople;
    toPeople.area = QStringLiteral("people/ana");
    const auto moved = store().update(created->id, 1, toPeople, theUser());
    VERIFY_OK(moved);
    QCOMPARE(moved->sensitivity, Sensitivity::Private);

    // Moving it back out does not quietly make it visible again.
    MemoryFields toGeneral;
    toGeneral.area = QStringLiteral("general");
    const auto back = store().update(created->id, 2, toGeneral, theUser());
    VERIFY_OK(back);
    QCOMPARE(back->sensitivity, Sensitivity::Private);

    // The user can say so explicitly.
    MemoryFields lower;
    lower.sensitivity = Sensitivity::Normal;
    const auto lowered = store().update(created->id, 3, lower, theUser());
    VERIFY_OK(lowered);
    QCOMPARE(lowered->sensitivity, Sensitivity::Normal);

    // And can move and set the level in one go.
    MemoryFields both;
    both.area = QStringLiteral("money");
    both.sensitivity = Sensitivity::Normal;
    const auto explicitNormal = store().update(created->id, 4, both, theUser());
    VERIFY_OK(explicitNormal);
    QCOMPARE(explicitNormal->sensitivity, Sensitivity::Normal);
}

void StoreTest::userMaySetAnySensitivity()
{
    MemoryFields sealed = draft(QStringLiteral("Only for the window."), QStringLiteral("general"));
    sealed.sensitivity = Sensitivity::Sealed;
    const auto created = store().create(sealed, theUser());
    VERIFY_OK(created);
    QCOMPARE(created->sensitivity, Sensitivity::Sealed);

    MemoryFields open = draft(QStringLiteral("Take vitamin D in winter."), QStringLiteral("health"));
    open.sensitivity = Sensitivity::Normal;
    const auto normal = store().create(open, theUser());
    VERIFY_OK(normal);
    QCOMPARE(normal->sensitivity, Sensitivity::Normal);
}

void StoreTest::agentReadsRequireActiveAndCurrent()
{
    auto fields = draft("A short lived announcement.", "general");
    fields.validFrom = formatTime(t->clock.now().addSecs(1));
    fields.validUntil = formatTime(t->clock.now().addSecs(2));
    const auto note = store().create(fields, theUser());
    VERIFY_OK(note);
    auto checkHidden = [&](const QString &id) {
        VERIFY_OK(store().get(id));
        for (bool allow : {false, true})
            QCOMPARE(store().getForAgent(id, allow).code(), ResultCode::NotFound);
    };
    checkHidden(note->id);
    for (int i = 0; i < 2; ++i) {
        t->clock.advanceSecs(1);
        VERIFY_OK(store().getForAgent(note->id, false));
    }
    t->clock.advanceSecs(1);
    checkHidden(note->id);
    const auto old = store().create(draft("The old schedule.", "general"), theUser());
    VERIFY_OK(old);
    auto next = store().supersede(old->id, 1, draft("The new schedule.", "general"), theUser());
    VERIFY_OK(next);
    checkHidden(old->id);
    const auto id = next->current.id;
    VERIFY_OK(store().archive(id, 1, theUser()));
    checkHidden(id);
    VERIFY_OK(store().restore(id, theUser()));
    VERIFY_OK(store().getForAgent(id, false));
}

void StoreTest::agentReadsNeverShowSealedOrUnallowedPrivate()
{
    const auto open = store().create(draft(QStringLiteral("Anyone may read this."), QStringLiteral("general")), theUser());
    const auto personal = store().create(draft(QStringLiteral("Blood pressure is fine."), QStringLiteral("health")), theUser());
    MemoryFields sealedFields = draft(QStringLiteral("For the window only."), QStringLiteral("general"));
    sealedFields.sensitivity = Sensitivity::Sealed;
    const auto sealed = store().create(sealedFields, theUser());
    VERIFY_OK(open);
    VERIFY_OK(personal);
    VERIFY_OK(sealed);

    // The user's own read shows everything.
    VERIFY_OK(store().get(sealed->id));
    VERIFY_OK(store().get(personal->id));

    for (const bool allowPrivate : {false, true}) {
        const auto normal = store().getForAgent(open->id, allowPrivate);
        VERIFY_OK(normal);
        QCOMPARE(normal->body, QStringLiteral("Anyone may read this."));

        // Sealed is never shown, and the answer is the one a missing id gets.
        const auto hidden = store().getForAgent(sealed->id, allowPrivate);
        const auto missing = store().getForAgent(QStringLiteral("m_nothere2"), allowPrivate);
        QCOMPARE(hidden.code(), ResultCode::NotFound);
        QCOMPARE(missing.code(), ResultCode::NotFound);
        QCOMPARE(QString(hidden.message()).replace(sealed->id, QStringLiteral("ID")),
                 QString(missing.message()).replace(QStringLiteral("m_nothere2"), QStringLiteral("ID")));
    }

    QCOMPARE(store().getForAgent(personal->id, false).code(), ResultCode::NotFound);
    const auto allowed = store().getForAgent(personal->id, true);
    VERIFY_OK(allowed);
    QCOMPARE(allowed->sensitivity, Sensitivity::Private);
}

void StoreTest::secretsAreRefusedEverywhere()
{
    // Built from pieces so this file holds nothing that looks like a credential.
    const QString token = QStringLiteral("gh") + QStringLiteral("p_") + QStringLiteral("a1B2c3D4e5F6g7H8i9J0k1L2m3N4o5P6q7R8");

    const auto check = [&](const Outcome &outcome) {
        QCOMPARE(outcome.code(), ResultCode::Rejected);
        QCOMPARE(outcome.rejectReason(), RejectReason::Secret);
        QVERIFY2(outcome.message().contains(QStringLiteral("GitHub token")), qPrintable(outcome.message()));
        QVERIFY2(!outcome.message().contains(token), "the message repeats the secret");
        QVERIFY(!outcome.message().contains(token.right(10)));
    };

    MemoryFields inBody = draft(QStringLiteral("Deploy with ") + token, QStringLiteral("work"));
    check(store().create(inBody, theUser()).outcome());

    MemoryFields inTitle = draft(QStringLiteral("Deploy token"), QStringLiteral("work"));
    inTitle.title = token;
    check(store().create(inTitle, theUser()).outcome());

    MemoryFields inKeywords = draft(QStringLiteral("Deploy token"), QStringLiteral("work"));
    inKeywords.keywords = QStringLiteral("deploy, ") + token;
    check(store().create(inKeywords, theUser()).outcome());

    check(store().create(draft(QStringLiteral("Harmless."), QStringLiteral("work")), theUser(), token).outcome());
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 0);
    QCOMPARE(count(t->db, "SELECT count(*) FROM revisions"), 0);

    const auto clean = store().create(draft(QStringLiteral("Deploys need the CI token from the vault."), QStringLiteral("work")), theUser());
    VERIFY_OK(clean);

    MemoryFields patchBody;
    patchBody.body = QStringLiteral("The token is ") + token;
    check(store().update(clean->id, 1, patchBody, theUser()).outcome());
    MemoryFields patchKeywords;
    patchKeywords.keywords = token;
    check(store().update(clean->id, 1, patchKeywords, theUser()).outcome());
    check(store().supersede(clean->id, 1, draft(token, QString()), theUser()).outcome());
    check(store().archive(clean->id, 1, theUser(), QStringLiteral("leaked ") + token).outcome());

    const auto loaded = store().get(clean->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), clean->toJson());

    // Nothing of it reached any table.
    Statement st = t->db.prepare("SELECT (SELECT count(*) FROM memories WHERE instr(title || body || keywords, ?1) > 0) "
                                 "+ (SELECT count(*) FROM revisions WHERE instr(snapshot || ifnull(reason, ''), ?1) > 0) "
                                 "+ (SELECT count(*) FROM proposals WHERE instr(payload, ?1) > 0)");
    st.bind(1, token);
    QVERIFY(st.next());
    QCOMPARE(st.intValue(0), 0);
}

void StoreTest::onlyTheUserChangesMemoriesDirectly()
{
    const auto created = store().create(draft(QStringLiteral("User's memory."), QStringLiteral("general")), theUser());
    VERIFY_OK(created);
    const auto proposed = store().propose(addRequest(QStringLiteral("Agent's idea."), QStringLiteral("general")), claude());
    VERIFY_OK(proposed);

    const std::vector<Actor> others = {claude(), Actor::forAgent(QString()), Actor::forImport(QStringLiteral("file.md"))};
    for (const Actor &other : others) {
        const auto expectNotAllowed = [](const Outcome &outcome) {
            QCOMPARE(outcome.code(), ResultCode::Rejected);
            QCOMPARE(outcome.rejectReason(), RejectReason::NotAllowed);
        };
        MemoryFields patch;
        patch.body = QStringLiteral("Changed by an agent.");
        expectNotAllowed(store().create(draft(QStringLiteral("Direct."), QStringLiteral("general")), other).outcome());
        expectNotAllowed(store().update(created->id, 1, patch, other).outcome());
        expectNotAllowed(store().supersede(created->id, 1, patch, other).outcome());
        expectNotAllowed(store().archive(created->id, 1, other).outcome());
        expectNotAllowed(store().restore(created->id, other).outcome());
        // An agent cannot approve its own proposal, or anyone's.
        expectNotAllowed(store().accept(proposed->id, other).outcome());
        expectNotAllowed(store().reject(proposed->id, other).outcome());
    }

    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 1);
    const auto loaded = store().get(created->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->toJson(), created->toJson());
    const auto pending = store().proposal(proposed->id);
    VERIFY_OK(pending);
    QCOMPARE(pending->status, ProposalStatus::Pending);
}

void StoreTest::historyHoldsEveryRevisionInFull()
{
    const auto created = store().create(draft(QStringLiteral("v1"), QStringLiteral("general")), theUser(), QStringLiteral("created"));
    VERIFY_OK(created);
    MemoryFields patch;
    patch.body = QStringLiteral("v2");
    t->clock.advanceSecs(1);
    VERIFY_OK(store().update(created->id, 1, patch, theUser(), QStringLiteral("edited")));
    t->clock.advanceSecs(1);
    VERIFY_OK(store().archive(created->id, 2, theUser(), QStringLiteral("archived")));
    t->clock.advanceSecs(1);
    VERIFY_OK(store().restore(created->id, theUser(), 3, QStringLiteral("restored")));

    const auto history = store().history(created->id);
    VERIFY_OK(history);
    QCOMPARE(history->size(), 4);
    const QStringList reasons = {QStringLiteral("created"), QStringLiteral("edited"), QStringLiteral("archived"),
                                 QStringLiteral("restored")};
    const QStringList bodies = {QStringLiteral("v1"), QStringLiteral("v2"), QStringLiteral("v2"), QStringLiteral("v2")};
    for (int i = 0; i < 4; ++i) {
        const Revision &r = history->at(i);
        QCOMPARE(r.rev, i + 1);
        QCOMPARE(r.snapshot.rev, i + 1);
        QCOMPARE(r.snapshot.id, created->id);
        QCOMPARE(r.snapshot.body, bodies.at(i));
        QCOMPARE(r.reason, reasons.at(i));
        QCOMPARE(r.changedBy, QStringLiteral("user"));
        QCOMPARE(r.at, r.snapshot.updatedAt);
    }

    // The stored snapshot is JSON of the whole row: every column, by name.
    Statement st = t->db.prepare("SELECT snapshot FROM revisions WHERE memory_id = ?1 AND rev = 4");
    st.bind(1, created->id);
    QVERIFY(st.next());
    const QJsonObject snapshot = QJsonDocument::fromJson(st.text(0).toUtf8()).object();
    QStringList columns;
    Statement info = t->db.prepare("SELECT name FROM pragma_table_info('memories') ORDER BY name");
    while (info.next())
        columns << info.text(0);
    QStringList keys = snapshot.keys();
    keys.sort();
    QCOMPARE(keys, columns);

    // And the last snapshot is the row as it is now.
    const auto current = store().get(created->id);
    VERIFY_OK(current);
    QCOMPARE(snapshot, current->toJson());
    QCOMPARE(history->last().snapshot.toJson(), current->toJson());
}

void StoreTest::nothingIsEverDeleted()
{
    const auto a = store().create(draft(QStringLiteral("A."), QStringLiteral("general")), theUser());
    VERIFY_OK(a);
    const auto b = store().supersede(a->id, 1, draft(QStringLiteral("B."), QString()), theUser());
    VERIFY_OK(b);
    VERIFY_OK(store().archive(b->current.id, 1, theUser()));
    const auto proposed = store().propose(addRequest(QStringLiteral("C."), QStringLiteral("general")), claude());
    VERIFY_OK(proposed);
    VERIFY_OK(store().reject(proposed->id, theUser(), QStringLiteral("no")));

    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 2);
    QCOMPARE(count(t->db, "SELECT count(*) FROM revisions"), 4);
    QCOMPARE(count(t->db, "SELECT count(*) FROM proposals"), 1);
    VERIFY_OK(store().get(a->id));
    VERIFY_OK(store().get(b->current.id));
    VERIFY_OK(store().proposal(proposed->id));
}

void StoreTest::listFiltersByStatusAndArea()
{
    const auto work = store().create(draft(QStringLiteral("Work note."), QStringLiteral("work")), theUser());
    const auto selector = store().create(draft(QStringLiteral("Selector note."), QStringLiteral("work/selector")), theUser());
    const auto workshop = store().create(draft(QStringLiteral("Workshop note."), QStringLiteral("workshop")), theUser());
    const auto home = store().create(draft(QStringLiteral("Home note."), QStringLiteral("home")), theUser());
    VERIFY_OK(work);
    VERIFY_OK(selector);
    VERIFY_OK(workshop);
    VERIFY_OK(home);
    VERIFY_OK(store().archive(home->id, 1, theUser()));

    const auto all = store().list();
    VERIFY_OK(all);
    QCOMPARE(all->size(), 4);

    MemoryFilter active;
    active.status = MemoryStatus::Active;
    const auto activeOnes = store().list(active);
    VERIFY_OK(activeOnes);
    QCOMPARE(activeOnes->size(), 3);

    MemoryFilter archived;
    archived.status = MemoryStatus::Archived;
    const auto archivedOnes = store().list(archived);
    VERIFY_OK(archivedOnes);
    QCOMPARE(archivedOnes->size(), 1);
    QCOMPARE(archivedOnes->first().id, home->id);

    // "work" means work and everything under it, but not workshop.
    MemoryFilter underWork;
    underWork.areaPrefix = QStringLiteral("work");
    const auto workOnes = store().list(underWork);
    VERIFY_OK(workOnes);
    QCOMPARE(workOnes->size(), 2);
    QCOMPARE(workOnes->at(0).id, work->id);
    QCOMPARE(workOnes->at(1).id, selector->id);

    MemoryFilter limited;
    limited.limit = 2;
    const auto two = store().list(limited);
    VERIFY_OK(two);
    QCOMPARE(two->size(), 2);

    // LIKE wildcards in the filter are plain characters.
    MemoryFilter wildcard;
    wildcard.areaPrefix = QStringLiteral("w%");
    const auto none = store().list(wildcard);
    VERIFY_OK(none);
    QCOMPARE(none->size(), 0);
}

void StoreTest::idCollisionsAreRetried()
{
    // The generator hands out the same id three times before moving on.
    int calls = 0;
    store().setIdGenerator([&calls](const QString &prefix) {
        ++calls;
        const int n = calls <= 3 ? 0 : calls;
        return prefix + QStringLiteral("aaaaaaa") + QLatin1Char("abcdefghijklmnopqrstuvwxyz"[n % 26]);
    });

    const auto first = store().create(draft(QStringLiteral("One."), QStringLiteral("general")), theUser());
    VERIFY_OK(first);
    QCOMPARE(first->id, QStringLiteral("m_aaaaaaaa"));
    const auto second = store().create(draft(QStringLiteral("Two."), QStringLiteral("general")), theUser());
    VERIFY_OK(second);
    QVERIFY(second->id != first->id);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 2);

    // First is untouched by the collision.
    const auto loaded = store().get(first->id);
    VERIFY_OK(loaded);
    QCOMPARE(loaded->body, QStringLiteral("One."));

    // A generator that never produces a free id fails cleanly instead of looping forever.
    store().setIdGenerator([](const QString &prefix) { return prefix + QStringLiteral("aaaaaaaa"); });
    const auto stuck = store().create(draft(QStringLiteral("Three."), QStringLiteral("general")), theUser());
    QCOMPARE(stuck.code(), ResultCode::Error);
    QCOMPARE(count(t->db, "SELECT count(*) FROM memories"), 2);

    store().setIdGenerator(nullptr);
    VERIFY_OK(store().create(draft(QStringLiteral("Four."), QStringLiteral("general")), theUser()));
}

void StoreTest::settingsRoundTrip()
{
    const auto missing = store().setting(QStringLiteral("nothing"), QStringLiteral("fallback"));
    VERIFY_OK(missing);
    QCOMPARE(*missing, QStringLiteral("fallback"));

    VERIFY_OK(store().setSetting(QStringLiteral("k"), QStringLiteral("one")));
    VERIFY_OK(store().setSetting(QStringLiteral("k"), QStringLiteral("two")));
    const auto value = store().setting(QStringLiteral("k"));
    VERIFY_OK(value);
    QCOMPARE(*value, QStringLiteral("two"));
    QCOMPARE(count(t->db, "SELECT count(*) FROM settings"), 1);

    QCOMPARE(store().setSetting(QString(), QStringLiteral("x")).rejectReason(), RejectReason::Validation);
}

void StoreTest::unusableAreaIsRejected()
{
    TestStore t;
    VERIFY_OK(t.opened);
    const auto refused = [](const Outcome &o) {
        return o.rejectReason() == RejectReason::Validation && o.message().contains("Did you mean 'project/tasker'?");
    };
    QVERIFY(refused(t.store->create(draft("Ships on Friday.", "projects/tasker"), theUser()).outcome()));
    QVERIFY(refused(t.store->propose(addRequest("Ships on Friday.", " Projects/Tasker "), claude()).outcome()));

    const auto note = t.store->create(draft("Ships on Monday.", "project/tasker"), theUser());
    VERIFY_OK(note);
    MemoryPatch move;
    move.area = "projects/tasker";
    QVERIFY(refused(t.store->update(note->id, 1, move, theUser()).outcome()));
    QVERIFY(refused(t.store->supersede(note->id, 1, draft("Ships on Sunday.", "projects/tasker"), theUser()).outcome()));
    for (const auto action : {ProposalAction::Update, ProposalAction::Supersede}) {
        ProposalRequest request;
        request.action = action;
        request.targetId = note->id;
        request.fields = draft("Ships on Sunday.", "projects/tasker");
        QVERIFY(refused(t.store->propose(request, claude()).outcome()));
    }

    // Nothing was written, and a good suggestion can't be accepted into a bad area.
    QCOMPARE(t.store->get(note->id)->rev, 1);
    QCOMPARE(t.store->list()->size(), 1);
    QVERIFY(t.store->proposals()->isEmpty());
    const auto waiting = t.store->propose(addRequest("Ships on Friday.", "project/tasker"), claude());
    VERIFY_OK(waiting);
    QVERIFY(refused(t.store->accept(waiting->id, theUser(), move).outcome()));
    QCOMPARE(t.store->proposal(waiting->id)->status, ProposalStatus::Pending);
    VERIFY_OK(t.store->accept(waiting->id, theUser()));
}

void StoreTest::olderAreaStaysUsable()
{
    TestStore t;
    VERIFY_OK(t.opened);
    // Saved while a rule named the area; the rule is gone since.
    Scopes scopes(t.db);
    ScopeRule named;
    named.pattern = "~/somewhere";
    named.areasAllowed = QStringList{"projects"};
    const auto rule = scopes.addRule(named, theUser());
    VERIFY_OK(rule);
    const auto note = t.store->create(draft("The kiln fires at noon.", "projects/kiln"), theUser());
    VERIFY_OK(note);
    const auto waiting = t.store->propose(addRequest("Glaze dries overnight.", "projects/kiln"), claude());
    VERIFY_OK(waiting);
    VERIFY_OK(scopes.removeRule(rule->id, theUser()));

    VERIFY_OK(t.store->get(note->id));
    SearchRequest request;
    request.query = "kiln";
    request.scope = ScopeDecision::everything();
    request.areaFilter = "projects/kiln";
    const auto found = Search(t.db, t.clock).run(request);
    VERIFY_OK(found);
    QCOMPARE(found->size(), 1);

    // The window sends every field back, the unchanged area included.
    const auto edited = t.store->update(note->id, 1, draft("The kiln fires at one.", "projects/kiln"), theUser());
    VERIFY_OK(edited);
    QCOMPARE(edited->area, "projects/kiln");
    const auto replaced = t.store->supersede(note->id, 2, draft("The kiln fires at two.", ""), theUser());
    VERIFY_OK(replaced);
    const auto id = replaced->current.id;
    MemoryPatch move;
    move.area = "projects/oven";
    QVERIFY(t.store->update(id, 1, move, theUser()).outcome().isRejected());
    move.area = "project/kiln";
    VERIFY_OK(t.store->update(id, 1, move, theUser()));
    // Undoing the move is a return to a saved state, not a new filing.
    VERIFY_OK(t.store->revertTo(id, 2, 1, theUser()));

    // The waiting suggestion is held for the user, who saves it by correcting the area.
    const auto reasons = reviewReasons(t.db, *t.store->proposal(waiting->id));
    VERIFY_OK(reasons);
    QCOMPARE(*reasons, QStringList{review::unusableArea()});
    QVERIFY(t.store->accept(waiting->id, theUser()).outcome().isRejected());
    QCOMPARE(t.store->proposal(waiting->id)->status, ProposalStatus::Pending);
    const auto accepted = t.store->accept(waiting->id, theUser(), move);
    VERIFY_OK(accepted);
    QCOMPARE(accepted->memory.area, "project/kiln");
}

QTEST_GUILESS_MAIN(StoreTest)
#include "tst_store.moc"

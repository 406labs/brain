#pragma once

#include <brain/clock.h>
#include <brain/database.h>
#include <brain/paths.h>
#include <brain/store.h>
#include <brain/types.h>

#include <QTemporaryDir>
#include <QTest>

#include <memory>

// Points Brain at a fresh temporary folder. Tests never touch the real data or cache folders,
// nor T3 Code's.
class TestEnv
{
public:
    TestEnv()
    {
        Q_ASSERT(m_dir.isValid());
        qputenv("BRAIN_DATA_DIR", m_dir.filePath(QStringLiteral("data")).toUtf8());
        qputenv("BRAIN_CACHE_DIR", m_dir.filePath(QStringLiteral("cache")).toUtf8());
        qputenv("T3CODE_HOME", m_dir.filePath(QStringLiteral("t3")).toUtf8());
    }

    brain::Paths paths() const { return brain::Paths::fromEnvironment(); }
    QString databasePath() const { return paths().databasePath(); }
    QString root() const { return m_dir.path(); }

private:
    QTemporaryDir m_dir;
};

// A temporary database with a store on a fixed clock.
class TestStore
{
public:
    explicit TestStore(int busyTimeoutMs = 60000) : clock(QStringLiteral("2026-12-18T14:03:22Z"))
    {
        brain::Database::Options options;
        options.busyTimeoutMs = busyTimeoutMs;
        opened = db.open(env.databasePath(), options);
        store = std::make_unique<brain::Store>(db, clock);
    }

    TestEnv env;
    brain::FixedClock clock;
    brain::Database db;
    brain::Outcome opened;
    std::unique_ptr<brain::Store> store;
};

// An empty area leaves the area unset (supersede then keeps the old one).
inline brain::MemoryFields draft(const QString &body, const QString &area)
{
    brain::MemoryFields fields;
    fields.body = body;
    if (!area.isEmpty())
        fields.area = area;
    return fields;
}

inline brain::ProposalRequest addRequest(const QString &body, const QString &area)
{
    brain::ProposalRequest request;
    request.action = brain::ProposalAction::Add;
    request.fields = draft(body, area);
    return request;
}

inline const brain::Actor &theUser()
{
    static const brain::Actor actor = brain::Actor::user();
    return actor;
}

inline brain::Actor claude()
{
    return brain::Actor::forAgent(QStringLiteral("claude"), QStringLiteral("session-1"), QStringLiteral("ref-1"));
}

// So a failed QCOMPARE prints "private" and not a number. Qt Test finds these by ADL.
namespace brain {
#define BRAIN_TEST_PRINTABLE(Type)                                                                            \
    inline char *toString(const Type &value) { return qstrdup(toText(value).toUtf8().constData()); }
BRAIN_TEST_PRINTABLE(Kind)
BRAIN_TEST_PRINTABLE(Sensitivity)
BRAIN_TEST_PRINTABLE(MemoryStatus)
BRAIN_TEST_PRINTABLE(Origin)
BRAIN_TEST_PRINTABLE(Provenance)
BRAIN_TEST_PRINTABLE(ProposalAction)
BRAIN_TEST_PRINTABLE(ProposalStatus)
BRAIN_TEST_PRINTABLE(ResultCode)
BRAIN_TEST_PRINTABLE(RejectReason)
#undef BRAIN_TEST_PRINTABLE
} // namespace brain

// Shows the outcome when an operation that should have worked did not. The expression is
// evaluated exactly once, so it is safe to pass the operation itself.
#define VERIFY_OK(expression)                                                                                 \
    do {                                                                                                      \
        const auto &brainVerifyResult = (expression);                                                         \
        QVERIFY2(brainVerifyResult.ok(), qPrintable(describe(brainVerifyResult)));                            \
    } while (false)

inline QString describe(const brain::Outcome &outcome)
{
    return brain::toText(outcome.code()) + QLatin1Char('/') + brain::toText(outcome.rejectReason())
           + QStringLiteral(": ") + outcome.message();
}

template <typename T>
QString describe(const brain::Result<T> &result)
{
    return describe(result.outcome());
}

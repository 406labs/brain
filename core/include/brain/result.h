#pragma once

#include <QString>

#include <optional>
#include <utility>

namespace brain {

// How a core operation ended. Nothing in brain-core throws across the library boundary.
enum class ResultCode {
    Ok,
    NotFound, // no such memory, proposal or database
    Conflict, // the revision the caller started from is no longer current
    Rejected, // refused on purpose; see RejectReason
    Busy,     // another connection held the database longer than the busy timeout; safe to retry
    Error,    // I/O, SQLite or internal failure
};

enum class RejectReason {
    None,
    Validation,   // a field is missing, malformed or out of range
    Secret,       // the secret filter matched
    Duplicate,    // same content as an active memory or a pending proposal
    NotAllowed,   // this actor may not do this
    InvalidState, // the memory or proposal is not in a state that allows the operation
};

QString toText(ResultCode code);
QString toText(RejectReason reason);

// The outcome of an operation without a value. Default-constructed means success.
class [[nodiscard]] Outcome
{
public:
    Outcome() = default;

    static Outcome success() { return Outcome(); }
    static Outcome notFound(QString message) { return Outcome(ResultCode::NotFound, std::move(message)); }
    static Outcome conflict(QString message, int currentRev = 0)
    {
        Outcome o(ResultCode::Conflict, std::move(message));
        o.m_currentRev = currentRev;
        return o;
    }
    static Outcome rejected(RejectReason reason, QString message, QString relatedId = {})
    {
        Outcome o(ResultCode::Rejected, std::move(message));
        o.m_reason = reason;
        o.m_relatedId = std::move(relatedId);
        return o;
    }
    static Outcome busy(QString message) { return Outcome(ResultCode::Busy, std::move(message)); }
    static Outcome error(QString message) { return Outcome(ResultCode::Error, std::move(message)); }

    bool ok() const { return m_code == ResultCode::Ok; }
    explicit operator bool() const { return ok(); }

    ResultCode code() const { return m_code; }
    bool isNotFound() const { return m_code == ResultCode::NotFound; }
    bool isConflict() const { return m_code == ResultCode::Conflict; }
    bool isRejected() const { return m_code == ResultCode::Rejected; }
    bool isBusy() const { return m_code == ResultCode::Busy; }
    bool isError() const { return m_code == ResultCode::Error; }

    // Why it was rejected; None unless code() is Rejected.
    RejectReason rejectReason() const { return m_reason; }
    // Human-readable, safe to print: it never contains a rejected secret.
    const QString &message() const { return m_message; }
    // For Duplicate: the id of the memory or proposal that already has this content.
    const QString &relatedId() const { return m_relatedId; }
    // For Conflict: the revision that is current now (0 if unknown).
    int currentRev() const { return m_currentRev; }

private:
    Outcome(ResultCode code, QString message) : m_code(code), m_message(std::move(message)) {}

    ResultCode m_code = ResultCode::Ok;
    RejectReason m_reason = RejectReason::None;
    QString m_message;
    QString m_relatedId;
    int m_currentRev = 0;
};

// A value, or the Outcome that explains why there is none.
template <typename T>
class [[nodiscard]] Result
{
public:
    Result(T value) : m_value(std::move(value)) {}
    Result(Outcome failure) : m_outcome(std::move(failure))
    {
        // A success without a value is a bug in the caller; never report it as success.
        if (m_outcome.ok())
            m_outcome = Outcome::error(QStringLiteral("internal error: success without a value"));
    }

    bool ok() const { return m_value.has_value(); }
    explicit operator bool() const { return ok(); }

    const Outcome &outcome() const { return m_outcome; }
    ResultCode code() const { return m_outcome.code(); }
    RejectReason rejectReason() const { return m_outcome.rejectReason(); }
    const QString &message() const { return m_outcome.message(); }
    const QString &relatedId() const { return m_outcome.relatedId(); }
    int currentRev() const { return m_outcome.currentRev(); }

    // Only valid when ok().
    const T &value() const & { return *m_value; }
    T &value() & { return *m_value; }
    T &&take() { return std::move(*m_value); }
    const T &operator*() const { return *m_value; }
    const T *operator->() const { return &*m_value; }

private:
    std::optional<T> m_value;
    Outcome m_outcome;
};

} // namespace brain

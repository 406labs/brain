#pragma once

#include <QDateTime>
#include <QString>

#include <optional>

namespace brain {

// The core never asks the system for the time directly, so tests can fix it.
class Clock
{
public:
    virtual ~Clock();
    virtual QDateTime now() const = 0; // UTC
};

class SystemClock final : public Clock
{
public:
    QDateTime now() const override;
    static const SystemClock &instance();
};

// A clock that only moves when told to. Not thread-safe to change while other threads read it.
class FixedClock final : public Clock
{
public:
    explicit FixedClock(const QDateTime &start);
    // Accepts the stored format, e.g. "2026-12-18T14:03:22Z". An unparseable string gives the epoch.
    explicit FixedClock(const QString &isoUtc);

    QDateTime now() const override;
    void set(const QDateTime &time);
    void advanceSecs(qint64 seconds);

private:
    QDateTime m_now;
};

// The one stored time format: ISO 8601 UTC with seconds, "2026-12-18T14:03:22Z".
// Strings in this format sort in time order, which the SQL filters rely on.
QString formatTime(const QDateTime &time);

// Strict: only the stored format is accepted.
std::optional<QDateTime> parseTime(const QString &text);

} // namespace brain

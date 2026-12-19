#include "brain/clock.h"

#include <QTimeZone>

namespace brain {

namespace {

const QString kFormat = QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'");

bool isDigits(const QString &s, int from, int count)
{
    for (int i = from; i < from + count; ++i) {
        if (s.at(i) < QLatin1Char('0') || s.at(i) > QLatin1Char('9'))
            return false;
    }
    return true;
}

} // namespace

Clock::~Clock() = default;

QDateTime SystemClock::now() const
{
    return QDateTime::currentDateTimeUtc();
}

const SystemClock &SystemClock::instance()
{
    static const SystemClock clock;
    return clock;
}

FixedClock::FixedClock(const QDateTime &start) : m_now(start.toUTC()) {}

FixedClock::FixedClock(const QString &isoUtc)
    : m_now(parseTime(isoUtc).value_or(QDateTime::fromSecsSinceEpoch(0, QTimeZone::UTC)))
{
}

QDateTime FixedClock::now() const
{
    return m_now;
}

void FixedClock::set(const QDateTime &time)
{
    m_now = time.toUTC();
}

void FixedClock::advanceSecs(qint64 seconds)
{
    m_now = m_now.addSecs(seconds);
}

QString formatTime(const QDateTime &time)
{
    return time.toUTC().toString(kFormat);
}

std::optional<QDateTime> parseTime(const QString &text)
{
    // Check the shape by hand: QDateTime::fromString is more forgiving than the stored format.
    if (text.size() != 20 || text.at(4) != QLatin1Char('-') || text.at(7) != QLatin1Char('-')
        || text.at(10) != QLatin1Char('T') || text.at(13) != QLatin1Char(':')
        || text.at(16) != QLatin1Char(':') || text.at(19) != QLatin1Char('Z')) {
        return std::nullopt;
    }
    if (!isDigits(text, 0, 4) || !isDigits(text, 5, 2) || !isDigits(text, 8, 2) || !isDigits(text, 11, 2)
        || !isDigits(text, 14, 2) || !isDigits(text, 17, 2)) {
        return std::nullopt;
    }

    const QDate date(text.mid(0, 4).toInt(), text.mid(5, 2).toInt(), text.mid(8, 2).toInt());
    const QTime time(text.mid(11, 2).toInt(), text.mid(14, 2).toInt(), text.mid(17, 2).toInt());
    if (!date.isValid() || !time.isValid())
        return std::nullopt;
    return QDateTime(date, time, QTimeZone::UTC);
}

} // namespace brain

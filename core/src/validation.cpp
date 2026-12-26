#include "validation_p.h"
#include "searchterms_p.h"
#include <QRegularExpression>

#include "brain/area.h"
#include "brain/clock.h"
#include "brain/secretfilter.h"

namespace brain::validation {

namespace {

Outcome invalid(const QString &message)
{
    return Outcome::rejected(RejectReason::Validation, message);
}

Outcome normalizeTime(std::optional<QString> &value, const char *name)
{
    if (!value)
        return Outcome::success();
    const QString trimmed = value->trimmed();
    if (trimmed.isEmpty()) { // an empty string clears the field on update
        value = QString();
        return Outcome::success();
    }
    const auto parsed = parseTime(trimmed);
    if (!parsed) {
        return invalid(QStringLiteral("%1 must be a UTC time like 2026-12-18T14:03:22Z")
                           .arg(QLatin1String(name)));
    }
    value = formatTime(*parsed);
    return Outcome::success();
}

Outcome secretIn(const QString &text, const char *where)
{
    const SecretCheck check = SecretFilter::check(text);
    if (check)
        return Outcome::success();
    return Outcome::rejected(RejectReason::Secret,
                             QStringLiteral("the %1 %2; secrets are not stored").arg(QLatin1String(where), check.reason()));
}

bool isControl(QChar c)
{
    const ushort u = c.unicode();
    return u < 0x20 || (u >= 0x7f && u <= 0x9f);
}

// For single-line fields: a control character (NUL, ESC, ...) becomes a space, so it can neither
// reach a terminal nor glue two halves of a word together.
QString withoutControls(const QString &raw)
{
    QString text = raw;
    for (QChar &c : text) {
        if (isControl(c))
            c = QLatin1Char(' ');
    }
    return text;
}

} // namespace

int length(const QString &text)
{
    int count = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        // A surrogate pair is one character.
        if (text.at(i).isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
            ++i;
        ++count;
    }
    return count;
}

QString deriveTitle(const QString &body)
{
    QString line;
    const auto lines = QStringView(body).split(QLatin1Char('\n'));
    for (const QStringView candidate : lines) {
        line = candidate.toString().simplified();
        // Drop Markdown heading, quote and list markers.
        qsizetype start = 0;
        while (start < line.size() && QStringLiteral("#>-*\u2022 ").contains(line.at(start)))
            ++start;
        line = line.mid(start).trimmed();
        if (!line.isEmpty())
            break;
    }

    if (length(line) <= limits::DerivedTitleMax)
        return line;

    // Cut at a word boundary when one is near, and say that it was cut.
    const QList<uint> points = line.toUcs4();
    QString cut = QString::fromUcs4(reinterpret_cast<const char32_t *>(points.constData()),
                                    limits::DerivedTitleMax - 1);
    const qsizetype space = cut.lastIndexOf(QLatin1Char(' '));
    if (space >= cut.size() - 20 && space > 0)
        cut.truncate(space);
    return cut.trimmed() + QChar(0x2026);
}

QString agentHeading(const QString &derived)
{
    if (!derived.endsWith(QChar(0x2026))) return derived;

    // Use an intact opening clause if the first line was cut mid-sentence.
    static const QRegularExpression boundary(
        R"([,;:.]\s|\s(?:that|so that|because|which|para que|porque)\s)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression lead(R"(^(?:when(?=\s+\w+ing\b)|for the|para el|para la)\s+)",
                                         QRegularExpression::CaseInsensitiveOption);
    const auto end = derived.indexOf(boundary);
    if (end < 0) return derived;
    auto subject = derived.left(end).trimmed().remove(lead);
    if (detail::significantTerms(subject).size() < 2) return derived;
    subject[0] = subject.at(0).toUpper();
    return subject;
}

QString cleanBody(const QString &raw)
{
    QString text = raw;
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    QString out;
    out.reserve(text.size());
    for (const QChar c : std::as_const(text)) {
        if (!isControl(c) || c == QLatin1Char('\n') || c == QLatin1Char('\t'))
            out.append(c);
    }
    return out.trimmed();
}

QString normalizeKeywords(const QString &raw)
{
    QStringList out;
    const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString keyword = withoutControls(part).simplified();
        if (keyword.isEmpty())
            continue;
        if (!out.contains(keyword, Qt::CaseInsensitive))
            out << keyword;
    }
    return out.join(QStringLiteral(", "));
}

Outcome normalize(MemoryFields &fields)
{
    if (fields.title) {
        fields.title = withoutControls(*fields.title).simplified();
        const int n = length(*fields.title);
        if (n < 1 || n > limits::TitleMax)
            return invalid(QStringLiteral("the title must be 1 to %1 characters").arg(limits::TitleMax));
    }
    if (fields.body) {
        fields.body = cleanBody(*fields.body);
        const int n = length(*fields.body);
        if (n < 1)
            return invalid(QStringLiteral("the text is empty"));
        if (n > limits::BodyMax) {
            return invalid(QStringLiteral("the text has %1 characters; the limit is %2")
                               .arg(n)
                               .arg(limits::BodyMax));
        }
    }
    if (fields.area) {
        fields.area = area::normalized(*fields.area);
        if (!area::isValid(*fields.area)) {
            return invalid(QStringLiteral("the area must be a lowercase path such as prefs, general or "
                                          "project/NAME (letters, digits, '.', '_' and '-', parts joined by '/')"));
        }
    }
    if (fields.keywords) {
        fields.keywords = normalizeKeywords(*fields.keywords);
        if (length(*fields.keywords) > limits::KeywordsMax) {
            return invalid(QStringLiteral("the keywords must be at most %1 characters in total")
                               .arg(limits::KeywordsMax));
        }
    }

    Outcome time = normalizeTime(fields.validFrom, "valid_from");
    if (!time)
        return time;
    time = normalizeTime(fields.validUntil, "valid_until");
    if (!time)
        return time;

    const auto nonEmpty = [](const std::optional<QString> &v) {
        return v && !v->isEmpty() ? v : std::optional<QString>();
    };
    return checkValidityWindow(nonEmpty(fields.validFrom), nonEmpty(fields.validUntil));
}

Outcome normalizeReason(QString &reason)
{
    reason = withoutControls(reason).simplified();
    if (length(reason) > limits::ReasonMax)
        return invalid(QStringLiteral("the reason must be at most %1 characters").arg(limits::ReasonMax));
    return Outcome::success();
}

Outcome checkSecrets(const MemoryFields &fields, const QString &reason)
{
    if (fields.title) {
        const Outcome o = secretIn(*fields.title, "title");
        if (!o)
            return o;
    }
    if (fields.body) {
        const Outcome o = secretIn(*fields.body, "text");
        if (!o)
            return o;
    }
    if (fields.keywords) {
        const Outcome o = secretIn(*fields.keywords, "keywords");
        if (!o)
            return o;
    }
    if (!reason.isEmpty())
        return secretIn(reason, "reason");
    return Outcome::success();
}

Outcome checkValidityWindow(const std::optional<QString> &from, const std::optional<QString> &until)
{
    // The stored format sorts in time order, so comparing the strings is enough.
    if (from && until && *from > *until)
        return invalid(QStringLiteral("valid_from is after valid_until"));
    return Outcome::success();
}

} // namespace brain::validation

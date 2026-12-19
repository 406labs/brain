#include "brain/secretfilter.h"

#include <QRegularExpression>

#include <array>
#include <cmath>
#include <vector>

namespace brain {

namespace {

struct Rule
{
    const char *kind;
    QRegularExpression pattern;
};

QRegularExpression rx(const char *pattern, QRegularExpression::PatternOptions options = {})
{
    QRegularExpression re(QString::fromUtf8(pattern), options | QRegularExpression::UseUnicodePropertiesOption);
    re.optimize(); // compile now, so matching from several threads never races on first use
    return re;
}

// Known token shapes. Order matters only for the name reported (Anthropic before the generic sk-).
const std::vector<Rule> &tokenRules()
{
    static const std::vector<Rule> rules = {
        {"private key block", rx("-----BEGIN (?:[A-Z0-9]+ )*PRIVATE KEY(?: BLOCK)?-----")},
        {"Slack token", rx("(?<![A-Za-z0-9])xox[abcdeprs]-[A-Za-z0-9-]{8,}")},
        {"GitHub token", rx("(?<![A-Za-z0-9_])(?:gh[pousr]_[A-Za-z0-9]{16,}|github_pat_[A-Za-z0-9_]{16,})")},
        {"AWS access key id", rx("(?<![A-Za-z0-9])(?:AKIA|ASIA)[A-Z0-9]{16}(?![A-Za-z0-9])")},
        {"AWS secret access key",
         rx("aws[_-]?secret(?:[_-]?access)?[_-]?key[\"']?\\s*[=:]\\s*[\"']?[A-Za-z0-9/+=]{20,}",
            QRegularExpression::CaseInsensitiveOption)},
        {"Anthropic API key", rx("(?<![A-Za-z0-9])sk-ant-[A-Za-z0-9_-]{16,}")},
        // A digit is required so hyphenated prose that happens to start with "sk-" is not caught.
        {"OpenAI API key", rx("(?<![A-Za-z0-9])sk-(?=[A-Za-z0-9_-]*[0-9])[A-Za-z0-9_-]{20,}")},
        {"Stripe key", rx("(?<![A-Za-z0-9])[sr]k_(?:live|test)_[A-Za-z0-9]{16,}")},
        {"Google API key", rx("(?<![A-Za-z0-9_-])AIza[0-9A-Za-z_-]{35}")},
        {"JSON Web Token",
         rx("(?<![A-Za-z0-9_-])eyJ[A-Za-z0-9_-]{8,}\\.eyJ[A-Za-z0-9_-]{8,}\\.[A-Za-z0-9_-]*")},
        {"URL with embedded credentials", rx("[A-Za-z][A-Za-z0-9+.-]*://[^\\s/?#@:]+:[^\\s/?#@]+@")},
    };
    return rules;
}

// name = value, name: value, "name": "value". The name must end in a credential word that is a
// whole part of the identifier, so `tokenizer:` and `session_token_ttl =` do not match.
const QRegularExpression &assignmentPattern()
{
    static const QRegularExpression re = rx(
        "(?<![\\p{L}\\p{N}])(?:[\\p{L}\\p{N}]+[_.-])*"
        "(?:password|passwd|pwd|contrase\\x{00F1}a|contrasena|secret|token|api[_-]?key|access[_-]?key|"
        "private[_-]?key|secret[_-]?key)"
        "[\"']?\\s*(=|:)\\s*([\"']?)([^\\s\"']+)",
        QRegularExpression::CaseInsensitiveOption);
    return re;
}

const QRegularExpression &urlPattern()
{
    static const QRegularExpression re = rx("[A-Za-z][A-Za-z0-9+.-]*://\\S+");
    return re;
}

// Candidates for the entropy check: long runs of base64 / base62 / base32 characters.
const QRegularExpression &longTokenPattern()
{
    static const QRegularExpression re = rx("[A-Za-z0-9+/=_-]{32,}");
    return re;
}

struct Classes
{
    bool lower = false;
    bool upper = false;
    bool digit = false;
    bool symbol = false;
    bool letter() const { return lower || upper; }
};

Classes classesOf(QStringView text)
{
    Classes c;
    for (const QChar ch : text) {
        if (ch.isDigit())
            c.digit = true;
        else if (ch.isLower())
            c.lower = true;
        else if (ch.isUpper())
            c.upper = true;
        else if (ch.isLetter())
            c.lower = true; // caseless scripts count as letters
        else
            c.symbol = true;
    }
    return c;
}

bool isPlaceholder(const QString &value)
{
    static const std::array<const char *, 10> words = {
        "example", "placeholder", "changeme", "redacted", "your_", "your-", "xxxx", "****", "...", "\xE2\x80\xA6",
    };
    const QString lower = value.toLower();
    for (const char *word : words) {
        if (lower.contains(QString::fromUtf8(word)))
            return true;
    }
    // References to a value held elsewhere: $VAR, ${VAR}, %VAR%, <token>, {{token}}, env("X"), a[b].
    static const QRegularExpression reference = rx("^(?:\\$\\{?[A-Za-z_]|%[A-Za-z_]+%|<|\\{\\{)|[(\\[]");
    if (reference.match(value).hasMatch())
        return true;
    // A URL after the colon is prose ("token: https://..."); URLs with credentials are caught above.
    return value.contains(QLatin1String("://"));
}

bool isRealValue(QString value, bool equalsSign)
{
    while (!value.isEmpty() && QStringLiteral(",;.)").contains(value.back()))
        value.chop(1);
    if (isPlaceholder(value))
        return false;

    const Classes c = classesOf(value);
    if (equalsSign) {
        // name=value is how configuration is written; be strict.
        return value.size() >= 6 && ((c.digit && c.letter()) || (c.lower && c.upper && c.symbol));
    }
    // name: value is also how prose is written ("the secret: consistency"); ask for more.
    return value.size() >= 8 && c.digit && c.letter();
}

bool hasCredentialAssignment(const QString &text)
{
    auto it = assignmentPattern().globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (isRealValue(m.captured(3), m.captured(1) == QLatin1String("=")))
            return true;
    }
    return false;
}

double shannonEntropy(QStringView text)
{
    std::array<int, 128> counts{};
    for (const QChar ch : text)
        ++counts[ch.unicode() & 0x7f];
    double entropy = 0.0;
    const double n = double(text.size());
    for (const int count : counts) {
        if (count > 0) {
            const double p = count / n;
            entropy -= p * std::log2(p);
        }
    }
    return entropy;
}

bool isHexLike(QStringView token)
{
    for (const QChar ch : token) {
        const ushort u = ch.unicode();
        const bool hex = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
        if (!hex && u != '-' && u != '_')
            return false;
    }
    return true;
}

// How often the token switches between letters and digits, per character. Separators restart
// the count, so paths, dates and kebab- or snake-case names (parts that are all letters or all
// digits) score near zero, while random base62/base64/base32 scores about 0.27.
double letterDigitSwitchRate(QStringView token)
{
    int switches = 0;
    int previous = 0; // 0 none, 1 letter, 2 digit
    for (const QChar ch : token) {
        const ushort u = ch.unicode();
        if (u == '-' || u == '_' || u == '/' || u == '+' || u == '=') {
            previous = 0;
            continue;
        }
        const int current = ch.isDigit() ? 2 : 1;
        if (previous != 0 && previous != current)
            ++switches;
        previous = current;
    }
    return double(switches) / double(token.size());
}

// Provisional thresholds, chosen on simulated tokens and a list of long identifiers: random
// tokens of 32+ characters pass both about 95% of the time; file paths, camelCase names with a
// version digit and dated file names pass neither.
constexpr double kMinEntropyBits = 3.6;
constexpr double kMinSwitchRate = 0.10;

bool hasHighEntropyToken(const QString &text)
{
    // URLs carry long opaque ids (documents, commits, shares) that are not credentials.
    QString withoutUrls = text;
    withoutUrls.replace(urlPattern(), QStringLiteral(" "));

    auto it = longTokenPattern().globalMatch(withoutUrls);
    while (it.hasNext()) {
        const QString token = it.next().captured(0);
        if (isHexLike(token)) // UUIDs, git SHAs, checksums
            continue;
        const Classes c = classesOf(token);
        if (!c.digit || !c.letter())
            continue;
        if (shannonEntropy(token) >= kMinEntropyBits && letterDigitSwitchRate(token) >= kMinSwitchRate)
            return true;
    }
    return false;
}

SecretCheck found(const char *kind)
{
    SecretCheck check;
    check.ok = false;
    check.kind = QString::fromLatin1(kind);
    return check;
}

} // namespace

QString SecretCheck::reason() const
{
    return ok ? QString() : QStringLiteral("looks like it contains a secret (%1)").arg(kind);
}

SecretCheck SecretFilter::check(const QString &text)
{
    if (text.isEmpty())
        return SecretCheck();

    for (const Rule &rule : tokenRules()) {
        if (rule.pattern.match(text).hasMatch())
            return found(rule.kind);
    }
    if (hasCredentialAssignment(text))
        return found("password or token assignment");
    if (hasHighEntropyToken(text))
        return found("long random token");
    return SecretCheck();
}

} // namespace brain

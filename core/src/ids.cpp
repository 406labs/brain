#include "brain/ids.h"

#include <QRandomGenerator>

namespace brain::ids {

namespace {

const char kAlphabet[] = "abcdefghijklmnopqrstuvwxyz234567";

bool hasShape(const QString &text, QLatin1String prefix)
{
    if (text.size() != prefix.size() + RandomLength || !text.startsWith(prefix))
        return false;
    for (qsizetype i = prefix.size(); i < text.size(); ++i) {
        const ushort u = text.at(i).unicode();
        const bool ok = (u >= 'a' && u <= 'z') || (u >= '2' && u <= '7');
        if (!ok)
            return false;
    }
    return true;
}

} // namespace

QString generate(const QString &prefix)
{
    QString id = prefix;
    id.reserve(prefix.size() + RandomLength);
    // The system generator is thread-safe and securely seeded.
    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 0; i < RandomLength; ++i)
        id.append(QLatin1Char(kAlphabet[rng->bounded(32)]));
    return id;
}

QString newMemoryId()
{
    return generate(QStringLiteral("m_"));
}

QString newProposalId()
{
    return generate(QStringLiteral("p_"));
}

bool isMemoryId(const QString &text)
{
    return hasShape(text, QLatin1String("m_"));
}

bool isProposalId(const QString &text)
{
    return hasShape(text, QLatin1String("p_"));
}

} // namespace brain::ids

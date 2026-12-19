#include "brain/contenthash.h"

#include <QCryptographicHash>

namespace brain {

QString normalizeForHash(const QString &text)
{
    // Case folding can leave a string denormalised, so compose again at the end.
    return text.normalized(QString::NormalizationForm_C)
        .simplified()
        .toCaseFolded()
        .normalized(QString::NormalizationForm_C);
}

QString contentHash(const QString &title, const QString &body)
{
    const QString joined = normalizeForHash(title) + QLatin1Char('\n') + normalizeForHash(body);
    return QString::fromLatin1(QCryptographicHash::hash(joined.toUtf8(), QCryptographicHash::Sha256).toHex());
}

} // namespace brain

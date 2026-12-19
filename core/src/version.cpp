#include "brain/version.h"

#include <sqlite3.h>

namespace brain {

QString version()
{
    return QStringLiteral(BRAIN_VERSION);
}

QString sqliteVersion()
{
    return QString::fromLatin1(sqlite3_libversion());
}

} // namespace brain

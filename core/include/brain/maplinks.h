#pragma once
#include <brain/database.h>
#include <QHash>
#include <QStringList>

namespace brain {
struct MapLink {
    int a, b; // indices in the supplied map
    QString reason;
};

// Desktop only. Document samples and matching terms never enter the recall index.
// Without a model, rank by text evidence alone.
Result<QList<MapLink>> mapLinks(Database &db, const QStringList &ids,
                                const QHash<QString, QStringList> &nearest);
} // namespace brain

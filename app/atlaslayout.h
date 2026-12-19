#pragma once

#include <QHash>
#include <QString>
#include <QVector3D>
#include <vector>

struct MapPin {
    QString id;
    QVector3D point;
    int group, parent;
};

// Permute the supplied surface sites, keeping unindexed notes in their topic layout.
int arrangeByMeaning(QList<MapPin> &pins, const QHash<QString, std::vector<float>> &vectors);

// Turn the initial sites into separated neighborhoods on a flat canvas.
void relaxGraph(QList<MapPin> &pins);

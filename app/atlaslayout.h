#pragma once

#include <QHash>
#include <QStringList>
#include <QVector3D>
#include <vector>

struct MapPin {
    QString id;
    QVector3D point;
    int group, parent; // parent is a layout spring, independent of visible links
};

// Permute the supplied surface sites, keeping unindexed notes in their topic layout.
int arrangeByMeaning(QList<MapPin> &pins, const QHash<QString, std::vector<float>> &vectors,
                     QHash<QString, QStringList> *neighbors = nullptr);

// Turn the initial sites into separated neighborhoods on a flat canvas.
void relaxGraph(QList<MapPin> &pins);

// Within each topic, swap which note takes which place so linked notes sit
// close together. Places, topics and springs stay put. Returns each note's new index.
QList<int> shortenLinks(QList<MapPin> &pins, const QList<QPair<int, int>> &links);

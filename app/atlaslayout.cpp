#include "atlaslayout.h"
#include <brain/embedder.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace {
struct Neighbor {
    int index;
    float similarity;
};

// On a unit sphere, pulling two neighbors together means increasing their
// dot product. Keep both ends' contributions so each swap costs O(degree).
struct Attraction {
    int index;
    float weight;
};
}

int arrangeByMeaning(QList<MapPin> &pins, const QHash<QString, std::vector<float>> &vectors,
                     QHash<QString, QStringList> *neighbors)
{
    if (neighbors) neighbors->clear();
    const int n = pins.size();
    QList<QList<Neighbor>> nearest(n);
    QList<int> indexed;
    for (int i = 0; i < n; ++i) {
        const auto a = vectors.constFind(pins[i].id);
        if (a == vectors.cend()) continue;
        for (int j : indexed) {
            const auto score = brain::embedding::cosine(*a, *vectors.constFind(pins[j].id));
            if (!score) continue;
            nearest[i].append({j, float(*score)});
            nearest[j].append({i, float(*score)});
        }
        indexed << i;
    }
    indexed.removeIf([&](int i) { return nearest[i].isEmpty(); });
    if (indexed.size() < 2) return 0;

    QList<QList<Attraction>> graph(n);
    QList<QVector3D> direction(n), force(n);
    for (int i : indexed) {
        direction[i] = pins[i].point.normalized();
        std::sort(nearest[i].begin(), nearest[i].end(), [](Neighbor a, Neighbor b) {
            return a.similarity > b.similarity || (a.similarity == b.similarity && a.index < b.index);
        });
        // Scale against the local background so a uniformly high baseline
        // for one model doesn't pull all the memories together.
        const auto &row = nearest.at(i);
        const float baseline = row[row.size()/2].similarity;
        if (neighbors) {
            auto &top = (*neighbors)[pins[i].id];
            for (const auto &candidate : row.mid(0,4)) {
                if (candidate.similarity <= 0 || (row.size() > 4 && candidate.similarity <= baseline)) break;
                top << pins[candidate.index].id;
            }
        }
        for (int k = 0; k < std::min<int>(10, row.size()); ++k) {
            const auto [j, similarity] = row[k];
            const float strength = similarity - baseline;
            if (strength <= 0) break;
            const float weight = strength / (k + 1);
            graph[i].append({j, weight});
            graph[j].append({i, weight});
        }
    }
    for (int i : indexed)
        for (auto [j, weight] : graph.at(i))
            force[i] += direction[j] * weight;

    // The occupied sites never change. This prevents dense neighborhoods
    // collapsing to a single dot and preserves both hemispheres.
    QList<float> mutual(n, 0);
    for (int pass = 0; pass < 16; ++pass) {
        bool moved = false;
        for (int i : indexed) {
            for (auto [j, weight] : graph.at(i)) mutual[j] += weight;
            int best = -1;
            float gain = 1e-6f;
            for (int j : indexed) {
                const auto delta = direction[j] - direction[i];
                // Their shared edge has the same length after the swap.
                const float improvement = QVector3D::dotProduct(delta, force[i] - force[j])
                                        - mutual[j] * delta.lengthSquared();
                if (improvement > gain) {
                    best = j;
                    gain = improvement;
                }
            }
            for (auto edge : graph.at(i)) mutual[edge.index] = 0;
            if (best < 0) continue;
            const auto delta = direction[best] - direction[i];
            for (auto [j, weight] : graph.at(i)) force[j] += delta * weight;
            for (auto [j, weight] : graph.at(best)) force[j] -= delta * weight;
            std::swap(direction[i], direction[best]);
            std::swap(pins[i].point, pins[best].point);
            moved = true;
        }
        if (!moved) break;
    }

    // These springs keep related pins close in 2D even without enough evidence for a line.
    for (auto &pin : pins) pin.parent = -1;
    for (int i : indexed) {
        const auto &row = nearest.at(i);
        for (int k = 0; k < std::min<int>(4, row.size()); ++k) {
            const auto [j, similarity] = row[k];
            if (similarity < .30f || QVector3D::dotProduct(direction[i], direction[j]) < .5f)
                continue;
            int root = j;
            while (pins[root].parent >= 0) root = pins[root].parent;
            if (root == i) continue;
            pins[i].parent = j;
            break;
        }
    }
    return indexed.size();
}

void relaxGraph(QList<MapPin> &pins)
{
    const int n = pins.size();
    if (n < 3) return;
    std::vector<int> component(n), order(n);
    std::vector<QVector3D> points(n), movement(n);
    std::iota(order.begin(), order.end(), 0);
    for (int i=0; i<n; ++i) {
        int root = i;
        while (pins[root].parent >= 0) root = pins[root].parent;
        component[i] = root;
        const auto p = pins[i].point;
        points[i] = {p.x()*1.5f, p.y(), 0};
    }

    // Short springs pull connected memories together. Leave a wider gap
    // between trees, even when two different topics have the same color.
    const float gap = 1.22f/std::sqrt(float(std::max(n, 8)));
    const float reach = gap*2.15f;
    for (int pass=0; pass<64; ++pass) {
        std::fill(movement.begin(), movement.end(), QVector3D());
        for (int i=0; i<n; ++i) {
            const int j = pins[i].parent;
            if (j < 0) continue;
            const auto delta = points[j]-points[i];
            const auto pull = delta * (.22f * (1-gap/std::max(gap,delta.length())));
            movement[i] += pull;
            movement[j] -= pull;
        }
        // Only test nearby points, keeping a full 700-dot map interactive.
        std::sort(order.begin(),order.end(),[&](int a,int b) {
            return points[a].x() < points[b].x() || (points[a].x()==points[b].x() && a<b);
        });
        for (int a=0; a<n; ++a) {
            const int i = order[a];
            for (int b=a+1; b<n; ++b) {
                const int j = order[b];
                auto delta = points[j]-points[i];
                if (delta.x() >= reach) break;
                const bool linked = component[i]==component[j];
                const float distance = linked ? gap : reach;
                if (delta.lengthSquared() >= distance*distance) continue;
                if (delta.isNull()) delta.setX(.0001f);
                const auto push = delta * ((distance/delta.length()-1) * (linked ? .38f : .11f));
                movement[i] -= push;
                movement[j] += push;
            }
        }
        for (int i=0; i<n; ++i) {
            const float step = gap*.25f;
            points[i] += movement[i] * (step/std::max(step,movement[i].length()));
        }
    }
    auto low = points.front(), high = low;
    for (const auto &p : points) {
        low.setX(std::min(low.x(),p.x()));
        low.setY(std::min(low.y(),p.y()));
        high.setX(std::max(high.x(),p.x()));
        high.setY(std::max(high.y(),p.y()));
    }
    const auto center = (low+high)/2;
    const auto extent = (high-low)/2;
    for (int i=0; i<n; ++i) {
        const auto p = points[i]-center;
        pins[i].point = {.8f*p.x()/std::max(.8f,extent.x()), .8f*p.y()/std::max(.55f,extent.y()), 0};
    }
}

QList<int> shortenLinks(QList<MapPin> &pins, const QList<QPair<int, int>> &links)
{
    const int n = pins.size();
    QList<int> place(n), occupant(n);
    std::iota(place.begin(), place.end(), 0);
    std::iota(occupant.begin(), occupant.end(), 0);
    QList<QList<int>> linked(n);
    for (const auto &[a, b] : links) {
        if (a == b || a < 0 || b < 0 || a >= n || b >= n) continue;
        linked[a] << b;
        linked[b] << a;
    }
    QHash<int, QList<int>> topic;
    for (int i = 0; i < n; ++i) topic[pins[i].group] << i;
    // Total line length from a note at point, leaving out its line to other,
    // which a swap between the two doesn't change.
    auto length = [&](int note, const QVector3D &point, int other) {
        float sum = 0;
        for (int k : linked.at(note))
            if (k != other) sum += (point - pins[place[k]].point).length();
        return sum;
    };
    for (int pass = 0; pass < 12; ++pass) {
        bool improved = false;
        for (int i = 0; i < n; ++i) {
            if (linked.at(i).isEmpty()) continue;
            const auto here = pins[place[i]].point;
            int best = -1;
            float gain = 1e-5f;
            for (int spot : topic.value(pins[place[i]].group)) {
                const int j = occupant[spot];
                if (j == i) continue;
                const auto there = pins[spot].point;
                const float saved = length(i, here, j) + length(j, there, i) - length(i, there, j) - length(j, here, i);
                if (saved > gain) { gain = saved; best = j; }
            }
            if (best < 0) continue;
            std::swap(place[i], place[best]);
            occupant[place[i]] = i;
            occupant[place[best]] = best;
            improved = true;
        }
        if (!improved) break;
    }
    QStringList ids;
    for (const auto &pin : std::as_const(pins)) ids << pin.id;
    for (int spot = 0; spot < n; ++spot) pins[spot].id = ids[occupant[spot]];
    return place;
}

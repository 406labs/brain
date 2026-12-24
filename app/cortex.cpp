#include "cortex.h"
#include "models.h"
#include <brain/store.h>
#include <QFile>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QVector2D>
#include <QtEndian>
#include <algorithm>
#include <cmath>

namespace {
struct Vertex {
    QVector3D point, normal;
    float sulcus;
};
struct Mesh {
    QList<Vertex> vertices;
    QList<int> indices;
    Mesh()
    {
        QFile file(":/atlas/cortex.bin");
        if (!file.open(QIODevice::ReadOnly) || file.size() != 409632)
            return;
        const auto bytes = file.readAll();
        auto cursor = bytes.constData();
        auto read = [&]() {
            auto value = qFromLittleEndian<qint16>(cursor);
            cursor += 2;
            return value;
        };
        for (int side = 0; side != 2; ++side) {
            for (int i = 0; i < 10242; ++i) {
                float x = read()/256.f, y = read()/256.f, z = read()/256.f;
                vertices << Vertex{{x,y,z}, {}, read()/10000.f};
            }
            for (int i = 0; i < 61440; ++i)
                indices << (read() + side * 10242);
        }
        for (int i = 0; i < indices.size(); i += 3) {
            auto &a = vertices[indices[i]], &b = vertices[indices[i+1]], &c = vertices[indices[i+2]];
            const auto n = QVector3D::crossProduct(b.point-a.point,c.point-a.point);
            a.normal += n;
            b.normal += n;
            c.normal += n;
        }
        for (auto &v : vertices)
            v.normal.normalize();
    }
};
const Mesh &mesh()
{
    static const Mesh model;
    return model;
}
struct Camera {
    QVector3D right, up, eye;
    Camera(float yaw, float pitch)
    {
        float h = yaw + 1.13f, v = pitch + .48f;
        right = {std::cos(h),-std::sin(h),0};
        eye = {std::sin(h)*std::cos(v),std::cos(h)*std::cos(v),std::sin(v)};
        up = QVector3D::crossProduct(right,eye);
    }
    QVector3D transform(QVector3D point) const
    {
        return {QVector3D::dotProduct(point,right),-QVector3D::dotProduct(point,up),
                QVector3D::dotProduct(point,eye)};
    }
};
struct Sample { float x,y,z,light; };

// Gouraud shading plus the mesh's measured sulcal depth. Rasterize to a fixed
// working size so hovering, highlighting and zooming never rebuild the cortex.
QImage render(const Camera &camera, int size, bool dark)
{
    QImage image(size,size,QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QVector<float> depth(size*size,-1000);
    QVector<Sample> points;
    const auto &model = mesh();
    points.reserve(model.vertices.size());
    for (const auto &v : model.vertices) {
        auto n = camera.transform(v.normal), p = camera.transform(v.point);
        const float diffuse = -.38f*n.x() - .65f*n.y() + .62f*n.z();
        const float value = .51f + .28f*diffuse - .22f*v.sulcus + .0017f*p.z();
        points << Sample{size*(.5f+p.x()/200), size*(.5f+p.y()/200), p.z(), value};
    }
    QRgb tint[256];
    for (int i=0; i<256; ++i) {
        const float f = i/255.f;
        tint[i] = dark ? qRgb(9+57*f, 22+76*f, 44+91*f) : qRgb(37+196*f,82+163*f,148+107*f);
    }
    for (int i=0; i<model.indices.size(); i+=3) {
        const auto a = points[model.indices[i]], b = points[model.indices[i+1]], c = points[model.indices[i+2]];
        const float det = (b.y-c.y)*(a.x-c.x)+(c.x-b.x)*(a.y-c.y);
        if (std::abs(det) < .001f) continue;
        const int x0 = qMax(0,int(std::min({a.x,b.x,c.x}))), x1 = qMin(size-1,int(std::max({a.x,b.x,c.x})));
        const int y0 = qMax(0,int(std::min({a.y,b.y,c.y}))), y1 = qMin(size-1,int(std::max({a.y,b.y,c.y})));
        for (int y=y0; y<=y1; ++y) {
            auto row = reinterpret_cast<QRgb *>(image.scanLine(y));
            auto z = depth.data()+y*size;
            for (int x=x0; x<=x1; ++x) {
                const float u=((b.y-c.y)*(x-c.x)+(c.x-b.x)*(y-c.y))/det;
                const float v=((c.y-a.y)*(x-c.x)+(a.x-c.x)*(y-c.y))/det;
                const float w=1-u-v;
                if (u<0 || v<0 || w<0) continue;
                const float d = u*a.z+v*b.z+w*c.z;
                if (d <= z[x]) continue;
                z[x] = d;
                row[x] = tint[qBound(0, int(255*(u*a.light+v*b.light+w*c.light)), 255)];
            }
        }
    }
    return image;
}
}
void Cortex::orient(double horizontal, double vertical, double magnification)
{
    yaw = horizontal;
    pitch = vertical;
    zoom = magnification;
    update();
}

void Cortex::translateMap(QPointF offset, double magnification)
{
    pan = offset;
    zoom = magnification;
    placeTitles();
    update();
}

void Cortex::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickPaintedItem::geometryChange(now,before);
    if (now.size()!=before.size()) placeTitles();
}

QVector3D Cortex::project(QVector3D p) const { return flat ? p : Camera(yaw,pitch).transform(p); }
float Cortex::scale() const { return std::min(width()/224.,frame().height()/180.) * zoom; }
QPointF Cortex::screen(QVector3D p) const
{
    if (flat) {
        // The side margins hold topic labels. Without them, use the full width.
        const double margin = labelled ? std::clamp(width() * .19, 145., 275.) : 18.;
        const double rx = std::max(1., (width()*.5 - margin)/.8);
        const double ry = std::max(1., (frame().height()*.5 - 28)/.8);
        return frame().center() + pan + zoom*QPointF(p.x()*rx,p.y()*ry);
    }
    return frame().center() + project(p).toPointF()*scale();
}
namespace {
// Spread sites across a disk with a golden-angle spiral. Lift them onto
// a shallow unit cap for the same neighbor optimization used by the globe.
QList<QVector3D> planarSites(int count)
{
    QList<QVector3D> sites;
    for (int i=0; i<count; ++i) {
        const float r = .8f * std::sqrt(float(i) / std::max(6, count-1));
        const float angle = i * 2.39996323f;
        sites.append({r*std::cos(angle), r*std::sin(angle), std::sqrt(1-r*r)});
    }
    return sites;
}

// Use outer folds on both sides. The original camera must never constrain
// which hemisphere is eligible for a memory.
QList<QVector3D> surfaceSites(int count)
{
    struct Site { QVector3D point, radial; float clearance = 4; };
    QList<Site> candidates;
    for (const auto &v : mesh().vertices) {
        const auto radial = v.point.normalized();
        if (std::abs(v.point.x()) > 4 && v.sulcus < .15f &&
            QVector3D::dotProduct(v.normal, radial) > .24f && v.point.length() > 49)
            candidates.append({v.point, radial});
    }
    QList<QVector3D> sites;
    // The golden angle distributes directions over the sphere. Snap to
    // mesh vertices while maintaining separation in 3D, even in deep folds.
    for (int i = 0; i < count && !candidates.isEmpty(); ++i) {
        const float x = 1 - (2.f*i+1)/count;
        const float angle = i * 2.39996323f + .64f;
        const float r = std::sqrt(1-x*x);
        const QVector3D target(x, r*std::cos(angle), r*std::sin(angle));
        int best = 0;
        float score = -1e6;
        for (int j = 0; j < candidates.size(); ++j) {
            const auto &v = candidates.at(j);
            float fit = QVector3D::dotProduct(v.radial, target)
                      - 3.f * std::max(0.f, 4.f/count - v.clearance);
            if (v.point.x()*x < 0) fit -= 10;
            if (fit > score) { score = fit; best = j; }
        }
        const auto chosen = candidates.takeAt(best);
        sites << chosen.point;
        for (auto &v : candidates)
            v.clearance = std::min(v.clearance,(chosen.radial-v.radial).lengthSquared());
    }
    return sites;
}
}

Cortex::~Cortex()
{
    layoutWorker.clear();
    layoutWorker.waitForDone();
}

void Cortex::populate(const QVariantList &clusters, const QString &model, bool planar, const QVariantMap &names,
                      const QVariantMap &links)
{
    const bool switched = flat != planar;
    flat = planar;
    titles = names;
    ++generation;
    layoutWorker.clear();
    QList<MapPin> next;
    QList<Group> topics;
    QList<QStringList> members;
    int total = 0;
    for (const auto &cluster : clusters) {
        const auto data = cluster.toMap();
        auto ids = data["ids"].toStringList();
        if (ids.isEmpty()) continue;
        if (total >= 700) break;
        ids = ids.mid(0,700-total);
        members << ids;
        const int files = data["files"].toInt();
        const int hidden = data["hiddenCount"].toInt();
        const auto detail = files ? QString::number(files) + (files == 1 ? " file" : " files")
            : hidden ? QString("Browse %1  ›").arg(hidden) : QString();
        topics.append({data["name"].toString(),QColor(data["color"].toString()),detail,hidden > 0});
        total += ids.size();
    }
    auto sites = flat ? planarSites(total) : surfaceSites(total);
    const Camera camera(0,0);
    const int rows = (topics.size()+1)/2;
    QStringList ids;
    for (int round=0; !sites.isEmpty(); ++round) {
        for (int g=0; g<members.size() && !sites.isEmpty(); ++g) {
            if (round>=members[g].size()) continue;
            const float y = rows > 1 ? 1.5f * (g/2) / (rows-1) - .75f : 0;
            const float x = std::sqrt(1-y*y) * (g%2 ? 1 : -1);
            const auto target = topics.size()==1 ? QVector3D(0,0,1)
                : QVector3D(x,y,(g%2 == (g/2)%2) ? .6f : -.6f);
            const QVector3D planarTarget(target.x()*.54f, target.y()*.70f, 0);
            int best=0;
            float score=-10;
            for (int i=0; i<sites.size(); ++i) {
                const float fit = flat ? -(sites[i]-planarTarget).toVector2D().lengthSquared()
                                       : QVector3D::dotProduct(camera.transform(sites[i].normalized()),target);
                if (fit>score) { score=fit; best=i; }
            }
            const auto point = sites.takeAt(best);
            int parent=-1;
            float nearest=1e9;
            for (int k=0;k<next.size();++k) {
                if (next[k].group!=g || topics[g].overflow) continue;
                const auto d = (next[k].point-point).lengthSquared();
                if (d<nearest) { nearest=d; parent=k; }
            }
            ids << members[g][round];
            next.append({ids.last(),point,g,parent});
        }
    }
    QList<brain::MapLink> documentEdges;
    if (model == "documents") {
        // Reserve the ordinary atlas for memories. Document edges come only
        // from the opened collection, never from the agent embedding index.
        for (auto &pin : next) pin.parent = -1;
        for (int i = 0; i < next.size(); ++i) {
            for (const auto &id : links.value(next[i].id).toStringList()) {
                const int target = ids.indexOf(id);
                if (target < 0) continue;
                int root = target;
                while (next[root].parent >= 0) root = next[root].parent;
                if (root == i) continue;
                next[i].parent = target;
                documentEdges.append({i, target, {}});
                break;
            }
        }
    }
    const auto spec = brain::lookup(model);
    const bool useVectors = byMeaning && ids.size() >= 2 && !spec.id.isEmpty();
    // Every layout but a collection's gets its final places from the worker:
    // by meaning, or within topics so that connections stay short.
    const bool final = model != "documents" && ids.size() >= 2;
    // An unrelated database write can refresh the same library. Keep the
    // settled view, connections included, until replacements arrive, avoiding a flash.
    const bool keepPositions = !switched && final && arranged && arrangedByMeaning == byMeaning && previous == clusters;
    // When notes come or go, or the layout changes, the ones that stay wait where
    // they are for their final places instead of passing through another layout on the way.
    const bool hold = !keepPositions && !switched && final && arranged;
    if (hold) {
        QHash<QString, QVector3D> shown;
        for (const auto &pin : std::as_const(pins)) shown.insert(pin.id, pin.point);
        QList<MapPin> kept;
        for (auto pin : next) {
            if (!shown.contains(pin.id)) continue;
            pin.point = shown[pin.id];
            pin.parent = -1;
            kept << pin;
        }
        auto carried = carriedEdges(kept);
        groups = topics;
        moveTo(kept, false);
        edges = carried;
        freshEdges.clear();
        placed = 0;
        arranged = false;
        placeTitles();
        update();
        emit layoutChanged();
    } else if (!keepPositions) {
        groups = topics;
        auto start = next;
        if (flat) relaxGraph(start);
        // Connections stay up until the new ones arrive, as the notes move between layouts.
        auto carried = model == "documents" ? documentEdges : carriedEdges(start);
        // 2D and 3D positions live in different spaces, so a switch doesn't glide.
        moveTo(start, !switched);
        edges = carried;
        freshEdges.clear();
        placed = 0;
        arranged = false;
        placeTitles();
        update();
        emit layoutChanged();
    } else {
        placeTitles();
        update();
    }
    previous = clusters;
    pending = final;
    if (!final) return;

    // A search or model switch can replace this selection mid-computation.
    // Keep only the latest pending job and discard stale completions.
    layoutWorker.setMaxThreadCount(1);
    const auto path = brain::Paths::fromEnvironment().databasePath();
    const bool meaning = byMeaning;
    // getpwuid is not reentrant, so read the name here and not on the worker.
    static const QString owner = brain::ownerName();
    layoutWorker.start([this, path, ids, spec, useVectors, planar, meaning, version=generation, layout=std::move(next)]() mutable {
        brain::Database db;
        int count = 0;
        QList<brain::MapLink> connections;
        if (db.open(path, {brain::Database::Mode::ReadOnly,100})) {
            QHash<QString, QStringList> nearest;
            if (!spec.id.isEmpty()) {
                auto vectors = brain::Store(db).mapEmbeddings(ids,spec.embeddingKey());
                if (vectors && useVectors) {
                    count = arrangeByMeaning(layout,*vectors,&nearest);
                } else if (vectors) {
                    // Grouped by topic, connections still follow meaning, so both
                    // layouts show the same lines. Only the neighbours are kept.
                    auto unused = layout;
                    arrangeByMeaning(unused,*vectors,&nearest);
                }
            }
            auto found = brain::mapLinks(db,ids,nearest,owner);
            if (found) connections = std::move(*found);
        }
        if (planar) relaxGraph(layout);
        if (!count) {
            // Grouped by topic: keep each topic's places, but seat linked notes near each other.
            QList<QPair<int, int>> pairs;
            for (const auto &link : std::as_const(connections)) pairs.append({link.a, link.b});
            const auto moved = shortenLinks(layout, pairs);
            for (auto &link : connections) {
                link.a = moved[link.a];
                link.b = moved[link.b];
            }
        }
        QMetaObject::invokeMethod(this,[this,version,count,meaning,layout=std::move(layout),connections=std::move(connections)] {
            if (version != generation) return;
            QSet<QString> drawn;
            for (const auto &edge : std::as_const(edges))
                drawn.insert(pins[edge.a].id + '\n' + pins[edge.b].id);
            moveTo(layout, true);
            pending = false;
            arranged = true;
            arrangedByMeaning = meaning;
            edges = connections;
            if (!labelled) for (auto &edge : edges) edge.reason.clear();
            freshEdges.clear();
            for (const auto &edge : std::as_const(edges))
                freshEdges << !drawn.contains(pins[edge.a].id + '\n' + pins[edge.b].id);
            placed = count;
            placeTitles();
            update();
            emit layoutChanged();
        },Qt::QueuedConnection);
    });
}
QVector3D Cortex::location(const QString &id) const
{
    // Where the pin is going, so turning to face it aims at where it lands.
    for (const auto &pin : goal)
        if (pin.id==id) return pin.point;
    return {};
}
QList<brain::MapLink> Cortex::carriedEdges(const QList<MapPin> &next) const
{
    QHash<QString, int> index;
    for (int i = 0; i < next.size(); ++i) index.insert(next[i].id, i);
    QList<brain::MapLink> carried;
    for (auto edge : edges) {
        const int a = index.value(pins[edge.a].id, -1), b = index.value(pins[edge.b].id, -1);
        if (a < 0 || b < 0) continue;
        edge.a = a;
        edge.b = b;
        carried << edge;
    }
    return carried;
}
void Cortex::moveTo(QList<MapPin> next, bool smooth)
{
    QHash<QString, QVector3D> shown;
    if (smooth)
        for (const auto &pin : std::as_const(pins)) shown.insert(pin.id, pin.point);
    if (glide) glide->stop();
    goal = next;
    pins = std::move(next);
    origins.clear();
    freshPins.clear();
    bool changed = false;
    for (const auto &pin : std::as_const(goal)) {
        const auto from = shown.find(pin.id);
        const bool known = from != shown.end();
        origins << (known ? *from : pin.point);
        // Nothing fades in on a first layout: there is nothing to tell it apart from.
        freshPins << (!known && !shown.isEmpty());
        changed = changed || freshPins.last() || (known && *from != pin.point);
    }
    if (!changed) {
        step(1);
        return;
    }
    if (!glide) {
        glide = new QVariantAnimation(this);
        glide->setStartValue(0.f);
        glide->setEndValue(1.f);
        glide->setDuration(650);
        glide->setEasingCurve(QEasingCurve::InOutCubic);
        connect(glide, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) { step(value.toFloat()); });
    }
    step(0);
    glide->start();
}
void Cortex::step(float progress)
{
    glided = progress;
    // The ends are exact: blending would leave pins a hair off where they were or land.
    if (progress >= 1) {
        pins = goal;
    } else {
        for (int i = 0; i < pins.size(); ++i) {
            const auto from = origins.value(i, goal[i].point), to = goal[i].point;
            auto point = from + (to - from) * progress;
            // Over the cortex, keep to its surface instead of cutting through it.
            if (!flat && !point.isNull()) point = point.normalized() * (from.length() + (to.length() - from.length()) * progress);
            pins[i].point = progress > 0 ? point : from;
        }
    }
    placeTitles();
    update();
}
bool Cortex::behind(const QString &id) const
{
    return project(location(id)).z()<0;
}
QPointF Cortex::facing(const QString &id) const
{
    const auto v = location(id).normalized();
    if (v.isNull()) return {yaw,pitch};
    const float horizontal = std::atan2(v.x(),v.y()) - 1.13f;
    return {yaw + std::remainder(horizontal-yaw,6.2831853f),std::asin(v.z())-.48f};
}
void Cortex::illuminate(const QStringList &results, bool filtering, const QStringList &recalls,
                        const QStringList &selected, const QString &hover, QColor tint)
{
    eventColor = tint;
    const QSet<QString> next(results.begin(),results.end());
    const bool changed = searching != filtering || (filtering && matches != next);
    matches = next;
    live = QSet<QString>(recalls.begin(),recalls.end());
    chosen = QSet<QString>(selected.begin(),selected.end());
    searching = filtering;
    hovered = hover;
    if (changed) placeTitles();
    update();
}
static QFont labelFont()
{
    auto font = QGuiApplication::font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    return font;
}
static QFont titleFont()
{
    auto font = QGuiApplication::font();
    font.setPixelSize(12);
    font.setWeight(QFont::Medium);
    return font;
}

void Cortex::placeTitles()
{
    labels.clear();
    if (!flat || zoom < 1.25f || titles.isEmpty()) return;
    // Titles under the floating heading or controls would collide with them.
    const QRectF canvas = frame().adjusted(4,4,-4,-4);
    const QFontMetrics metrics(titleFont());
    const int maxWidth = std::min(226, int(84*zoom));
    QList<QRectF> occupied;
    for (const auto &pin : pins) {
        const auto point = screen(pin.point);
        occupied.append(QRectF(point-QPointF(12,12),QSizeF(24,24)));
    }
    for (const auto &edge : edges) {
        const auto point = screen(pins[edge.a].point);
        const auto start = screen(pins[edge.b].point);
        const auto delta = point-start;
        const int steps = int(QLineF(start,point).length()/12);
        for (int k=1; k<steps; ++k) {
            const double t = double(k)/steps;
            const auto mid = start+delta*t+QPointF(-delta.y(),delta.x())*(.16*t*(1-t));
            if (canvas.contains(mid)) occupied.append(QRectF(mid-QPointF(4,4),QSizeF(8,8)));
        }
    }
    // Prefer the same side as we zoom. Labels never cover another dot,
    // and both painting and clicks use this exact placement.
    for (const auto &pin : pins) {
        const auto point = screen(pin.point);
        if (!canvas.contains(point) || (searching && !matches.contains(pin.id))) continue;
        const auto title = titles.value(pin.id).toString().simplified();
        if (title.isEmpty()) continue;
        const auto text = metrics.elidedText(title,Qt::ElideRight,maxWidth);
        const double w = metrics.horizontalAdvance(text)+10, h = metrics.height()+6;
        for (const auto &offset : {QPointF(-w/2,14), QPointF(-w/2,-14-h),
                                   QPointF(14,-h/2), QPointF(-14-w,-h/2)}) {
            const QRectF box(point+offset,QSizeF(w,h));
            if (!canvas.contains(box)) continue;
            if (std::any_of(occupied.cbegin(),occupied.cend(),[&](const QRectF &r) { return r.intersects(box); }))
                continue;
            labels.append({pin.id,text,box});
            occupied.append(box.adjusted(-4,-2,4,2));
            break;
        }
    }
}

QSet<QString> Cortex::neighborhood(const QString &id) const
{
    QSet<QString> nearby;
    if (id.isEmpty() || id.startsWith("group:")) return nearby;
    for (const auto &pin : pins)
        if (pin.id == id) nearby.insert(id);
    for (const auto &edge : edges) {
        if (pins[edge.a].id == id) nearby.insert(pins[edge.b].id);
        if (pins[edge.b].id == id) nearby.insert(pins[edge.a].id);
    }
    return nearby;
}

QVariantList Cortex::connections(const QString &id) const
{
    QVariantList result;
    if (!labelled || id.isEmpty()) return result;
    for (const auto &edge : edges) {
        if (pins[edge.a].id != id && pins[edge.b].id != id) continue;
        const auto &other = pins[pins[edge.a].id == id ? edge.b : edge.a];
        result << QVariantMap{{"id",other.id},{"reason",edge.reason}};
    }
    return result;
}

QPainterPath Cortex::edgePath(const brain::MapLink &edge) const
{
    const auto a = screen(pins[edge.b].point), b = screen(pins[edge.a].point), delta = b-a;
    QPainterPath path(a);
    path.quadTo((a+b)*.5+QPointF(-delta.y(),delta.x())*(flat ? .08 : .18),b);
    return path;
}

QVariantMap Cortex::edgeAt(double x, double y) const
{
    if (!labelled) return {};
    const QPointF point(x,y);
    QPainterPathStroker stroke;
    stroke.setWidth(9);
    for (auto it = edges.crbegin(); it != edges.crend(); ++it) {
        const auto &a = pins[it->a].id, &b = pins[it->b].id;
        if (searching && !matches.contains(a) && !matches.contains(b)) continue;
        const auto path = edgePath(*it);
        if (path.controlPointRect().adjusted(-5,-5,5,5).contains(point) && stroke.createStroke(path).contains(point))
            return {{"a",a},{"b",b},{"reason",it->reason}};
    }
    return {};
}

QPointF Cortex::tooltipPosition(const QString &id, qreal w, qreal h) const
{
    const auto anchor = position(id);
    const auto nearby = neighborhood(id);
    // Keep tips clear of the floating heading and controls.
    const QRectF canvas = frame().adjusted(5,5,-5,-5);
    for (double gap : {18.,52.,86.}) {
        for (const auto &offset : {QPointF(-w/2,-h-gap),QPointF(-w/2,gap),
                                   QPointF(gap,-h/2),QPointF(-gap-w,-h/2)}) {
            const QRectF box(anchor+offset,QSizeF(w,h));
            if (!canvas.contains(box)) continue;
            const auto expanded = box.adjusted(-10,-10,10,10);
            if (std::none_of(nearby.cbegin(),nearby.cend(),[&](const QString &key) {
                    return expanded.contains(position(key));
                })) return box.topLeft();
        }
    }
    return {qBound(5.,anchor.x()-w/2,std::max(5.,width()-w-5)),
            anchor.y()>top+h+22 ? anchor.y()-h-18 : anchor.y()+18};
}
QRectF Cortex::labelRect(int g, QString *text) const
{
    const QFontMetrics metrics(labelFont());
    // Give the margins back to the labels when the window widens or the
    // model is zoomed out. Bound the height to keep adjacent topics clear.
    const int available = flat ? int(std::clamp(width()*.19,145.,275.)-57.)
                               : int(std::clamp((width()-scale()*164.)/2-51., 100., 310.));
    QString rest = groups[g].title.simplified();
    QStringList lines;
    while (lines.size() < 2 && metrics.horizontalAdvance(rest) > available) {
        int split = rest.lastIndexOf(' ');
        while (split > 0 && metrics.horizontalAdvance(rest.left(split)) > available)
            split = rest.lastIndexOf(' ', split - 1);
        if (split <= 0)
            break;
        lines << rest.left(split);
        rest = rest.mid(split + 1);
    }
    lines << metrics.elidedText(rest, Qt::ElideRight, available);
    int widest = 0;
    for (const auto &line : lines)
        widest = std::max(widest, metrics.horizontalAdvance(line));
    if (text) *text = lines.join('\n');
    const auto &detail = groups[g].detail;
    const double w = std::max(widest, metrics.horizontalAdvance(detail)) + 21;
    const double h = 32 + (lines.size()-1)*metrics.lineSpacing() + (detail.isEmpty() ? 0 : 17);
    const int rows = (groups.size()+1)/2;
    const double y = rows == 1 ? .20 : .138 + .72 * (g/2) / (rows-1);
    return {g%2 ? width()-w-20 : 20, top+y*frame().height()-h/2,w,h};
}
QPointF Cortex::position(const QString &id) const
{
    for (const auto &pin : pins)
        if (pin.id==id) return screen(pin.point);
    return {-1,-1};
}
QString Cortex::hit(double x,double y) const
{
    double radius = 11;
    QString best;
    for (const auto &pin : pins) {
        double d=QLineF(screen(pin.point),QPointF(x,y)).length();
        if (d<radius && (!searching || matches.contains(pin.id))) { radius=d; best=pin.id; }
    }
    if (best.isEmpty() && labelled && zoom<=1.08 && (!flat || pan.isNull()))
        for (int i=0;i<groups.size();++i)
            if (labelRect(i).contains(x,y)) return "group:" + groups[i].title;
    if (best.isEmpty() && flat && zoom>=1.25)
        for (const auto &label : titleLabels())
            if (label.box.contains(x,y)) return label.id;
    return best;
}
void Cortex::paint(QPainter *p)
{
    if (width()<1 || height()<1) return;
    if (!flat && (surface.isNull() || cachedYaw!=yaw || cachedPitch!=pitch)) {
        surface = render(Camera(yaw,pitch),1024,darkMode);
        cachedYaw=yaw;
        cachedPitch=pitch;
    }
    p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QColor keyline(darkMode ? "#091629" : "#ffffff");
    const QColor ground(darkMode ? "#0b1728" : "#eef6ff");
    const QColor labelInk(darkMode ? "#eef5ff" : "#183857");
    const auto side = scale()*200.;
    if (!flat) p->drawImage(QRectF(frame().center()-QPointF(side,side)/2,QSizeF(side,side)),surface);
    QList<int> children(flat ? pins.size() : 0,0);
    const auto nearby = edgeStart.isEmpty() ? neighborhood(hovered) : QSet<QString>{edgeStart,edgeEnd};
    const bool inspecting = !nearby.isEmpty();
    for (int e = 0; e < edges.size(); ++e) {
        const auto &edge = edges[e];
        if (flat) { ++children[edge.a]; ++children[edge.b]; }
        const auto &pin = pins[edge.a], &prev = pins[edge.b];
        const auto path = edgePath(edge);
        const bool distant = project(pin.point).z()<0 || project(prev.point).z()<0;
        const bool incident = edgeStart.isEmpty() ? pin.id==hovered || prev.id==hovered
                                                  : pin.id==edgeStart && prev.id==edgeEnd;
        const bool emphasize = incident || live.contains(pin.id) || live.contains(prev.id);
        const float appear = std::min({appearance(freshEdges, e), appearance(freshPins, edge.a), appearance(freshPins, edge.b)});
        p->setOpacity(appear * (emphasize ? .95 : inspecting ? .09 : searching ? .14 : distant ? .21 : .73));
        p->setPen(QPen(keyline,2.6));
        p->drawPath(path);
        p->setPen(QPen(groups[pin.group].color, inspecting && incident ? 2.6 : 1.25));
        p->drawPath(path);
    }
    QSet<int> anchors;
    if (labelled && zoom<=1.08 && (!flat || pan.isNull())) {
        p->setFont(labelFont());
        for (int i=0;i<groups.size();++i) {
            const auto &g=groups[i];
            QString label;
            const auto box=labelRect(i, &label);
            const auto start=QPointF(i%2 ? box.left()-6 : box.right()+6,box.center().y());
            // A topic can span multiple semantic neighborhoods. Lead to a
            // nearby example on this side instead of drawing across the map.
            int anchor=-1;
            double shortest=1e9;
            for (int j=0; j<pins.size(); ++j) {
                const auto &pin = pins.at(j);
                if (pin.group!=i) continue;
                const double score = QLineF(start,screen(pin.point)).length()
                    + (project(pin.point).z()<0 ? .15*width() : 0)
                    + (searching && !matches.contains(pin.id) ? width() : 0);
                if (score < shortest) { shortest=score; anchor=j; }
            }
            if (anchor<0) continue;
            anchors.insert(anchor);
            const auto end=screen(pins[anchor].point);
            p->setOpacity(inspecting ? .16 : .84);
            p->setBrush(Qt::NoBrush);
            QPainterPath path(start);
            path.lineTo((start.x()+end.x())*.5,start.y());
            path.lineTo(end);
            p->setPen(QPen(keyline,2.7));
            p->drawPath(path);
            p->setPen(QPen(g.color,1.15));
            p->drawPath(path);
            p->setOpacity(1);
            p->setBrush(ground);
            p->setPen(Qt::NoPen);
            p->drawRoundedRect(box.adjusted(-6,1,5,-1),7,7);
            p->setBrush(g.color);
            p->drawEllipse(QPointF(box.left()+5,box.center().y()),4.3,4.3);
            p->setPen(labelInk);
            p->drawText(box.adjusted(16,0,0,g.detail.isEmpty() ? 0 : -17),Qt::AlignVCenter|Qt::AlignLeft,label);
            if (!g.detail.isEmpty()) {
                p->setFont(titleFont());
                p->setPen(QColor(darkMode ? "#adc3dc" : "#506884"));
                p->drawText(box.adjusted(16,box.height()-24,0,-7),Qt::AlignVCenter|Qt::AlignLeft,g.detail);
                p->setFont(labelFont());
            }
        }
    }
    for (int pass=0;pass<2;++pass) {
        for (int i=0;i<pins.size();++i) {
            const auto &n=pins[i];
            const auto &group=groups[n.group];
            const bool focus=hovered==n.id || hovered=="group:"+group.title || chosen.contains(n.id) || live.contains(n.id) ||
                             (!inspecting && searching && matches.contains(n.id));
            if (focus!=bool(pass)) continue;
            auto center=screen(n.point);
            const auto color=live.contains(n.id) ? eventColor : group.color;
            p->setOpacity(appearance(freshPins, i) *
                          (focus || nearby.contains(n.id) ? 1 : inspecting ? .17 : searching ? .16 : project(n.point).z()<0 ? .32 : 1));
            const double normal = flat ? std::clamp(6.-pins.size()*.008, 3., 5.5) + std::min(3,children[i]) : 3.8;
            const bool collection = collections.contains(n.id);
            const double r = collection ? 8. : focus ? std::max(6.4,normal) : anchors.contains(i) ? std::max(6.,normal) : normal;
            if (live.contains(n.id)) {
                QColor halo = color;
                halo.setAlpha(48);
                p->setBrush(halo);
                p->setPen(QPen(color,1.5));
                p->drawEllipse(center,r+10,r+10);
            }
            if (focus) {
                p->setBrush(darkMode ? QColor(9,22,41,200) : QColor(255,255,255,150));
                p->setPen(QPen(color,2));
                p->drawEllipse(center,r+5,r+5);
            }
            p->setPen(QPen(keyline,focus || anchors.contains(i) ? 2.2 : 1.4));
            p->setBrush(color);
            p->drawEllipse(center,r,r);
            if (collection) {
                p->setPen(Qt::NoPen);
                p->setBrush(keyline);
                for (const auto &offset : {QPointF(0,-2.6), QPointF(-2.6,2), QPointF(2.6,2)})
                    p->drawEllipse(center + offset, 1.65, 1.65);
            }
        }
    }
    if (flat && zoom>=1.25) {
        p->setFont(titleFont());
        for (const auto &label : titleLabels()) {
            const bool dim = inspecting && !nearby.contains(label.id) && !live.contains(label.id) && !chosen.contains(label.id);
            p->setOpacity(dim ? .24 : 1);
            p->setPen(Qt::NoPen);
            p->setBrush(ground);
            p->drawRoundedRect(label.box,4,4);
            p->setPen(labelInk);
            p->drawText(label.box,Qt::AlignCenter,label.text);
        }
    }
    p->setOpacity(1);
}

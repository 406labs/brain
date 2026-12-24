#pragma once
#include "atlaslayout.h"
#include <brain/maplinks.h>
#include <QThreadPool>
#include <algorithm>
#include <QImage>
#include <QQuickPaintedItem>
#include <QSet>
#include <QVariantAnimation>
#include <QVector3D>

// The shaded cortex as the 3D map draws it. everyFace also rasterizes the
// triangles facing away, which the map skips; tests compare the two.
QImage cortexImage(float yaw, float pitch, int size, bool dark, bool everyFace = false);

// Native 3D surface with a cached software depth pass. Works with Qt Quick's
// software backend as well as Metal, without a Qt Quick 3D dependency.
class Cortex : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)
    Q_PROPERTY(int semanticCount READ semanticCount NOTIFY layoutChanged)
    Q_PROPERTY(int connectionCount READ connectionCount NOTIFY layoutChanged)
    Q_PROPERTY(int pinCount READ pinCount NOTIFY layoutChanged)
    // Bands covered by the floating heading and controls. The map still
    // paints under them, but fits and centres itself in the area between.
    Q_PROPERTY(qreal topInset READ topInset WRITE setTopInset NOTIFY insetsChanged)
    Q_PROPERTY(qreal bottomInset READ bottomInset WRITE setBottomInset NOTIFY insetsChanged)
    // Covered by the topics panel when it is open.
    Q_PROPERTY(qreal leftInset READ leftInset WRITE setLeftInset NOTIFY insetsChanged)
    // Off for the floating map, which shows dots only: no connection reasons or edge hover.
    Q_PROPERTY(bool topicLabels READ topicLabels WRITE setTopicLabels NOTIFY topicLabelsChanged)
    // Place notes by meaning when the model allows it, or keep them grouped by topic.
    // Takes effect on the next populate.
    Q_PROPERTY(bool meaning READ meaning WRITE setMeaning NOTIFY meaningChanged)
    int generation = 0, placed = 0;
    QThreadPool layoutWorker;
    struct Group {
        QString title;
        QColor color;
    };
    QVariantList previous;
    // pins is what is drawn. While a new layout glides in, goal holds where
    // each pin is going and origins where it started.
    QList<MapPin> pins, goal;
    QList<QVector3D> origins;
    // Pins and connections new to this layout fade in as the others glide.
    QList<bool> freshPins, freshEdges;
    float glided = 1;
    QVariantAnimation *glide = nullptr;
    void moveTo(QList<MapPin> next, bool smooth);
    // The current connections, renumbered for next. Those to notes it lacks are dropped.
    QList<brain::MapLink> carriedEdges(const QList<MapPin> &next) const;
    bool byMeaning = true;
    // The drawn layout came from the worker, and which kind it was.
    bool arranged = false, arrangedByMeaning = true;
    // The worker has places on the way for the current notes.
    bool pending = false;
    void step(float progress);
    float appearance(const QList<bool> &fresh, int i) const { return i < fresh.size() && fresh[i] ? glided : 1; }
    QList<brain::MapLink> edges;
    QPainterPath edgePath(const brain::MapLink &edge) const;
    QList<Group> groups;
    QVariantMap titles;
    QSet<QString> matches, live, chosen;
    QSet<QString> collections;
    QColor eventColor;
    QString hovered, edgeStart, edgeEnd;
    bool searching = false, flat = false;
    QPointF pan;
    float yaw = 0, pitch = 0, zoom = 1;
    bool darkMode = false;
    bool labelled = true;
    qreal top = 0, bottom = 0, left = 0;
    QRectF frame() const { return {left, top, std::max(1., width() - left), std::max(1., height() - top - bottom)}; }
    void setInset(qreal &inset, qreal value) {
        if (inset == value) return;
        inset = value;
        placeTitles();
        update();
        emit insetsChanged();
    }
    QImage surface;
    float cachedYaw = -1, cachedPitch = -1;
    QVector3D project(QVector3D p) const;
    QPointF screen(QVector3D p) const;
    float scale() const;
public:
    using QQuickPaintedItem::QQuickPaintedItem;
    ~Cortex() override;
    bool dark() const { return darkMode; }
    void setDark(bool value) {
        if (darkMode == value) return;
        darkMode = value;
        surface = {};
        update();
        emit darkChanged();
    }
    bool meaning() const { return byMeaning; }
    void setMeaning(bool value) {
        if (byMeaning == value) return;
        byMeaning = value;
        emit meaningChanged();
    }
    bool topicLabels() const { return labelled; }
    void setTopicLabels(bool value) {
        if (labelled == value) return;
        labelled = value;
        update();
        emit topicLabelsChanged();
    }
    qreal topInset() const { return top; }
    qreal bottomInset() const { return bottom; }
    void setTopInset(qreal value) { setInset(top, value); }
    void setBottomInset(qreal value) { setInset(bottom, value); }
    qreal leftInset() const { return left; }
    void setLeftInset(qreal value) { setInset(left, value); }
    int semanticCount() const { return placed; }
    int connectionCount() const { return edges.size(); }
    bool moving() const { return glided < 1; }
    // Final places are still on the way or gliding in.
    bool settling() const { return pending || moving(); }
    int pinCount() const { return pins.size(); }
    QVector3D location(const QString &id) const;
    struct TitleLabel {
        QString id, text;
        QRectF box;
    };
    const QList<TitleLabel> &titleLabels() const { return labels; }
    QSet<QString> neighborhood(const QString &id) const;
    Q_INVOKABLE void highlightEdge(const QString &a, const QString &b) {
        if (a == edgeStart && b == edgeEnd) return;
        edgeStart = a;
        edgeEnd = b;
        update();
    }
    Q_INVOKABLE QVariantList connections(const QString &id) const;
    Q_INVOKABLE QVariantMap edgeAt(double x, double y) const;
    Q_INVOKABLE QPointF tooltipPosition(const QString &id, qreal w, qreal h) const;
    Q_INVOKABLE QPointF facing(const QString &id) const;
    Q_INVOKABLE bool behind(const QString &id) const;
    void paint(QPainter *p) override;
    Q_INVOKABLE void orient(double horizontal, double vertical, double magnification);
    Q_INVOKABLE void translateMap(QPointF offset, double magnification);
    Q_INVOKABLE void populate(const QVariantList &clusters, const QString &model, bool planar = false,
                              const QVariantMap &names = {}, const QVariantMap &links = {});
    Q_INVOKABLE void illuminate(const QStringList &results, bool filtering, const QStringList &recalls,
                                const QStringList &selected, const QString &hover, QColor tint = QColor("#e55512"));
    Q_INVOKABLE QString hit(double x, double y) const;
    Q_INVOKABLE QPointF position(const QString &id) const;
    Q_INVOKABLE void markCollections(const QStringList &ids) {
        collections = QSet<QString>(ids.cbegin(), ids.cend());
        update();
    }
signals:
    void darkChanged();
    void insetsChanged();
    void topicLabelsChanged();
    void meaningChanged();
    void layoutChanged();
private:
    QList<TitleLabel> labels;
    void placeTitles();
    void geometryChange(const QRectF &now, const QRectF &before) override;
};

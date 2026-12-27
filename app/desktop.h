#pragma once
#include <QList>
#include <QRect>
#include <algorithm>
#include <functional>
#include <optional>
#include <QString>
#include <QStringList>

class QWindow;
#ifdef __OBJC__
@class NSView;
#endif

namespace desktop {

inline const QStringList &corners()
{
    static const QStringList names{"top-left", "top-right", "bottom-left", "bottom-right"};
    return names;
}

// The screen corner closest to the window's centre.
inline QString nearestCorner(const QRect &window, const QRect &available)
{
    const auto centre = window.center();
    const bool right = centre.x() > available.center().x();
    const bool bottom = centre.y() > available.center().y();
    return QString(bottom ? "bottom-" : "top-") + (right ? "right" : "left");
}

inline QPoint cornerPosition(QString corner, const QSize &size, const QRect &available, int margin = 16)
{
    if (!corners().contains(corner))
        corner = "top-right";
    const int x = corner.endsWith("right") ? available.right() + 1 - margin - size.width() : available.left() + margin;
    const int y = corner.startsWith("bottom") ? available.bottom() + 1 - margin - size.height() : available.top() + margin;
    return {x, y};
}

// The middle of the screen, no larger than fits below a title bar.
inline QRect centred(const QSize &size, const QRect &available, int titleBar = 32)
{
    const auto room = available.adjusted(0, titleBar, 0, 0);
    const auto fits = size.boundedTo(room.size());
    return {room.topLeft() + QPoint((room.width() - fits.width()) / 2, (room.height() - fits.height()) / 2), fits};
}

// Where a window opens: the place it was left, even partly off screen, as long as its title bar can
// still be dragged there. Otherwise, as when that screen is gone, the middle of the launch screen.
inline QRect reopened(const QSize &size, const std::optional<QPoint> &position, const QList<QRect> &screens,
                      const QRect &launch, int titleBar = 32, int grab = 48)
{
    if (!position)
        return centred(size, launch, titleBar);
    const QRect bar(*position - QPoint(0, titleBar), QSize(size.width(), titleBar));
    std::optional<QRect> fitted;
    for (const auto &screen : screens) {
        const auto shared = bar.intersected(screen);
        if (shared.width() < qMin(grab, bar.width()) || shared.height() * 2 < titleBar)
            continue;
        const auto room = screen.adjusted(0, titleBar, 0, 0);
        const auto fits = size.boundedTo(room.size());
        if (fits == size)
            return {*position, size};
        if (!fitted)
            fitted = QRect(QPoint(qBound(room.left(), position->x(), room.right() + 1 - fits.width()),
                                  qBound(room.top(), position->y(), room.bottom() + 1 - fits.height())), fits);
    }
    return fitted ? *fitted : centred(size, launch, titleBar);
}

// Where a window may sit: anywhere, even mostly off screen, as long as a
// grab-sized piece stays on some screen so it can be dragged back.
inline QPoint keepReachable(const QRect &window, const QList<QRect> &screens, int grab = 48)
{
    if (screens.isEmpty())
        return window.topLeft();
    const int w = qMin(grab, window.width()), h = qMin(grab, window.height());
    for (const auto &screen : screens) {
        const auto shared = window.intersected(screen);
        if (shared.width() >= w && shared.height() >= h)
            return window.topLeft();
    }
    const auto centre = window.center();
    auto distance = [&](const QRect &screen) {
        const int dx = qMax(qMax(screen.left() - centre.x(), 0), centre.x() - screen.right());
        const int dy = qMax(qMax(screen.top() - centre.y(), 0), centre.y() - screen.bottom());
        return qint64(dx) * dx + qint64(dy) * dy;
    };
    const auto nearest = *std::min_element(screens.begin(), screens.end(),
                                           [&](const QRect &a, const QRect &b) { return distance(a) < distance(b); });
    return {qBound(nearest.left() + w - window.width(), window.x(), nearest.right() + 1 - w),
            qBound(nearest.top() + h - window.height(), window.y(), nearest.bottom() + 1 - h)};
}

#ifdef Q_OS_MACOS
// Return the window to position on screen. On macOS this is a nonactivating
// panel that floats over other apps on the Space where it opened.
QWindow *floatAboveApps(QWindow *window);
// The panel's NSWindowCollectionBehavior flags.
unsigned long floatingPanelBehavior();
#ifdef __OBJC__
// The panel's content view. It tells window when the pointer enters or leaves.
NSView *floatingPanelView(QWindow *window);
#endif
// The height of a window's title bar, known before there is a window.
int titleBarHeight();
// Brain shows no Dock icon while the floating map is its only window.
void showInDock(bool shown);
// Calls reopen when Brain is opened again while it runs: from Finder, Spotlight or the Dock.
void receiveReopen(std::function<void()> reopen);
#else
inline QWindow *floatAboveApps(QWindow *window) { return window; }
inline int titleBarHeight() { return 32; }
inline void showInDock(bool) {}
inline void receiveReopen(std::function<void()>) {}
#endif

}

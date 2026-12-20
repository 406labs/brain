#pragma once
#include <QRect>
#include <QString>
#include <QStringList>

class QWindow;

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

#ifdef Q_OS_MACOS
// Keep a panel on every Space and over full-screen apps, and visible while
// Brain is in the background, like picture in picture.
void floatEverywhere(QWindow *window);
// Brain shows no Dock icon while the floating map is its only window.
void showInDock(bool shown);
#else
inline void floatEverywhere(QWindow *) {}
inline void showInDock(bool) {}
#endif

}

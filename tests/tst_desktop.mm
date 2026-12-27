#import <AppKit/AppKit.h>
#include "desktop.h"
#include <QEnterEvent>
#include <QTest>
#include <QWindow>

namespace {
class PointerWindow : public QWindow
{
public:
    QList<QEvent::Type> seen;
    QPointF entered;

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Enter)
            entered = static_cast<QEnterEvent *>(event)->position();
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
            seen << event->type();
        return QWindow::event(event);
    }
};

NSEvent *crossing(NSEventType type, NSPoint point)
{
    return [NSEvent enterExitEventWithType:type location:point modifierFlags:0 timestamp:0 windowNumber:0
                                   context:nil eventNumber:0 trackingNumber:0 userData:nullptr];
}
}

class DesktopTest : public QObject
{
    Q_OBJECT
private slots:
    // Read before Brain has a window, to know how much of the screen one can fill.
    void titleBar()
    {
        // Never ordered in, so nothing appears on screen.
        auto window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 900, 600)
                                                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                    backing:NSBackingStoreBuffered defer:YES];
        window.releasedWhenClosed = NO;
        QCOMPARE(desktop::titleBarHeight(), int(window.frame.size.height - window.contentView.frame.size.height));
        QVERIFY(desktop::titleBarHeight() > 10 && desktop::titleBarHeight() < 80);
    }
    // The floating map never activates Brain, so it has to hear about the pointer
    // while another app is active. Qt alone doesn't pass that on.
    void pointerWhileInactive()
    {
        QVERIFY(!NSApp.active);
        PointerWindow window;
        window.resize(240, 240);
        // Never ordered in, so nothing appears on screen.
        auto panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 240, 240)
                                               styleMask:NSWindowStyleMaskNonactivatingPanel
                                                 backing:NSBackingStoreBuffered defer:YES];
        panel.releasedWhenClosed = NO;
        auto view = desktop::floatingPanelView(&window);
        panel.contentView = view;

        const auto wanted = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect;
        bool tracked = false;
        for (NSTrackingArea *area in view.trackingAreas)
            tracked |= area.owner == view && (area.options & wanted) == wanted;
        QVERIFY(tracked);

        [view mouseEntered:crossing(NSEventTypeMouseEntered, NSMakePoint(30, 200))];
        QCOMPARE(window.seen, QList<QEvent::Type>{QEvent::Enter});
        QCOMPARE(window.entered, QPointF(30, 40));
        [view mouseExited:crossing(NSEventTypeMouseExited, NSMakePoint(-5, 200))];
        QCOMPARE(window.seen, (QList<QEvent::Type>{QEvent::Enter, QEvent::Leave}));
    }
};

QTEST_MAIN(DesktopTest)
#include "tst_desktop.moc"

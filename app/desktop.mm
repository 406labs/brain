#include "desktop.h"
#include <QEnterEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QWindow>
#import <AppKit/AppKit.h>

// Match Qt's top-left origin for pointer coordinates in the embedded view.
// Qt drops enter and leave while another app is active, which is nearly always
// for a panel that never activates Brain, so this view reports them itself.
@interface BrainPanelView : NSView
- (instancetype)initWithFrame:(NSRect)frame window:(QWindow *)window;
@end
@implementation BrainPanelView {
    QPointer<QWindow> _window;
}
- (instancetype)initWithFrame:(NSRect)frame window:(QWindow *)window
{
    if ((self = [super initWithFrame:frame])) {
        _window = window;
        const auto options = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect;
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:options owner:self userInfo:nil]];
    }
    return self;
}
- (BOOL)isFlipped { return YES; }
- (void)mouseEntered:(NSEvent *)event
{
    if (!_window)
        return;
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    const QPointF local(point.x, point.y);
    QEnterEvent enter(local, local, _window->mapToGlobal(local));
    QCoreApplication::sendEvent(_window, &enter);
}
- (void)mouseExited:(NSEvent *)event
{
    Q_UNUSED(event);
    if (!_window)
        return;
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(_window, &leave);
}
@end

@interface BrainReopenHandler : NSObject
- (instancetype)initWithReopen:(std::function<void()>)reopen;
- (void)install;
@end
@implementation BrainReopenHandler {
    std::function<void()> _reopen;
}
- (instancetype)initWithReopen:(std::function<void()>)reopen
{
    if ((self = [super init]))
        _reopen = std::move(reopen);
    return self;
}
- (void)install
{
    [[NSAppleEventManager sharedAppleEventManager] setEventHandler:self
                                                       andSelector:@selector(handle:reply:)
                                                     forEventClass:kCoreEventClass
                                                        andEventID:kAEReopenApplication];
}
- (void)handle:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply
{
    Q_UNUSED(event);
    Q_UNUSED(reply);
    _reopen();
}
@end

namespace desktop {

static bool native()
{
    // Offscreen test runs have no NSApplication windows to change.
    return QGuiApplication::platformName() == QLatin1String("cocoa") && NSApp;
}

unsigned long floatingPanelBehavior()
{
    // Floating-level panels follow the user across Spaces unless managed explicitly.
    return NSWindowCollectionBehaviorManaged | NSWindowCollectionBehaviorIgnoresCycle;
}

NSView *floatingPanelView(QWindow *window)
{
    return [[BrainPanelView alloc] initWithFrame:NSMakeRect(0, 0, window->width(), window->height()) window:window];
}

QWindow *floatAboveApps(QWindow *window)
{
    if (!window || !native())
        return window;
    // AppKit needs this style at construction. Adding it to Qt's existing
    // tool panel still brings the main window forward on mouse-up.
    const QRect geometry = window->geometry();
    auto panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, geometry.width(), geometry.height())
                                           styleMask:NSWindowStyleMaskNonactivatingPanel
                                             backing:NSBackingStoreBuffered defer:NO];
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
    panel.hasShadow = NO;
    panel.becomesKeyOnlyIfNeeded = YES;
    panel.title = window->title().toNSString();
    panel.releasedWhenClosed = NO;
    panel.contentView = floatingPanelView(window);
    panel.hidesOnDeactivate = NO;
    panel.level = NSFloatingWindowLevel;
    panel.collectionBehavior = floatingPanelBehavior();
    auto host = QWindow::fromWinId(reinterpret_cast<WId>((__bridge void *)panel.contentView));
    if (!host)
        return window;

    // Qt Quick owns the content. Move the containing panel in screen coordinates.
    window->setParent(host);
    window->setPosition(0, 0);
    QObject::connect(window, &QWindow::widthChanged, host, &QWindow::setWidth);
    QObject::connect(window, &QWindow::heightChanged, host, &QWindow::setHeight);
    panel.alphaValue = window->opacity();
    QObject::connect(window, &QWindow::opacityChanged, window, [panel](qreal opacity) { panel.alphaValue = opacity; });
    QObject::connect(window, &QObject::destroyed, [host, panel] {
        [panel close];
        host->deleteLater();
    });
    host->setVisible(true);
    host->setGeometry(geometry);
    [panel orderFront:nil];
    return host;
}

int titleBarHeight()
{
    const auto style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                       NSWindowStyleMaskResizable;
    return qRound([NSWindow frameRectForContentRect:NSMakeRect(0, 0, 400, 400) styleMask:style].size.height) - 400;
}

void showInDock(bool shown)
{
    if (!native())
        return;
    const auto policy = shown ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory;
    if (NSApp.activationPolicy == policy)
        return;
    [NSApp setActivationPolicy:policy];
    // Returning to the Dock happens when the main window reopens, which should take focus.
    if (shown)
        [NSApp activateIgnoringOtherApps:YES];
}

void receiveReopen(std::function<void()> reopen)
{
    // The event manager doesn't retain its handlers.
    static BrainReopenHandler *handler;
    static id observer;
    handler = [[BrainReopenHandler alloc] initWithReopen:std::move(reopen)];
    [handler install];
    // AppKit installs its own reopen handler while launching, which only
    // reshows windows that are minimized, never one that is hidden.
    if (!observer) {
        observer = [[NSNotificationCenter defaultCenter] addObserverForName:NSApplicationDidFinishLaunchingNotification
                                                                     object:nil
                                                                      queue:nil
                                                                 usingBlock:^(NSNotification *) { [handler install]; }];
    }
}

}

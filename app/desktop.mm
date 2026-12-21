#include "desktop.h"
#include <QGuiApplication>
#include <QWindow>
#import <AppKit/AppKit.h>

// Match Qt's top-left origin for pointer coordinates in the embedded view.
@interface BrainPanelView : NSView
@end
@implementation BrainPanelView
- (BOOL)isFlipped { return YES; }
@end

namespace desktop {

static bool native()
{
    // Offscreen test runs have no NSApplication windows to change.
    return QGuiApplication::platformName() == QLatin1String("cocoa") && NSApp;
}

QWindow *floatEverywhere(QWindow *window)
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
    panel.contentView = [[BrainPanelView alloc] initWithFrame:panel.contentView.bounds];
    panel.hidesOnDeactivate = NO;
    panel.level = NSFloatingWindowLevel;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                               NSWindowCollectionBehaviorFullScreenAuxiliary |
                               NSWindowCollectionBehaviorIgnoresCycle;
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

}

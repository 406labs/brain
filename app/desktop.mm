#include "desktop.h"
#include <QGuiApplication>
#include <QWindow>
#import <AppKit/AppKit.h>

namespace desktop {

static bool native()
{
    // Offscreen test runs have no NSApplication windows to change.
    return QGuiApplication::platformName() == QLatin1String("cocoa") && NSApp;
}

void floatEverywhere(QWindow *window)
{
    if (!window || !native())
        return;
    NSView *view = (__bridge NSView *)reinterpret_cast<void *>(window->winId());
    NSWindow *panel = view.window;
    if (!panel)
        return;
    // Qt hides tool windows when their app deactivates. This one should stay.
    panel.hidesOnDeactivate = NO;
    panel.level = NSFloatingWindowLevel;
    panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                               NSWindowCollectionBehaviorFullScreenAuxiliary |
                               NSWindowCollectionBehaviorIgnoresCycle;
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

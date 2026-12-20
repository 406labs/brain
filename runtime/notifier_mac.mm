#include "notifier.h"
#include <QObject>
#include <QPointer>
#include <brain/notifications.h>
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>

using namespace brain;

@interface BrainNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
- (instancetype)initWithOwner:(QObject *)owner open:(std::function<void(QString)>)open;
@end

@implementation BrainNotificationDelegate {
    QPointer<QObject> _owner;
    std::function<void(QString)> _open;
}

- (instancetype)initWithOwner:(QObject *)owner open:(std::function<void(QString)>)open
{
    if ((self = [super init])) {
        _owner = owner;
        _open = std::move(open);
    }
    return self;
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler
{
    Q_UNUSED(center)
    // Only a click opens Activity. Dismissing leaves the suggestions as they are.
    if ([response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier]) {
        id value = response.notification.request.content.userInfo[@"proposal"];
        const QString proposal = [value isKindOfClass:[NSString class]] ? QString::fromNSString(value) : QString();
        if (QObject *owner = _owner.data()) {
            auto open = _open;
            QMetaObject::invokeMethod(owner, [open, proposal] { open(proposal); }, Qt::QueuedConnection);
        }
    }
    completionHandler();
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler
{
    Q_UNUSED(center)
    Q_UNUSED(notification)
    completionHandler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
}
@end

namespace
{
// A background job must not hang on the notification service.
bool wait(dispatch_semaphore_t done)
{
    return dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0;
}

BrainNotificationDelegate *clickDelegate = nil;
} // namespace

namespace brain::detail
{
// UNUserNotificationCenter accepts only the code signature of the app itself.
QString appExecutable()
{
    @autoreleasepool {
        NSBundle *bundle = NSBundle.mainBundle;
        if (!bundle.bundleIdentifier.length || ![bundle.bundlePath.pathExtension isEqualToString:@"app"])
            return {};
        // executablePath names whichever bundled tool is running, not the app.
        NSString *name = [bundle objectForInfoDictionaryKey:@"CFBundleExecutable"];
        if (![name isKindOfClass:[NSString class]] || !name.length)
            return {};
        return QString::fromNSString([bundle.bundlePath stringByAppendingPathComponent:
                                                         [@"Contents/MacOS" stringByAppendingPathComponent:name]]);
    }
}

void postNotifications(const QList<Announcement> &items)
{
    @autoreleasepool {
        UNUserNotificationCenter *center = UNUserNotificationCenter.currentNotificationCenter;
        __block UNAuthorizationStatus status = UNAuthorizationStatusNotDetermined;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            status = settings.authorizationStatus;
            dispatch_semaphore_signal(done);
        }];
        if (!wait(done) || status == UNAuthorizationStatusDenied)
            return;
        if (status == UNAuthorizationStatusNotDetermined) {
            // A background job can't answer a prompt. Deliver quietly until the window asks.
            __block BOOL granted = NO;
            [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionProvisional
                                  completionHandler:^(BOOL ok, NSError *) {
                                      granted = ok;
                                      dispatch_semaphore_signal(done);
                                  }];
            if (!wait(done) || !granted)
                return;
        }
        for (const auto &a : items) {
            UNMutableNotificationContent *content = [UNMutableNotificationContent new];
            content.title = a.title.toNSString();
            content.body = a.body.toNSString();
            content.threadIdentifier = @"suggestions";
            content.userInfo = @{@"proposal" : a.proposalIds.value(0).toNSString(), @"group" : a.key.toNSString()};
            NSString *identifier = (QStringLiteral("suggestions.") + a.key).toNSString();
            UNNotificationRequest *request = [UNNotificationRequest requestWithIdentifier:identifier
                                                                                  content:content
                                                                                  trigger:nil];
            [center addNotificationRequest:request
                     withCompletionHandler:^(NSError *) {
                         dispatch_semaphore_signal(done);
                     }];
            if (!wait(done))
                return;
        }
    }
}

void listenForClicks(QObject *owner, std::function<void(QString)> open)
{
    @autoreleasepool {
        // The center holds its delegate weakly.
        clickDelegate = [[BrainNotificationDelegate alloc] initWithOwner:owner open:std::move(open)];
        UNUserNotificationCenter.currentNotificationCenter.delegate = clickDelegate;
    }
}

void requestPermission()
{
    @autoreleasepool {
        [UNUserNotificationCenter.currentNotificationCenter
            requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                          completionHandler:^(BOOL, NSError *){
                          }];
    }
}
} // namespace brain::detail

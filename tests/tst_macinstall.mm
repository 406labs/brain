#import <AppKit/AppKit.h>
#include "macinstall.h"
#include "testsupport.h"
#include <QDir>
#include <QFile>

namespace {
QString source;
QString refreshed;
bool recordRefresh(const QString &path)
{
    refreshed = path;
    return QFileInfo::exists(path + "/Contents/Resources/Brain.icns");
}
}

class MacInstallTest : public QObject
{
    Q_OBJECT
private slots:
    void rejectPlaceholder()
    {
        auto path = (source + "/Contents/Resources/Brain.icns").toNSString();
        auto icon = [[NSImage alloc] initWithContentsOfFile:path];
        auto rendered = [NSImage imageWithSize:NSMakeSize(128, 128) flipped:NO drawingHandler:^BOOL(NSRect rect) {
            [icon drawInRect:NSInsetRect(rect, 1, 1)];
            return YES;
        }];
        auto placeholder = [NSImage imageWithSize:NSMakeSize(128, 128) flipped:NO drawingHandler:^BOOL(NSRect rect) {
            [NSColor.lightGrayColor setFill];
            [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(rect, 12, 12) xRadius:18 yRadius:18] fill];
            return YES;
        }];
        QVERIFY(macinstall::matches(icon, rendered));
        QVERIFY(!macinstall::matches(icon, placeholder));
        QVERIFY(!macinstall::matches(icon, nil));
    }

    void installAndReplace()
    {
        TestEnv env;
        const auto target = env.root() + "/Test Apps/Brain.app";
        // Never register a test copy in the user's Launch Services database.
        QVERIFY(macinstall::install(source, target, recordRefresh));
        QCOMPARE(refreshed, target);
        QFile old(target + "/obsolete");
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.close();
        refreshed.clear();
        QVERIFY(macinstall::install(source, target, recordRefresh));
        QCOMPARE(refreshed, target);
        QVERIFY(!old.exists());
        QVERIFY(!macinstall::install(source, target, [](const QString &) { return false; }));
        QVERIFY(QFileInfo::exists(target + "/Contents/MacOS/Brain"));
        QCOMPARE(QDir(env.root() + "/Test Apps").entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{"Brain.app"});
    }

    void protectExistingFiles()
    {
        TestEnv env;
        const auto target = env.root() + "/Brain.app";
        QVERIFY(QDir().mkpath(target));
        refreshed.clear();
        QVERIFY(!macinstall::install(source, target, recordRefresh));
        QVERIFY(refreshed.isEmpty());
        QVERIFY(QDir(target).isEmpty());
    }
};

int main(int argc, char **argv)
{
    @autoreleasepool {
        QCoreApplication app(argc, argv);
        if (argc != 2) return 2;
        source = app.arguments()[1];
        MacInstallTest test;
        return QTest::qExec(&test, 1, argv);
    }
}
#include "tst_macinstall.moc"

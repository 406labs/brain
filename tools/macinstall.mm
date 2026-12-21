#include "macinstall.h"
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#import <AppKit/AppKit.h>
#include <libproc.h>
#include <signal.h>
#include <stdio.h>

namespace macinstall {
namespace {
const QString bin = "/Contents/MacOS/";

bool run(const QString &tool, const QStringList &args)
{
    if (QProcess::execute(tool, args) == 0)
        return true;
    qWarning().noquote() << "Failed:" << tool << args.join(' ');
    return false;
}

NSDictionary *info(const QString &bundle)
{
    auto data = [NSData dataWithContentsOfFile:(bundle + "/Contents/Info.plist").toNSString()];
    if (!data) return nil;
    id plist = [NSPropertyListSerialization propertyListWithData:data options:0 format:nil error:nil];
    if (![plist isKindOfClass:NSDictionary.class] || ![plist[@"CFBundleIdentifier"] isEqual:@"local.brain.desktop"])
        return nil;
    return plist;
}

NSImage *bundleIcon(const QString &bundle)
{
    if (![info(bundle)[@"CFBundleIconFile"] isEqual:@"Brain.icns"]) return nil;
    return [[NSImage alloc] initWithContentsOfFile:(bundle + "/Contents/Resources/Brain.icns").toNSString()];
}

// Icon Services can apply a mask or change the color profile. Compare a small
// rendering instead of the encoded files, which differ even for the correct icon.
QByteArray pixels(NSImage *image)
{
    // At small sizes macOS can draw an extra tile around the icon.
    constexpr int side = 128;
    auto bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:side pixelsHigh:side
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bytesPerRow:side * 4 bitsPerPixel:32];
    if (!bitmap.bitmapData) return {};
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap];
    [image drawInRect:NSMakeRect(0, 0, side, side) fromRect:NSZeroRect operation:NSCompositingOperationCopy fraction:1];
    [NSGraphicsContext restoreGraphicsState];
    return QByteArray(reinterpret_cast<const char *>(bitmap.bitmapData), side * side * 4);
}

} // namespace

bool matches(NSImage *expected, NSImage *actual)
{
    if (!expected.isValid || !actual.isValid) return false;
    const auto a = pixels(expected), b = pixels(actual);
    if (a.isEmpty() || a.size() != b.size()) return false;
    int difference = 0;
    for (int i = 0; i < a.size(); ++i)
        difference += qAbs(int(uchar(a[i])) - int(uchar(b[i])));
    return difference < 24 * a.size();
}

namespace {
QList<pid_t> processes(const QString &executable)
{
    // Match the installed path, leaving other worktrees and development apps alone.
    QList<pid_t> result;
    QProcess process;
    process.start("/usr/bin/pgrep", {"-x", QFileInfo(executable).fileName()});
    if (!process.waitForFinished() || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() > 1 || !process.readAllStandardError().isEmpty())
        throw QString("Could not check running processes for ") + executable;
    for (auto line : process.readAllStandardOutput().split('\n')) {
        const auto pid = line.toInt();
        char path[PROC_PIDPATHINFO_MAXSIZE];
        if (pid > 0 && proc_pidpath(pid, path, sizeof(path)) > 0 && QFile::decodeName(path) == executable)
            result.append(pid);
    }
    return result;
}

void waitForExit(const QString &executable)
{
    for (int i = 0; i < 50; ++i) {
        if (processes(executable).isEmpty()) return;
        QThread::msleep(200);
    }
    throw executable + " is still running. Installation stopped.";
}

bool verify(const QString &bundle)
{
    return run("/usr/bin/codesign", {"--verify", "--deep", "--strict", bundle});
}
} // namespace

bool refreshIcon(const QString &bundle)
{
    @autoreleasepool {
        auto expected = bundleIcon(bundle);
        if (!expected.isValid) {
            qWarning() << "Missing or invalid Brain icon in" << bundle;
            return false;
        }
        const QString registrar = "/System/Library/Frameworks/CoreServices.framework/Frameworks/"
                                  "LaunchServices.framework/Support/lsregister";
        if (!run("/usr/bin/touch", {bundle}) || !run(registrar, {"-f", bundle}))
            return false;
        for (int attempt = 0; attempt < 20; ++attempt) {
            if (matches(expected, [NSWorkspace.sharedWorkspace iconForFile:bundle.toNSString()])) {
                qInfo() << "macOS returned the Brain icon.";
                return true;
            }
            QThread::msleep(250);
        }
        qWarning() << "macOS still returns a different icon. Retry the refresh-brain-icon target.";
        return false;
    }
}

bool install(const QString &source, const QString &destination, bool (*refresh)(const QString &))
{
    @autoreleasepool {
        const QFileInfo target(destination);
        if (target.isSymLink() || (target.exists() && !info(destination)) ||
            !bundleIcon(source).isValid || !QDir().mkpath(target.absolutePath())) {
            qWarning() << "Invalid Brain bundle or installation path.";
            return false;
        }
        QTemporaryDir stage(target.absolutePath() + "/.brain-install-XXXXXX");
        if (!stage.isValid()) {
            qWarning() << stage.errorString();
            return false;
        }
        const auto copy = stage.filePath("Brain.app");
        const auto sign = [](const QString &path, const QString &id) {
            return run("/usr/bin/codesign", {"--force", "--sign", "-", "--identifier", id, path});
        };
        if (!run("/usr/bin/ditto", {source, copy}) ||
            !sign(copy + bin + "brain-cli", "brain") || !sign(copy + bin + "brain-embed", "brain-embed") ||
            !sign(copy, "local.brain.desktop") || !verify(copy))
            return false;

        const auto app = destination + bin + "Brain", helper = destination + bin + "brain-embed";
        bool reopen = false;
        try {
            waitForExit(destination + bin + "brain-cli");
            const auto running = processes(app);
            for (auto pid : running)
                [[NSRunningApplication runningApplicationWithProcessIdentifier:pid] terminate];
            waitForExit(app);
            reopen = !running.isEmpty();
            for (auto pid : processes(helper)) kill(pid, SIGTERM);
            waitForExit(helper);
            waitForExit(destination + bin + "brain-cli");
        } catch (const QString &error) {
            qWarning().noquote() << error;
            if (reopen) run("/usr/bin/open", {"-g", destination});
            return false;
        }
        // Swap on the same volume so hooks always have a complete bundle.
        const bool installed = renamex_np(QFile::encodeName(copy), QFile::encodeName(destination),
                                          target.exists() ? RENAME_SWAP : RENAME_EXCL) == 0;
        if (!installed) qErrnoWarning("Could not install Brain");
        const bool ok = installed && verify(destination) && refresh(destination);
        if (reopen && !run("/usr/bin/open", {"-g", destination})) return false;
        return ok;
    }
}
} // namespace macinstall

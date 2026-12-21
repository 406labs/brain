#pragma once
#include <QString>

#ifdef __OBJC__
@class NSImage;
#endif

namespace macinstall {
#ifdef __OBJC__
bool matches(NSImage *expected, NSImage *actual);
#endif
bool refreshIcon(const QString &bundle);
bool install(const QString &source, const QString &destination, bool (*refresh)(const QString &));
}

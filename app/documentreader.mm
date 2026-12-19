#import <PDFKit/PDFKit.h>
#import <Vision/Vision.h>
#include "documentdraft.h"
#include <QThread>

namespace {
QString recognize(VNImageRequestHandler *handler)
{
    VNRecognizeTextRequest *request = [VNRecognizeTextRequest new];
    request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
    request.recognitionLanguages = @[@"en-US", @"es-ES"];
    if (![handler performRequests:@[request] error:nil])
        return {};
    QStringList lines;
    for (VNRecognizedTextObservation *item in request.results) {
        NSString *line = [item topCandidates:1].firstObject.string;
        if (line)
            lines << QString::fromNSString(line);
    }
    return lines.join('\n');
}
} // namespace

void readAppleDocument(brain::Document &file, bool pdf)
{
    @autoreleasepool {
        NSData *data = [NSData dataWithBytes:file.bytes.constData() length:file.bytes.size()];
        if (!pdf) {
            file.text = recognize([[VNImageRequestHandler alloc] initWithData:data options:@{}]);
            return;
        }
        PDFDocument *doc = [[PDFDocument alloc] initWithData:data];
        if (!doc || doc.isLocked)
            return;
        for (NSUInteger i = 0; i < doc.pageCount; ++i) {
            if (QThread::currentThread()->isInterruptionRequested())
                return;
            if (i >= 100 || file.text.size() >= 250000) {
                file.partial = true;
                break;
            }
            @autoreleasepool {
                PDFPage *page = [doc pageAtIndex:i];
                QString text = QString::fromNSString(page.string ?: @"").trimmed();
                if (text.isEmpty()) {
                    NSImage *image = [page thumbnailOfSize:NSMakeSize(1800, 1800) forBox:kPDFDisplayBoxCropBox];
                    CGImageRef pixels = [image CGImageForProposedRect:nullptr context:nil hints:nil];
                    if (pixels)
                        text = recognize([[VNImageRequestHandler alloc] initWithCGImage:pixels options:@{}]);
                }
                if (text.isEmpty())
                    file.partial = true;
                else
                    file.text += text + "\n\n";
            }
        }
    }
}

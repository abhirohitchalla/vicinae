#include "document-text-extractor.hpp"
#include <AppKit/AppKit.h>
#include <PDFKit/PDFKit.h>

namespace ai {

std::optional<std::string> extractDocumentText(const QString &path) {
  @autoreleasepool {
    NSURL *url = [NSURL fileURLWithPath:path.toNSString()];
    NSString *text = nil;

    if ([path.toNSString().pathExtension.lowercaseString isEqualToString:@"pdf"]) {
      PDFDocument *document = [[PDFDocument alloc] initWithURL:url];
      text = document.string;
    } else {
      NSAttributedString *attributed = [[NSAttributedString alloc] initWithURL:url
                                                                       options:@{}
                                                            documentAttributes:nil
                                                                         error:nil];
      text = attributed.string;
    }

    NSString *trimmed =
        [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) return std::nullopt;
    return std::string(trimmed.UTF8String);
  }
}

} // namespace ai

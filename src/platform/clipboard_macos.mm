// macOS clipboard backend using NSPasteboard. Replacing the pasteboard
// image means every application (Terminal, Word, Excel, PowerPoint, Teams,
// Slack, browsers, ...) pastes the redacted version.
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>

#include "secretsimage/clipboard.hpp"

namespace secretsimage {
namespace {

class MacClipboard final : public IClipboard {
  public:
    std::uint64_t change_sequence() override {
        @autoreleasepool {
            return static_cast<std::uint64_t>([[NSPasteboard generalPasteboard] changeCount]);
        }
    }

    Result<std::optional<Image>> read_image() override {
        @autoreleasepool {
            NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
            NSData* png = [pasteboard dataForType:NSPasteboardTypePNG];
            if (png == nil) {
                NSData *tiff = [pasteboard dataForType:NSPasteboardTypeTIFF];
                if (tiff == nil) return std::optional<Image>{};
                if (tiff.length > Image::max_encoded_bytes)
                    return failure(ErrorCode::kClipboardError, "oversized TIFF");
                NSDictionary *options = @{(NSString *)kCGImageSourceShouldCache : @NO};
                CGImageSourceRef source =
                    CGImageSourceCreateWithData((CFDataRef)tiff, (CFDictionaryRef)options);
                if (!source)
                    return failure(ErrorCode::kDecodeError, "invalid TIFF");
                const size_t frames = CGImageSourceGetCount(source);
                CFDictionaryRef properties =
                    frames == 1 ? CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr) : nullptr;
                CFRelease(source);
                if (!properties)
                    return failure(ErrorCode::kDecodeError, "expected a single TIFF image");
                NSDictionary *info = (NSDictionary *)properties;
                const long long width =
                    [info[(NSString *)kCGImagePropertyPixelWidth] longLongValue];
                const long long height =
                    [info[(NSString *)kCGImagePropertyPixelHeight] longLongValue];
                CFRelease(properties);
                if (width <= 0 || height <= 0 || width > 32768 || height > 32768 ||
                    !Image::valid_size(static_cast<int>(width), static_cast<int>(height)))
                    return failure(ErrorCode::kDecodeError, "invalid TIFF dimensions");
                NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:tiff];
                if (rep == nil)
                    return failure(ErrorCode::kDecodeError, "invalid TIFF pixels");
                png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                if (png == nil)
                    return failure(ErrorCode::kEncodeError, "could not convert clipboard TIFF");
            }
            if ([png length] > Image::max_encoded_bytes)
                return failure(ErrorCode::kClipboardError, "oversized clipboard PNG");
            auto decoded =
                Image::decode({static_cast<const std::uint8_t *>(png.bytes), png.length});
            if (!decoded) return std::unexpected(decoded.error());
            return std::optional<Image>{std::move(*decoded)};
        }
    }

    Result<void> write_image(const Image& image) override {
        auto png = image.encode(ImageFormat::kPng);
        if (!png) return std::unexpected(png.error());
        @autoreleasepool {
            NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
            [pasteboard clearContents];
            NSData* data = [NSData dataWithBytes:png->data() length:png->size()];
            if (![pasteboard setData:data forType:NSPasteboardTypePNG]) {
                return failure(ErrorCode::kClipboardError, "could not write PNG data to NSPasteboard");
            }
        }
        return {};
    }
};

std::string ns_to_std(NSString* value) {
    if (value == nil) return {};
    const char* utf8 = [value UTF8String];
    return utf8 == nullptr ? std::string{} : std::string{utf8};
}

}  // namespace

ForegroundApp query_foreground_app() noexcept {
    ForegroundApp app;
    @autoreleasepool {
        NSRunningApplication* front = [[NSWorkspace sharedWorkspace] frontmostApplication];
        if (front != nil) {
            app.process_name = ns_to_std([front localizedName]);
            if (app.process_name.empty()) app.process_name = ns_to_std([front bundleIdentifier]);
        }
        // The frontmost window title requires Accessibility permission, so it
        // is intentionally left empty rather than prompting the user.
    }
    return app;
}

Result<std::unique_ptr<IClipboard>> make_platform_clipboard() {
    return std::make_unique<MacClipboard>();
}

}  // namespace secretsimage

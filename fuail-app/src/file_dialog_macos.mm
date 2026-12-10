// File dialogs on macOS: NSOpenPanel and NSSavePanel.
#include "file_dialog.hpp"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace fuail::app {

namespace {

NSString* ns(const std::string& utf8) {
    NSString* text = [NSString stringWithUTF8String:utf8.c_str()];
    return text != nil ? text : @"";
}

} // namespace

bool can_browse() {
    return true;
}

std::optional<std::string> browse(const FileDialog& request, const std::string& start) {
    @autoreleasepool {
        NSSavePanel* panel = nil;
        if (request.kind == Browse::save_file) {
            panel = [NSSavePanel savePanel];
        } else {
            NSOpenPanel* open = [NSOpenPanel openPanel];
            open.canChooseFiles = request.kind == Browse::open_file;
            open.canChooseDirectories = request.kind == Browse::folder;
            open.allowsMultipleSelection = NO;
            panel = open;
        }
        // Open panels no longer show a title, so it is also the message.
        panel.title = ns(request.title);
        panel.message = ns(request.title);
        panel.canCreateDirectories = YES;
        if (request.kind != Browse::folder && !request.extension.empty()) {
            NSMutableArray<UTType*>* types = [NSMutableArray array];
            if (UTType* type = [UTType typeWithFilenameExtension:ns(request.extension)]) {
                [types addObject:type];
            }
            for (const std::string& more : request.more_extensions) {
                if (UTType* type = [UTType typeWithFilenameExtension:ns(more)]) {
                    [types addObject:type];
                }
            }
            if (types.count > 0) {
                panel.allowedContentTypes = types;
            }
        }
        if (!start.empty()) {
            NSString* path = ns(start).stringByStandardizingPath;
            BOOL folder = NO;
            if ([[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&folder] &&
                folder) {
                panel.directoryURL = [NSURL fileURLWithPath:path isDirectory:YES];
            } else {
                panel.directoryURL = [NSURL fileURLWithPath:path.stringByDeletingLastPathComponent
                                                isDirectory:YES];
                if (request.kind == Browse::save_file) {
                    panel.nameFieldStringValue = path.lastPathComponent;
                }
            }
        }
        if ([panel runModal] != NSModalResponseOK || panel.URL == nil) {
            return std::nullopt;
        }
        const char* chosen = panel.URL.fileSystemRepresentation;
        if (chosen == nullptr) {
            return std::nullopt;
        }
        return std::string(chosen);
    }
}

} // namespace fuail::app

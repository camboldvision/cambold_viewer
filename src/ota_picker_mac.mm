// SPDX-License-Identifier: Apache-2.0
#import <AppKit/AppKit.h>
#include <filesystem>

namespace cambold::viewer
{
std::filesystem::path chooseOtaFile(void *)
{
    @autoreleasepool
    {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.title = @"CamBold OTA";
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.allowedFileTypes = @[@"ota"];
        if ([panel runModal] != NSModalResponseOK || !panel.URL.isFileURL)
            return {};
        const char *path = panel.URL.fileSystemRepresentation;
        return path ? std::filesystem::path(path) : std::filesystem::path{};
    }
}
} // namespace cambold::viewer

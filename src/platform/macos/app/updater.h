#pragma once

#import <Foundation/Foundation.h>

namespace installer {

struct Release {
    NSString* version = @"";
    NSURL* url = nil;
    NSString* sha256 = @"";
};

struct UpdateSearch {
    bool found = false;
    Release release;
    NSString* error = @""; // Empty when the search worked, also when there is nothing newer
};

// Asks GitHub for the latest release and looks for the macOS package in it. Waits for the answer.
UpdateSearch FindUpdate(NSString* currentVersion, NSTimeInterval timeout);

// Downloads the package, checks it and replaces the installed files. Waits for all of it. progress gets the bytes so far and all of them, on another thread.
// Returns what went wrong, or nil.
NSString* InstallUpdate(const Release& release, void (^progress)(int64_t, int64_t));

} // namespace installer

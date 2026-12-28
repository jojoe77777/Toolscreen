#pragma once

#import <Foundation/Foundation.h>

#include <vector>

// Everything that changes the installation goes through install.sh, which is inside the app.
namespace installer {

struct Instance {
    NSString* folder = nil;
    NSString* name = nil;
    NSString* launcher = nil;
    bool isOn = false;
};

struct Installation {
    NSString* version = @""; // Empty when Toolscreen is not installed
    NSString* folder = @"";
    std::vector<Instance> instances;
};

struct Result {
    bool ok = false;
    NSString* output = @"";
    NSString* error = @""; // For the player
};

// These wait for the program to end.
Result RunProgram(NSString* path, NSArray<NSString*>* arguments);
Result RunInstallScript(NSArray<NSString*>* arguments);
Installation ReadInstallation();

NSString* GetAppVersion();
// Below zero when the first one is older. "1.10" is newer than "1.9".
int CompareVersions(NSString* first, NSString* second);

} // namespace installer

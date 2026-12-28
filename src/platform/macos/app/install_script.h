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
    NSString* error = @""; // Why the rest is not known
};

struct Result {
    bool ok = false;
    NSString* output = @"";
    NSString* error = @""; // For the player
};

// Two of these programs can run, one for each game that starts. Only one at a time changes the installation.
class InstallLock {
  public:
    InstallLock();
    ~InstallLock();
    InstallLock(const InstallLock&) = delete;
    InstallLock& operator=(const InstallLock&) = delete;

  private:
    int m_file = -1;
};

// These wait for the program to end. It goes on to its end when this app quits.
Result RunProgram(NSString* path, NSArray<NSString*>* arguments);
Result RunInstallScript(NSArray<NSString*>* arguments);
Installation ReadInstallation();

NSString* GetAppVersion();
NSString* ReadAppVersion(NSURL* app); // From the disk. Empty when there is no such app.
bool WasThisAppDeleted();
// Below zero when the first one is older. "1.10" is newer than "1.9".
int CompareVersions(NSString* first, NSString* second);

} // namespace installer

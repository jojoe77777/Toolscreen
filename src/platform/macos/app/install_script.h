#pragma once

#import <Foundation/Foundation.h>

// Everything that changes the installation goes through install.sh, which is inside the app.
namespace installer {

// How install.sh ends
constexpr int kLauncherIsOpen = 75;
constexpr int kFileIsLocked = 76; // The last line of the error is the path of the file.
constexpr int kNoDatabase = 77;      // Of Modrinth App
constexpr int kModrinthSandbox = 78; // It starts the instance in its sandbox, where a wrapper command does not work.

struct Result {
    bool ok = false;
    int status = -1;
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

// Lets the windows of the app work meanwhile. Returns whether the condition came true in time. Main thread.
bool WaitUntil(bool (^condition)(void), NSTimeInterval seconds);

// These wait for the program to end. It goes on to its end when this app quits.
Result RunProgram(NSString* path, NSArray<NSString*>* arguments);
Result RunInstallScript(NSArray<NSString*>* arguments);
NSString* ReadInstalledVersion(); // Empty when Toolscreen is not installed

NSString* GetAppVersion();
NSString* ReadAppVersion(NSURL* app); // From the disk. Empty when there is no such app.
// Below zero when the first one is older. "1.10" is newer than "1.9".
int CompareVersions(NSString* first, NSString* second);

} // namespace installer

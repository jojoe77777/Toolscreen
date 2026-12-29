#pragma once

#import <Foundation/Foundation.h>

namespace installer {

// Installs into the instance that the folder belongs to, as the Windows installer does.
// Returns the exit code.
int InstallInto(NSString* folder);

// The folder that the player put this app into
NSString* GetAppFolder();

} // namespace installer

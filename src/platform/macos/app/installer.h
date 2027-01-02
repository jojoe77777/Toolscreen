#pragma once

#import <Foundation/Foundation.h>

namespace installer {

// Installs into the instance that the folder belongs to, as the Windows installer does.
// Returns the exit code.
int InstallInto(NSString* folder);

// The original location of a downloaded app or its executable, while the temporary copy still exists.
NSURL* OriginalURL(NSURL* url);

// The folder that the player put this app into
NSString* GetAppFolder();

} // namespace installer

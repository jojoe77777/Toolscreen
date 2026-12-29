#pragma once

#import <Foundation/Foundation.h>

// Prism Launcher and MultiMC write their settings when they quit, which would undo a change. So the installer closes them first and
// opens them again when it is done, as on Windows. A running game goes on.
namespace installer {

// Returns the name of a launcher that does not close, or nil.
NSString* CloseLaunchers();
// Those that CloseLaunchers closed, with the data folder that they had.
void ReopenLaunchers();

} // namespace installer

#pragma once

#import <Foundation/Foundation.h>

// Modrinth App keeps the settings of its instances in a database, app.db. install.sh runs these as
//   Toolscreen --modrinth find <instance>             prints "modrinth" when a database has the instance
//   Toolscreen --modrinth check <instance>            ends with kModrinthSandbox when Toolscreen cannot work there
//   Toolscreen --modrinth on|off <instance> <wrapper>
namespace installer {

// Returns the exit code.
int RunModrinthCommand(NSArray<NSString*>* arguments);

} // namespace installer

#include "modrinth.h"

#include "install_script.h"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <sqlite3.h>
#include <vector>

namespace installer {
namespace {

// The first problem stays, and later calls do nothing then.
class Database {
  public:
    Database(NSString* path, bool writes) {
        if (sqlite3_open_v2(path.fileSystemRepresentation, &m_database, writes ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
            Fail();
        }
        sqlite3_busy_timeout(m_database, 10000);
    }
    ~Database() { sqlite3_close(m_database); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // The first column of the first row. nil when there is no row or no value.
    NSString* Read(const char* sql, NSArray<NSString*>* values, bool* hasRow = nullptr) {
        NSString* result = nil;
        const bool isRow = Run(sql, values, &result);
        if (hasRow) { *hasRow = isRow; }
        return result;
    }
    void Write(const char* sql, NSArray<NSString*>* values) { Run(sql, values, nullptr); }
    bool HasColumn(const char* table, const char* column) {
        bool isThere = false;
        Read("SELECT 1 FROM pragma_table_info(?1) WHERE name = ?2", @[ @(table), @(column) ], &isThere);
        return isThere;
    }
    NSString* GetError() const { return m_error; }

  private:
    void Fail() {
        if (!m_error) { m_error = @(sqlite3_errmsg(m_database)); }
    }
    bool Run(const char* sql, NSArray<NSString*>* values, NSString** result) {
        sqlite3_stmt* statement = nullptr;
        if (m_error) { return false; }
        if (sqlite3_prepare_v2(m_database, sql, -1, &statement, nullptr) != SQLITE_OK) {
            Fail();
            return false;
        }
        for (NSUInteger i = 0; i < values.count; ++i) { sqlite3_bind_text(statement, static_cast<int>(i) + 1, values[i].UTF8String, -1, SQLITE_TRANSIENT); }
        const int state = sqlite3_step(statement);
        if (state != SQLITE_ROW && state != SQLITE_DONE) { Fail(); }
        if (state == SQLITE_ROW && result) {
            const auto* const text = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
            *result = text ? @(text) : nil;
        }
        sqlite3_finalize(statement);
        return state == SQLITE_ROW;
    }

    sqlite3* m_database = nullptr;
    NSString* m_error = nil;
};

// The name of the instance as the database writes it, or nil. The file system can write an accent in another way.
NSString* FindName(Database& database, NSString* name) {
    NSArray<NSString*>* const forms = @[ name, name.precomposedStringWithCanonicalMapping, name.decomposedStringWithCanonicalMapping ];
    if (database.HasColumn("instances", "path")) { return database.Read("SELECT path FROM instances WHERE path IN (?1, ?2, ?3)", forms); }
    // Before the end of 2025
    return database.HasColumn("profiles", "path") ? database.Read("SELECT path FROM profiles WHERE path IN (?1, ?2, ?3)", forms) : nil;
}

// The profiles can be somewhere else than the database.
NSString* FindDatabase(NSString* instance, NSString** error) {
    NSMutableArray<NSString*>* const folders = [NSMutableArray arrayWithObject:instance.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent];
    if (const char* const folder = std::getenv("THESEUS_CONFIG_DIR")) { [folders addObject:@(folder)]; }
    const char* const home = std::getenv("HOME");
    NSString* const settings = [home ? @(home) : NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support"];
    for (NSString* name in @[ @"ModrinthApp", @"com.modrinth.theseus" ]) { [folders addObject:[settings stringByAppendingPathComponent:name]]; }
    for (NSString* folder in folders) {
        NSString* const path = [folder stringByAppendingPathComponent:@"app.db"];
        if (![NSFileManager.defaultManager fileExistsAtPath:path]) { continue; }
        Database database(path, false);
        if (FindName(database, instance.lastPathComponent)) { return path; }
        if (database.GetError()) { *error = database.GetError(); }
    }
    return nil;
}

// Also that of an installation on a PC
NSRegularExpression* GetWrapperPattern() {
    return [NSRegularExpression regularExpressionWithPattern:@"(^|\\s)(\"[^\"]*|'[^']*|[^\\s\"']*)/toolscreen-wrapper(\\.exe)?[\"']?(?=\\s|$)" options:0 error:nil];
}

bool HasWrapper(NSString* command) {
    return command && [GetWrapperPattern() firstMatchInString:command options:0 range:NSMakeRange(0, command.length)];
}

NSString* RemoveWrapper(NSString* command) {
    NSString* const rest = [GetWrapperPattern() stringByReplacingMatchesInString:command options:0 range:NSMakeRange(0, command.length) withTemplate:@""];
    return [rest stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

// While an instance has no wrapper command, the one in the settings of the app applies.
NSString* ReadGeneralWrapper(Database& database) {
    if (!database.HasColumn("settings", "hook_wrapper")) { return @""; }
    return RemoveWrapper(database.Read("SELECT hook_wrapper FROM settings LIMIT 1", @[]) ?: @"");
}

// Older versions for Windows started the installer before the game. The game does not start with that here.
bool IsOldCommand(NSString* command) {
    NSString* const pattern = @"(?i)(^|-jar\\s+)([\"']([^\"']*[/\\\\])?toolscreen[^/\\\\\"']*\\.(exe|jar)[\"']|([^\"'\\s]*[/\\\\])?toolscreen[^/\\\\\"'\\s]*\\.(exe|jar)(\\s|$))";
    return command && [command rangeOfString:pattern options:NSRegularExpressionSearch].location != NSNotFound;
}

NSString* ReadWrapper(Database& database, NSString* name) {
    if (!database.HasColumn("instances", "path")) { return database.Read("SELECT override_hook_wrapper FROM profiles WHERE path = ?1", @[ name ]); }
    return database.Read("SELECT json_extract(json(o.overrides), '$.hooks.wrapper') FROM instance_launch_overrides o JOIN instances i ON i.id = o.instance_id "
                         "WHERE i.path = ?1 AND json_type(o.overrides) = 'object'",
                         @[ name ]);
}

// Also removes an old pre-launch command. Without a wrapper command, the one in the settings of the app applies. An empty one hides it.
void ChangeInstance(Database& database, NSString* name, NSString* wrapper) {
    if (!database.HasColumn("instances", "path")) {
        if (wrapper) {
            database.Write("UPDATE profiles SET override_hook_wrapper = ?2 WHERE path = ?1", @[ name, wrapper ]);
        } else {
            database.Write("UPDATE profiles SET override_hook_wrapper = NULL WHERE path = ?1", @[ name ]);
        }
        if (database.HasColumn("profiles", "override_hook_pre_launch") &&
            IsOldCommand(database.Read("SELECT override_hook_pre_launch FROM profiles WHERE path = ?1", @[ name ]))) {
            database.Write("UPDATE profiles SET override_hook_pre_launch = NULL WHERE path = ?1", @[ name ]);
        }
        return;
    }
    // The column holds SQLite's binary form of JSON. All other settings in it stay.
    NSString* const id = database.Read("SELECT id FROM instances WHERE path = ?1", @[ name ]);
    NSString* settings =
        database.Read("SELECT json(overrides) FROM instance_launch_overrides WHERE instance_id = ?1 AND json_type(overrides) = 'object'", @[ id ?: @"" ]) ?: @"{}";
    const bool hasOldCommand = IsOldCommand(database.Read("SELECT json_extract(?1, '$.hooks.pre_launch')", @[ settings ]));
    if (!wrapper && !hasOldCommand && !database.Read("SELECT json_extract(?1, '$.hooks.wrapper')", @[ settings ])) { return; }
    if (hasOldCommand) { settings = database.Read("SELECT json_remove(?1, '$.hooks.pre_launch')", @[ settings ]) ?: settings; }
    NSString* result = nil;
    if (wrapper) {
        // The step in between is for "hooks": null.
        result = database.Read("SELECT json_set(CASE json_type(?1, '$.hooks') WHEN 'object' THEN ?1 ELSE json_set(?1, '$.hooks', json('{}')) END, "
                               "'$.hooks.wrapper', ?2)",
                               @[ settings, wrapper ]);
    } else {
        result = database.Read("SELECT CASE json_extract(json_remove(?1, '$.hooks.wrapper'), '$.hooks') WHEN '{}' THEN json_remove(?1, '$.hooks') "
                               "ELSE json_remove(?1, '$.hooks.wrapper') END",
                               @[ settings ]);
    }
    if (!result || !id) { return; }
    database.Write("INSERT INTO instance_launch_overrides (instance_id, overrides) VALUES (?1, jsonb(?2)) "
                   "ON CONFLICT(instance_id) DO UPDATE SET overrides = excluded.overrides",
                   @[ id, result ]);
}

// Modrinth App does not start an instance with a wrapper command in its sandbox.
bool IsSandboxed(Database& database, NSString* name) {
    NSString* mode = nil;
    if (database.HasColumn("instance_launch_overrides", "overrides")) {
        mode = database.Read("SELECT json_extract(json(o.overrides), '$.sandbox.mode') FROM instance_launch_overrides o JOIN instances i ON i.id = o.instance_id "
                             "WHERE i.path = ?1",
                             @[ name ]);
    }
    if (!mode && database.HasColumn("settings", "sandbox")) { mode = database.Read("SELECT json_extract(json(sandbox), '$.mode') FROM settings LIMIT 1", @[]); }
    return mode.length > 0 && ![mode isEqualToString:@"never"];
}

int Fail(NSString* error) {
    std::fprintf(stderr, "Error: Modrinth integration failed: %s\n", error.UTF8String);
    return 1;
}

} // namespace

int RunModrinthCommand(NSArray<NSString*>* arguments) {
    if (arguments.count < 2) { return 64; }
    NSString* const instance = arguments[1];
    NSString* error = nil;
    NSString* const path = FindDatabase(instance, &error);
    if ([arguments[0] isEqualToString:@"find"]) {
        if (path) { std::puts("modrinth"); }
        return path || !error ? 0 : Fail(error);
    }
    if (!path) { return Fail(error ?: @"No database has this instance."); }
    const bool isCheck = [arguments[0] isEqualToString:@"check"];
    if (!isCheck && arguments.count < 3) { return 64; }
    Database database(path, !isCheck);
    if (NSString* const name = FindName(database, instance.lastPathComponent)) {
        if (![arguments[0] isEqualToString:@"off"] && IsSandboxed(database, name)) {
            std::fputs("Error: Modrinth App runs this instance in a sandbox, and Toolscreen can\u2019t load there. Turn off sandboxing for this instance, then try again.\n",
                       stderr);
            return kModrinthSandbox;
        }
        if (isCheck) { return database.GetError() ? Fail(database.GetError()) : 0; }

        // Ours replaces the wrapper command. The old one waits in a file, which has the same name on Windows.
        NSString* const file = [instance stringByAppendingPathComponent:@"wrapper-command.before-toolscreen"];
        NSString* const current = ReadWrapper(database, name);
        NSString* own = current ? RemoveWrapper(current) : nil;
        const bool isOurs = HasWrapper(current) && own.length == 0;
        if ([arguments[0] isEqualToString:@"on"]) {
            if (!isOurs && own) {
                NSError* problem = nil;
                if (![own writeToFile:file atomically:YES encoding:NSUTF8StringEncoding error:&problem]) { return Fail(problem.localizedDescription); }
            } else if (!isOurs) {
                [NSFileManager.defaultManager removeItemAtPath:file error:nil];
            }
            ChangeInstance(database, name, arguments[2]);
        } else {
            if (isOurs) { own = [NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:nil]; }
            const bool isGeneral = own.length > 0 && [own isEqualToString:ReadGeneralWrapper(database)]; // Older versions copied it.
            ChangeInstance(database, name, !HasWrapper(current) ? current : isGeneral ? nil : own);
            if (!database.GetError()) { [NSFileManager.defaultManager removeItemAtPath:file error:nil]; }
        }
    }
    return database.GetError() ? Fail(database.GetError()) : 0;
}

} // namespace installer

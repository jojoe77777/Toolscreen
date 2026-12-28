#include "modrinth.h"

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

NSString* RemoveWrapper(NSString* command) {
    NSRegularExpression* const pattern = [NSRegularExpression regularExpressionWithPattern:@"(^|\\s)[\"']?[^\\s\"']*/toolscreen-wrapper[\"']?(?=\\s|$)"
                                                                                   options:0
                                                                                     error:nil];
    NSString* const rest = [pattern stringByReplacingMatchesInString:command options:0 range:NSMakeRange(0, command.length) withTemplate:@""];
    return [rest stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

// While an instance has no wrapper command, the one in the settings of the app applies.
NSString* ReadGeneralWrapper(Database& database) {
    if (!database.HasColumn("settings", "hook_wrapper")) { return @""; }
    return RemoveWrapper(database.Read("SELECT hook_wrapper FROM settings LIMIT 1", @[]) ?: @"");
}

// nil removes it.
NSString* GetNewWrapper(NSString* current, NSString* general, NSString* wrapper) {
    if (wrapper) {
        NSString* const own = RemoveWrapper(current ?: general);
        return own.length > 0 ? [NSString stringWithFormat:@"%@ %@", own, wrapper] : wrapper;
    }
    NSString* const own = RemoveWrapper(current ?: @"");
    return own.length > 0 && ![own isEqualToString:general] ? own : nil;
}

void ChangeInstance(Database& database, NSString* name, NSString* wrapper) {
    NSString* const general = ReadGeneralWrapper(database);
    if (!database.HasColumn("instances", "path")) {
        NSString* const current = database.Read("SELECT override_hook_wrapper FROM profiles WHERE path = ?1", @[ name ]);
        if (NSString* const changed = GetNewWrapper(current, general, wrapper)) {
            database.Write("UPDATE profiles SET override_hook_wrapper = ?2 WHERE path = ?1", @[ name, changed ]);
        } else {
            database.Write("UPDATE profiles SET override_hook_wrapper = NULL WHERE path = ?1", @[ name ]);
        }
        return;
    }
    // The column holds SQLite's binary form of JSON. All other settings in it stay.
    NSString* const id = database.Read("SELECT id FROM instances WHERE path = ?1", @[ name ]);
    NSString* const settings =
        database.Read("SELECT json(overrides) FROM instance_launch_overrides WHERE instance_id = ?1 AND json_type(overrides) = 'object'", @[ id ?: @"" ]) ?: @"{}";
    NSString* const current = database.Read("SELECT json_extract(?1, '$.hooks.wrapper')", @[ settings ]);
    NSString* const changed = GetNewWrapper(current, general, wrapper);
    if (!changed && !current) { return; }
    NSString* result = nil;
    if (changed) {
        // The step in between is for "hooks": null.
        result = database.Read("SELECT json_set(CASE json_type(?1, '$.hooks') WHEN 'object' THEN ?1 ELSE json_set(?1, '$.hooks', json('{}')) END, "
                               "'$.hooks.wrapper', ?2)",
                               @[ settings, changed ]);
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
    if (arguments.count < 3) { return 64; }
    Database database(path, true);
    if (NSString* const name = FindName(database, instance.lastPathComponent)) {
        ChangeInstance(database, name, [arguments[0] isEqualToString:@"on"] ? arguments[2] : nil);
    }
    return database.GetError() ? Fail(database.GetError()) : 0;
}

} // namespace installer

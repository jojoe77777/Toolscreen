namespace {

wchar_t NormalizeSlash(wchar_t ch) { return ch == L'/' ? L'\\' : ch; }

bool EqualsFoldedSlash(wchar_t a, wchar_t b) {
    return towlower(NormalizeSlash(a)) == towlower(NormalizeSlash(b));
}

bool MatchesPrefixFolded(const std::wstring& path, size_t at, const std::wstring& prefix) {
    if (at + prefix.size() > path.size()) { return false; }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (!EqualsFoldedSlash(path[at + i], prefix[i])) { return false; }
    }
    return true;
}

std::wstring ResolveUserHomeDir() {
    std::wstring home;

    size_t required = 0;
    wchar_t envValue[MAX_PATH];
    if (_wgetenv_s(&required, envValue, MAX_PATH, L"USERPROFILE") == 0 && required > 1) {
        home.assign(envValue, required - 1);
    }

    if (home.empty()) {
        PWSTR profilePath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profilePath)) && profilePath) {
            home.assign(profilePath);
        }
        if (profilePath) { CoTaskMemFree(profilePath); }
    }

    while (!home.empty() && (home.back() == L'\\' || home.back() == L'/')) { home.pop_back(); }
    return home;
}

const std::wstring& CachedUserHomeDir() {
    static const std::wstring home = ResolveUserHomeDir();
    return home;
}

std::wstring SanitizePathForDisplayImpl(const std::wstring& path, const std::wstring& homeDir) {
    if (path.empty()) { return path; }

    static const std::wstring kUsersSegment = L"\\Users\\";

    std::wstring result;
    result.reserve(path.size());

    size_t i = 0;
    while (i < path.size()) {
        if (!homeDir.empty() && MatchesPrefixFolded(path, i, homeDir)) {
            const size_t after = i + homeDir.size();
            if (after == path.size() || path[after] == L'\\' || path[after] == L'/') {
                result.push_back(L'~');
                i = after;
                continue;
            }
        }

        if (i + 1 < path.size() && path[i + 1] == L':' && iswalpha(path[i]) &&
            MatchesPrefixFolded(path, i + 2, kUsersSegment)) {
            size_t cursor = i + 2 + kUsersSegment.size();
            while (cursor < path.size() && path[cursor] != L'\\' && path[cursor] != L'/') { ++cursor; }
            result.push_back(L'~');
            i = cursor;
            continue;
        }

        result.push_back(path[i]);
        ++i;
    }

    return result;
}

// Launcher and game arguments that hold a login token or identify the account.
constexpr const char* kAccountArgumentNames[] = {
    "accessToken", "clientToken",    "session",           "username",  "uuid",      "xuid",
    "clientId",    "userProperties", "profileProperties", "proxyUser", "proxyPass",
};

// Length of the "--name" at this position, ignoring case, or 0.
template <typename CharT>
size_t MatchAccountArgument(const std::basic_string<CharT>& text, size_t at) {
    if (at + 2 > text.size() || text[at] != '-' || text[at + 1] != '-') { return 0; }

    const auto toLower = [](CharT ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<CharT>(ch + ('a' - 'A')) : ch; };
    for (const char* name : kAccountArgumentNames) {
        size_t length = 0;
        while (name[length] != '\0' && at + 2 + length < text.size() &&
               toLower(text[at + 2 + length]) == toLower(static_cast<CharT>(name[length]))) {
            ++length;
        }
        if (name[length] == '\0') { return length + 2; }
    }
    return 0;
}

// Handles "--name value", "--name=value", quoted names and values, and the "[--name, value]" form Java prints lists in.
// Calls onValue(name, value) for every value it hides.
template <typename CharT, typename OnValue>
std::basic_string<CharT> HideAccountArgumentsImpl(const std::basic_string<CharT>& text, OnValue onValue) {
    const auto isBlank = [](CharT ch) { return ch == ' ' || ch == '\t'; };
    const auto isLineEnd = [](CharT ch) { return ch == '\r' || ch == '\n' || ch == '\0'; };
    const auto isQuote = [](CharT ch) { return ch == '"' || ch == '\''; };
    static constexpr char kHidden[] = "<hidden>";

    std::basic_string<CharT> result;
    result.reserve(text.size());

    size_t i = 0;
    while (i < text.size()) {
        const size_t nameLength = MatchAccountArgument(text, i);
        if (nameLength == 0) {
            result.push_back(text[i++]);
            continue;
        }

        size_t cursor = i + nameLength;
        const CharT openingQuote = (i > 0 && isQuote(text[i - 1])) ? text[i - 1] : CharT(0);
        bool wholeArgumentQuoted = false;
        bool listSeparator = false;
        if (cursor < text.size() && text[cursor] == '=') {
            wholeArgumentQuoted = openingQuote != 0;
            ++cursor;
        } else {
            if (openingQuote != 0 && cursor < text.size() && text[cursor] == openingQuote) { ++cursor; }
            if (cursor < text.size() && text[cursor] == ',') {
                listSeparator = true;
                ++cursor;
            }
            const size_t blanksStart = cursor;
            while (cursor < text.size() && isBlank(text[cursor])) { ++cursor; }
            if (cursor == blanksStart && !listSeparator) {
                // A longer name, such as --usernameHint.
                result.push_back(text[i++]);
                continue;
            }
            if (MatchAccountArgument(text, cursor) != 0) {
                // No value, the next argument follows.
                result.append(text, i, cursor - i);
                i = cursor;
                continue;
            }
        }

        size_t valueEnd = cursor;
        CharT closingQuote = wholeArgumentQuoted ? openingQuote : CharT(0);
        if (!wholeArgumentQuoted && valueEnd < text.size() && isQuote(text[valueEnd])) {
            closingQuote = text[valueEnd];
            ++cursor;
            ++valueEnd;
        }
        while (valueEnd < text.size() && !isLineEnd(text[valueEnd])) {
            const CharT ch = text[valueEnd];
            if (closingQuote != 0) {
                if (ch == '\\' && valueEnd + 1 < text.size() && text[valueEnd + 1] == closingQuote) {
                    valueEnd += 2;
                    continue;
                }
                if (ch == closingQuote) { break; }
            } else if (isBlank(ch) || (listSeparator && (ch == ',' || ch == ']'))) {
                break;
            }
            ++valueEnd;
        }

        result.append(text, i, cursor - i);
        if (valueEnd > cursor) {
            onValue(text.substr(i + 2, nameLength - 2), text.substr(cursor, valueEnd - cursor));
            result.append(std::begin(kHidden), std::end(kHidden) - 1);
        }
        i = valueEnd;
    }

    return result;
}

bool IsPlayerNameChar(char ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
}

// The 32 digits in lower case when a UUID, with or without dashes, starts at this position. Otherwise empty.
std::string ReadUuid(const std::string& text, size_t at, size_t& end) {
    std::string digits;
    const bool dashed = at + 8 < text.size() && text[at + 8] == '-';
    size_t i = at;
    for (; digits.size() < 32; ++i) {
        if (i >= text.size()) { return std::string(); }
        const char ch = text[i];
        if (dashed && (i - at == 8 || i - at == 13 || i - at == 18 || i - at == 23)) {
            if (ch != '-') { return std::string(); }
        } else if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')) {
            digits.push_back(ch);
        } else if (ch >= 'A' && ch <= 'F') {
            digits.push_back(static_cast<char>(ch + ('a' - 'A')));
        } else {
            return std::string();
        }
    }
    if (i < text.size() && IsPlayerNameChar(text[i])) { return std::string(); }
    end = i;
    return digits;
}

// End of "[12:34:56] [Render thread/INFO]", with Forge's "[logger]" behind it, or 0.
size_t FindLogHeaderEnd(const std::string& line) {
    if (line.size() < 2 || line[0] != '[' || line[1] < '0' || line[1] > '9') { return 0; }
    const size_t timeEnd = line.find(']');
    if (timeEnd == std::string::npos || line.compare(timeEnd, 3, "] [") != 0) { return 0; }
    const size_t threadEnd = line.find(']', timeEnd + 3);
    if (threadEnd == std::string::npos || line.find('/', timeEnd + 3) > threadEnd) { return 0; }

    const size_t loggerStart = threadEnd + 2;
    if (line.compare(threadEnd, 3, "] [") == 0) {
        const size_t loggerEnd = line.find("]:", loggerStart);
        if (loggerEnd != std::string::npos && line.find(' ', loggerStart) > loggerEnd) { return loggerEnd + 1; }
    }
    return threadEnd + 1;
}

// End of the "/192.168.1.5:54321" or "/[fe80::1%5]:54321" that starts at this position, or 0.
size_t FindSocketAddressEnd(const std::string& line, size_t at) {
    if (line[at] != '/') { return 0; }
    size_t end = at + 1;
    while (end < line.size() && (IsPlayerNameChar(line[end]) || line[end] == '.' || line[end] == ':' || line[end] == '%' ||
                                 line[end] == '[' || line[end] == ']')) {
        ++end;
    }
    while (end > at + 1 && (line[end - 1] < '0' || line[end - 1] > '9')) { --end; }
    const size_t port = line.find(':', at);
    return port != std::string::npos && port < end ? end : 0;
}

// True where Minecraft writes a player's name, so that even a name such as "12" is one.
bool IsPlayerNamePlace(const std::string& line, size_t start, size_t end) {
    for (const std::string_view before : { "Setting user: ", "UUID of player ", "name=" }) {
        if (start >= before.size() && line.compare(start - before.size(), before.size(), before) == 0) { return true; }
    }
    for (const std::string_view after : { "[/", "[local:", " joined the game", " left the game", " lost connection" }) {
        if (line.compare(end, after.size(), after) == 0) { return true; }
    }
    return start > 0 && line[start - 1] == '<' && line.compare(end, 2, "> ") == 0;
}

bool IsPlayerNameAt(const std::string& line, size_t at, const std::string& name, bool isStackFrame) {
    const size_t end = at + name.size();
    if (line.compare(at, name.size(), name) != 0 || (end < line.size() && IsPlayerNameChar(line[end]))) { return false; }
    if (IsPlayerNamePlace(line, at, end)) { return true; }

    // Elsewhere a very short name or a number is more likely something else, and so is part of net.minecraft.client.main.
    const bool isAmbiguous = name.size() < 3 || name.find_first_not_of("0123456789") == std::string::npos;
    const bool isPartOfClassName = at >= 2 && line[at - 1] == '.' && IsPlayerNameChar(line[at - 2]);
    return !isAmbiguous && !isPartOfClassName && !isStackFrame;
}

} // namespace

std::wstring HideAccountArguments(const std::wstring& text) {
    return HideAccountArgumentsImpl(text, [](const std::wstring&, const std::wstring&) {});
}

std::string HideAccountArguments(const std::string& text) {
    return HideAccountArgumentsImpl(text, [](const std::string&, const std::string&) {});
}

void FindPlayer(const std::string& text, std::set<std::string>& names, std::set<std::string>& uuids) {
    const auto lineEndAfter = [&](size_t at) { return (std::min)(text.find_first_of("\r\n", at), text.size()); };
    const auto addName = [&](std::string name) {
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) { name.pop_back(); }
        if (!name.empty() && name != "<hidden>") { names.insert(name); }
    };
    const auto addUuid = [&](size_t at, const std::string& source) {
        size_t end = 0;
        const std::string digits = ReadUuid(source, at, end);
        if (digits.find_first_not_of('0') != std::string::npos) { uuids.insert(digits); }
    };

    // Only the first one, which the game writes while it starts. Anyone can write the same words in chat later.
    constexpr std::string_view kUser = "Setting user: ";
    const size_t userAt = text.find(kUser);
    if (userAt != std::string::npos) {
        const size_t start = userAt + kUser.size();
        addName(text.substr(start, lineEndAfter(start) - start));
    }

    // Mod loaders print the arguments before that line.
    HideAccountArgumentsImpl(text.substr(0, userAt), [&](const std::string& argument, const std::string& value) {
        if (_stricmp(argument.c_str(), "username") == 0) { addName(value); }
        if (_stricmp(argument.c_str(), "uuid") == 0) { addUuid(0, value); }
    });

    // "Steve[local:E:1a2b3c4d] logged in with entity id 1 ...": the player whose own game runs the world.
    constexpr std::string_view kLocal = "[local:";
    for (size_t at = text.find(kLocal); at != std::string::npos; at = text.find(kLocal, at + 1)) {
        if (text.find("] logged in with entity id ", at) >= lineEndAfter(at)) { continue; }
        size_t start = at;
        while (start > 0 && IsPlayerNameChar(text[start - 1])) { --start; }
        addName(text.substr(start, at - start));
    }

    // "UUID of player Steve is 01234567-..."
    constexpr std::string_view kUuid = "UUID of player ";
    for (size_t at = text.find(kUuid); at != std::string::npos; at = text.find(kUuid, at + 1)) {
        const size_t is = text.find(" is ", at + kUuid.size());
        if (is < lineEndAfter(at)) { addUuid(is + 4, text); }
    }

    // "(Session ID is token:<token>:<uuid>)"
    constexpr std::string_view kSession = "Session ID is ";
    for (size_t at = text.find(kSession); at != std::string::npos; at = text.find(kSession, at + 1)) {
        const size_t end = (std::min)(text.find(')', at), lineEndAfter(at));
        const size_t colon = text.rfind(':', end);
        if (colon != std::string::npos && colon > at) { addUuid(colon + 1, text); }
    }
}

std::string HidePlayer(const std::string& text, const std::set<std::string>& names, const std::set<std::string>& uuids) {
    std::string result;
    result.reserve(text.size());

    for (size_t lineStart = 0; lineStart < text.size();) {
        const size_t newline = text.find('\n', lineStart);
        const size_t lineEnd = newline == std::string::npos ? text.size() : newline + 1;
        const std::string line = text.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd;

        const size_t firstText = line.find_first_not_of(" \t");
        const bool isStackFrame = firstText != std::string::npos && firstText > 0 && line.compare(firstText, 3, "at ") == 0;
        const bool hasClientAddress = line.find("] logged in with entity id ") != std::string::npos ||
                                      line.find(" lost connection: ") != std::string::npos || line.find("Disconnecting ") != std::string::npos ||
                                      line.find("Failed to handle packet for ") != std::string::npos;

        // The thread and logger names are not searched. "Render" and "main" are possible player names.
        size_t at = FindLogHeaderEnd(line);
        result.append(line, 0, at);
        while (at < line.size()) {
            if (const size_t end = hasClientAddress ? FindSocketAddressEnd(line, at) : 0; end != 0) {
                result += "<hidden>";
                at = end;
                continue;
            }
            // A color code such as \u00A7a can stand directly before a name.
            const bool isWordStart = at == 0 || !IsPlayerNameChar(line[at - 1]) || (at >= 2 && line[at - 2] == '\xA7');
            if (isWordStart) {
                size_t end = 0;
                if (!uuids.empty() && uuids.contains(ReadUuid(line, at, end))) {
                    result += "<hidden>";
                    at = end;
                    continue;
                }
                const auto name = std::find_if(names.begin(), names.end(),
                                               [&](const std::string& candidate) { return IsPlayerNameAt(line, at, candidate, isStackFrame); });
                if (name != names.end()) {
                    result += "<player>";
                    at += name->size();
                    continue;
                }
            }
            result.push_back(line[at++]);
        }
    }

    return result;
}

std::wstring SanitizePathForDisplay(const std::wstring& path) {
    return SanitizePathForDisplayImpl(path, CachedUserHomeDir());
}

std::string SanitizePathForDisplay(const std::string& path) {
    return WideToUtf8(SanitizePathForDisplay(Utf8ToWide(path)));
}

std::string FileNameForDisplay(const std::string& path) {
    if (path.empty()) { return path; }
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) { return path; }
    return path.substr(pos + 1);
}

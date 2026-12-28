#include "utils.h"
#include "common/i18n.h"
#include "common/video_media.h"
#include "features/game_state_source.h"
#include "gui/gui.h"
#include "platform/crash_handler.h"
#include "platform/cursor.h"
#include "platform/file_system.h"
#include "platform/game_window.h"
#include "platform/log_names.h"
#include "platform/timing.h"
#include "runtime/app_state.h"
#include "runtime/logic_thread.h"
#include "render/mirror_thread.h"
#include "render/render_backend.h"
#include "profiler.h"
#include "resize_perf.h"

#include <nlohmann/json.hpp>
#include <chrono>
#include <optional>

extern std::atomic<GLuint> g_cachedGameTextureId;

#include "third_party/stb_image.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <shared_mutex>
#include <sstream>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
constexpr size_t kMaxGifLoadBytes = 256ull * 1024ull * 1024ull;
constexpr size_t kMaxDecodedImageBytes = 512ull * 1024ull * 1024ull;

bool TryMultiplySize(size_t left, size_t right, size_t& out) {
    if (left == 0 || right == 0) {
        out = 0;
        return true;
    }
    if (left > (std::numeric_limits<size_t>::max)() / right) { return false; }
    out = left * right;
    return true;
}

bool TryComputeImageByteCount(int width, int height, int channels, size_t& outBytes) {
    if (width <= 0 || height <= 0 || channels <= 0) { return false; }

    size_t pixelCount = 0;
    if (!TryMultiplySize(static_cast<size_t>(width), static_cast<size_t>(height), pixelCount)) { return false; }
    return TryMultiplySize(pixelCount, static_cast<size_t>(channels), outBytes);
}

std::string FormatByteCount(size_t bytes) {
    const size_t mib = 1024ull * 1024ull;
    return std::to_string(bytes) + " bytes (" + std::to_string(bytes / mib) + " MiB)";
}

size_t GetConfiguredVideoCacheBudgetBytes(int budgetMiB) {
    if (budgetMiB <= 0) {
        return 0;
    }

    return static_cast<size_t>(budgetMiB) * 1024ull * 1024ull;
}
} // namespace

std::string GetTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

    struct tm timeinfo;
    platform::ToLocalTime(time_t, timeinfo);

    std::stringstream ss;
    ss << std::put_time(&timeinfo, "%H:%M:%S");
    ss << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return ss.str();
}


static uint32_t g_crc32Table[256];
static std::once_flag g_crc32InitFlag;

static void InitCrc32Table() {
    std::call_once(g_crc32InitFlag, []() {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int j = 0; j < 8; j++) { c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1); }
            g_crc32Table[i] = c;
        }
    });
}

static uint32_t Crc32(const uint8_t* data, size_t size) {
    InitCrc32Table();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) { crc = g_crc32Table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8); }
    return crc ^ 0xFFFFFFFFu;
}

static bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out) {
    // Open via std::filesystem::path so wide Win32 APIs are used.
    std::ifstream in(std::filesystem::path(path), std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;

    std::streamoff size = in.tellg();
    if (size < 0) return false;
    in.seekg(0, std::ios::beg);

    out.resize(static_cast<size_t>(size));
    if (!out.empty()) {
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.bad() || static_cast<size_t>(in.gcount()) != out.size()) return false;
    }
    return true;
}

static void WriteLE32(std::ofstream& out, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu), (uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 24) & 0xFFu) };
    out.write(reinterpret_cast<const char*>(b), 4);
}

static uint16_t ReverseBits(uint16_t v, uint8_t bitCount) {
    uint16_t r = 0;
    for (uint8_t i = 0; i < bitCount; i++) {
        r = static_cast<uint16_t>((r << 1) | (v & 1u));
        v >>= 1;
    }
    return r;
}

struct HuffCode {
    uint16_t code = 0;
    uint8_t bits = 0;
};

struct BitWriter {
    std::vector<uint8_t> bytes;
    uint32_t bitBuffer = 0;
    int bitCount = 0;

    void WriteBits(uint32_t value, int count) {
        if (count <= 0 || count > 16) return;
        bitBuffer |= ((value & ((1u << count) - 1u)) << bitCount);
        bitCount += count;
        while (bitCount >= 8) {
            bytes.push_back(static_cast<uint8_t>(bitBuffer & 0xFFu));
            bitBuffer >>= 8;
            bitCount -= 8;
        }
    }

    void FlushToByteBoundary() {
        if (bitCount > 0) {
            bytes.push_back(static_cast<uint8_t>(bitBuffer & 0xFFu));
            bitBuffer = 0;
            bitCount = 0;
        }
    }
};

static void BuildCanonicalCodes(const uint8_t* lengths, size_t count, std::vector<HuffCode>& out) {
    out.assign(count, {});

    int blCount[16] = { 0 };
    for (size_t i = 0; i < count; i++) {
        if (lengths[i] > 0 && lengths[i] <= 15) blCount[lengths[i]]++;
    }

    int nextCode[16] = { 0 };
    int code = 0;
    for (int bits = 1; bits <= 15; bits++) {
        code = (code + blCount[bits - 1]) << 1;
        nextCode[bits] = code;
    }

    for (size_t symbol = 0; symbol < count; symbol++) {
        uint8_t len = lengths[symbol];
        if (len == 0 || len > 15) continue;
        uint16_t c = static_cast<uint16_t>(nextCode[len]++);
        out[symbol].bits = len;
        out[symbol].code = ReverseBits(c, len);
    }
}

static std::once_flag g_fixedCodesInitFlag;
static std::vector<HuffCode> g_fixedLitLenCodes;
static std::vector<HuffCode> g_fixedDistCodes;

static void InitFixedCodes() {
    std::call_once(g_fixedCodesInitFlag, []() {
        std::array<uint8_t, 288> ll{};
        for (int i = 0; i <= 143; i++) ll[i] = 8;
        for (int i = 144; i <= 255; i++) ll[i] = 9;
        for (int i = 256; i <= 279; i++) ll[i] = 7;
        for (int i = 280; i <= 287; i++) ll[i] = 8;
        BuildCanonicalCodes(ll.data(), ll.size(), g_fixedLitLenCodes);

        std::array<uint8_t, 32> dd{};
        dd.fill(5);
        BuildCanonicalCodes(dd.data(), dd.size(), g_fixedDistCodes);
    });
}

struct DeflateToken {
    bool isMatch = false;
    uint16_t literal = 0;
    uint16_t length = 0;
    uint16_t distance = 0;
};

static std::vector<DeflateToken> BuildLz77Tokens(const std::vector<uint8_t>& data) {
    std::vector<DeflateToken> tokens;
    tokens.reserve(data.size());

    const size_t n = data.size();

    // Links every position to the previous one that has the same hash of its next 3 bytes.
    constexpr size_t kWindowSize = 32768;
    constexpr size_t kNoPosition = (std::numeric_limits<size_t>::max)();
    std::vector<size_t> newestByHash(kWindowSize, kNoPosition);
    std::vector<size_t> previousByPosition(kWindowSize, kNoPosition);
    const auto hashAt = [&](size_t position) {
        return ((static_cast<size_t>(data[position]) << 10) ^ (static_cast<size_t>(data[position + 1]) << 5) ^ data[position + 2]) %
               kWindowSize;
    };
    const auto remember = [&](size_t position) {
        if (position + 3 > n) return;
        size_t& newest = newestByHash[hashAt(position)];
        previousByPosition[position % kWindowSize] = newest;
        newest = position;
    };

    size_t i = 0;
    while (i < n) {
        size_t bestLen = 0;
        size_t bestDist = 0;

        if (i + 3 <= n) {
            const size_t maxLen = std::min<size_t>(258, n - i);
            size_t j = newestByHash[hashAt(i)];

            for (int attempts = 0; attempts < 64 && j != kNoPosition && i - j <= kWindowSize; attempts++) {
                size_t len = 0;
                while (len < maxLen && data[j + len] == data[i + len]) len++;

                if (len >= 3 && len > bestLen) {
                    bestLen = len;
                    bestDist = i - j;
                    if (len == 258) break;
                }
                j = previousByPosition[j % kWindowSize];
            }
        }

        if (bestLen >= 3) {
            DeflateToken t;
            t.isMatch = true;
            t.length = static_cast<uint16_t>(bestLen);
            t.distance = static_cast<uint16_t>(bestDist);
            tokens.push_back(t);
            for (size_t end = i + bestLen; i < end; i++) remember(i);
        } else {
            DeflateToken t;
            t.isMatch = false;
            t.literal = data[i];
            tokens.push_back(t);
            remember(i);
            i++;
        }
    }

    return tokens;
}

static bool EncodeLength(uint16_t length, int& outCode, int& outExtraBits, int& outExtraValue) {
    static const int kLenBase[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const int kLenExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };

    if (length < 3 || length > 258) return false;

    for (int i = 0; i < 29; i++) {
        int base = kLenBase[i];
        int extra = kLenExtra[i];
        int maxLen = base + ((1 << extra) - 1);
        if (length >= base && length <= maxLen) {
            outCode = 257 + i;
            outExtraBits = extra;
            outExtraValue = length - base;
            return true;
        }
    }

    return false;
}

static bool EncodeDistance(uint16_t distance, int& outCode, int& outExtraBits, int& outExtraValue) {
    static const int kDistBase[30] = { 1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                       193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const int kDistExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

    if (distance < 1 || distance > 32768) return false;

    for (int i = 0; i < 30; i++) {
        int base = kDistBase[i];
        int extra = kDistExtra[i];
        int maxDist = base + ((1 << extra) - 1);
        if (distance >= base && distance <= maxDist) {
            outCode = i;
            outExtraBits = extra;
            outExtraValue = distance - base;
            return true;
        }
    }

    return false;
}

static bool WriteFixedDeflateStream(const std::vector<uint8_t>& input, std::vector<uint8_t>& outDeflate) {
    InitFixedCodes();
    if (g_fixedLitLenCodes.size() < 288 || g_fixedDistCodes.size() < 30) return false;

    std::vector<DeflateToken> tokens = BuildLz77Tokens(input);

    BitWriter w;
    // Final block + fixed Huffman block type
    w.WriteBits(1, 1);
    w.WriteBits(0b01, 2);

    for (const DeflateToken& t : tokens) {
        if (!t.isMatch) {
            const HuffCode& hc = g_fixedLitLenCodes[t.literal];
            w.WriteBits(hc.code, hc.bits);
            continue;
        }

        int lenCode = 0, lenExtraBits = 0, lenExtraValue = 0;
        int distCode = 0, distExtraBits = 0, distExtraValue = 0;

        if (!EncodeLength(t.length, lenCode, lenExtraBits, lenExtraValue)) return false;
        if (!EncodeDistance(t.distance, distCode, distExtraBits, distExtraValue)) return false;

        const HuffCode& lenH = g_fixedLitLenCodes[lenCode];
        w.WriteBits(lenH.code, lenH.bits);
        if (lenExtraBits > 0) w.WriteBits(static_cast<uint32_t>(lenExtraValue), lenExtraBits);

        const HuffCode& distH = g_fixedDistCodes[distCode];
        w.WriteBits(distH.code, distH.bits);
        if (distExtraBits > 0) w.WriteBits(static_cast<uint32_t>(distExtraValue), distExtraBits);
    }

    // End of block symbol
    const HuffCode& eob = g_fixedLitLenCodes[256];
    w.WriteBits(eob.code, eob.bits);
    w.FlushToByteBoundary();

    outDeflate = std::move(w.bytes);
    return true;
}

bool CompressFileToGzip(const std::wstring& srcPath, const std::wstring& dstPath) {
    if (platform::GetPathKind(srcPath) != platform::PathKind::File) return false;

    std::vector<uint8_t> input;
    if (!ReadFileBytes(srcPath, input)) return false;

    std::vector<uint8_t> deflate;
    if (!WriteFixedDeflateStream(input, deflate)) return false;

    std::wstring tempPath = dstPath + L".tmp";
    platform::RemoveFile(tempPath);

    // Open via std::filesystem::path so wide Win32 APIs are used.
    std::ofstream out(std::filesystem::path(tempPath), std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    const uint8_t hdr[10] = {
        0x1F, 0x8B,
        0x08,
        0x00,
        0x00, 0x00, 0x00, 0x00,
        0x00,
        0x0B                    // OS=NTFS/Windows
    };
    out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
    if (!deflate.empty()) out.write(reinterpret_cast<const char*>(deflate.data()), static_cast<std::streamsize>(deflate.size()));

    const uint32_t crc = Crc32(input.data(), input.size());
    WriteLE32(out, crc);
    WriteLE32(out, static_cast<uint32_t>(input.size() & 0xFFFFFFFFu));

    out.flush();
    bool good = out.good();
    out.close();
    if (!good) {
        platform::RemoveFile(tempPath);
        return false;
    }

    if (!platform::TryMovePath(tempPath, dstPath, true)) {
        platform::RemoveFile(tempPath);
        return false;
    }

    return true;
}

namespace {
constexpr wchar_t kLogOwnerSuffix[] = L".owner";
constexpr size_t kLogOwnerSuffixLength = (sizeof(kLogOwnerSuffix) / sizeof(kLogOwnerSuffix[0])) - 1;
constexpr uint64_t kTransientOwnerGraceMs = 5000;

bool PathExists(const std::wstring& path) {
    return platform::GetPathKind(path) != platform::PathKind::Missing;
}

std::wstring BuildLatestLogFilename(size_t slotIndex) {
    if (slotIndex == 0) {
        return L"latest.log";
    }

    return L"latest-" + std::to_wstring(slotIndex) + L".log";
}

bool ParseLatestLogFilename(const std::wstring& fileName, size_t& outSlotIndex) {
    if (fileName == L"latest.log") {
        outSlotIndex = 0;
        return true;
    }

    if (!fileName.starts_with(L"latest-") || !fileName.ends_with(L".log")) {
        return false;
    }

    const std::wstring slotText = fileName.substr(7, fileName.size() - 11);
    if (slotText.empty()) {
        return false;
    }

    size_t slotIndex = 0;
    for (wchar_t ch : slotText) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }

        slotIndex = (slotIndex * 10) + static_cast<size_t>(ch - L'0');
    }

    if (slotIndex == 0) {
        return false;
    }

    outSlotIndex = slotIndex;
    return true;
}

bool ParseOwnerFileName(const std::wstring& fileName, size_t& outSlotIndex) {
    if (!fileName.ends_with(kLogOwnerSuffix)) {
        return false;
    }

    return ParseLatestLogFilename(fileName.substr(0, fileName.size() - kLogOwnerSuffixLength), outSlotIndex);
}

std::wstring BuildOwnerFilePath(const std::wstring& logFilePath) {
    return logFilePath + kLogOwnerSuffix;
}

bool TryParseUint64(const std::string& text, uint64_t& outValue) {
    if (text.empty()) {
        return false;
    }

    uint64_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }

        value = (value * 10u) + static_cast<uint64_t>(ch - '0');
    }

    outValue = value;
    return true;
}

bool TryParseOwnerFile(const std::wstring& ownerFilePath, LogInstanceInfo& outInfo) {
    std::ifstream in(std::filesystem::path(ownerFilePath), std::ios::binary);
    if (!in.is_open()) {
        return false;
    }

    std::string line;
    std::string logPathUtf8;
    bool foundPid = false;
    bool foundStartTime = false;
    while (std::getline(in, line)) {
        const size_t equalsPos = line.find('=');
        if (equalsPos == std::string::npos) {
            continue;
        }

        const std::string key = line.substr(0, equalsPos);
        const std::string value = line.substr(equalsPos + 1);
        if (key == "pid") {
            uint64_t parsedPid = 0;
            if (!TryParseUint64(value, parsedPid) || parsedPid > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max())) {
                return false;
            }

            outInfo.processId = static_cast<uint32_t>(parsedPid);
            foundPid = true;
        } else if (key == "processStartFileTime") {
            if (!TryParseUint64(value, outInfo.processStartFileTime)) {
                return false;
            }

            foundStartTime = true;
        } else if (key == "logFile") {
            logPathUtf8 = value;
        }
    }

    if (!foundPid || !foundStartTime || logPathUtf8.empty()) {
        return false;
    }

    outInfo.logFilePath = Utf8ToWide(logPathUtf8);
    return !outInfo.logFilePath.empty();
}

bool IsLiveLogInstance(const LogInstanceInfo& info) {
    if (info.processId == 0 || info.processStartFileTime == 0 || info.logFilePath.empty()) {
        return false;
    }

    uint64_t currentProcessStartFileTime = 0;
    return platform::GetProcessStartTicks(info.processId, currentProcessStartFileTime) &&
           currentProcessStartFileTime == info.processStartFileTime;
}

struct OwnerFileState {
    bool exists = false;
    bool live = false;
    bool stale = false;
    LogInstanceInfo instance;
};

OwnerFileState InspectOwnerFile(const std::wstring& ownerFilePath) {
    OwnerFileState state;
    state.exists = PathExists(ownerFilePath);
    if (!state.exists) {
        return state;
    }

    if (TryParseOwnerFile(ownerFilePath, state.instance)) {
        if (IsLiveLogInstance(state.instance)) {
            state.live = true;
            return state;
        }

        state.stale = true;
        return state;
    }

    uint64_t lastWrite = 0;
    if (!platform::GetFileWriteTicks(ownerFilePath, lastWrite)) {
        state.live = true;
        return state;
    }

    const uint64_t now = platform::GetSystemTicks();
    const uint64_t ageMs = now > lastWrite ? (now - lastWrite) / 10000u : 0;
    if (ageMs > kTransientOwnerGraceMs) {
        state.stale = true;
    } else {
        state.live = true;
    }

    return state;
}

std::vector<size_t> GatherKnownLatestLogSlots(const std::wstring& logsDirectory) {
    std::vector<size_t> slots;
    std::error_code error;
    if (!std::filesystem::exists(std::filesystem::path(logsDirectory), error)) {
        return slots;
    }

    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(logsDirectory), error)) {
        if (error) {
            break;
        }

        const std::wstring fileName = entry.path().filename().wstring();
        size_t slotIndex = 0;
        if (ParseLatestLogFilename(fileName, slotIndex) || ParseOwnerFileName(fileName, slotIndex)) {
            slots.push_back(slotIndex);
        }
    }

    std::sort(slots.begin(), slots.end());
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    return slots;
}

std::wstring MakeUniqueArchivedLogPath(const std::wstring& logsDirectory, const std::wstring& timestamp) {
    for (int counter = 0; counter < 1000; ++counter) {
        const std::wstring suffix = counter == 0 ? L"" : (L"_" + std::to_wstring(counter));
        const std::wstring archivedLogPath = platform::JoinPath(logsDirectory, timestamp + suffix + L".log");
        if (!PathExists(archivedLogPath) && !PathExists(archivedLogPath + L".gz")) {
            return archivedLogPath;
        }
    }

    return platform::JoinPath(logsDirectory, timestamp + L"_" + std::to_wstring(platform::GetTickMs()) + L".log");
}

std::wstring ArchiveLatestLogFile(const std::wstring& logsDirectory, const std::wstring& logFilePath) {
    if (!PathExists(logFilePath)) {
        return std::wstring();
    }

    const std::wstring archivedLogPath = MakeUniqueArchivedLogPath(logsDirectory, platform::GetFileWriteStamp(logFilePath));
    if (!platform::TryMovePath(logFilePath, archivedLogPath, false)) {
        return std::wstring();
    }

    return archivedLogPath;
}

void CleanupStaleLatestLogs(const std::wstring& logsDirectory) {
    for (const size_t slotIndex : GatherKnownLatestLogSlots(logsDirectory)) {
        const std::wstring logFilePath = platform::JoinPath(logsDirectory, BuildLatestLogFilename(slotIndex));
        const std::wstring ownerFilePath = BuildOwnerFilePath(logFilePath);
        const OwnerFileState ownerState = InspectOwnerFile(ownerFilePath);
        if (ownerState.live) {
            continue;
        }

        if (ownerState.exists) {
            platform::RemoveFile(ownerFilePath);
        }

        const std::wstring archivedLogPath = ArchiveLatestLogFile(logsDirectory, logFilePath);
        if (!archivedLogPath.empty()) {
            QueueArchivedLogCompression(archivedLogPath);
        }
    }
}

std::vector<LogInstanceInfo> EnumerateLiveLogInstances(const std::wstring& logsDirectory) {
    std::vector<LogInstanceInfo> instances;
    for (const size_t slotIndex : GatherKnownLatestLogSlots(logsDirectory)) {
        const std::wstring logFilePath = platform::JoinPath(logsDirectory, BuildLatestLogFilename(slotIndex));
        const OwnerFileState ownerState = InspectOwnerFile(BuildOwnerFilePath(logFilePath));
        if (!ownerState.live) {
            continue;
        }

        LogInstanceInfo info = ownerState.instance;
        if (info.logFilePath.empty()) {
            info.logFilePath = logFilePath;
        }
        instances.push_back(std::move(info));
    }

    std::sort(instances.begin(), instances.end(), [](const LogInstanceInfo& left, const LogInstanceInfo& right) {
        return left.logFilePath < right.logFilePath;
    });
    return instances;
}

std::string BuildOwnerFileContents(const LogSession& session) {
    return "pid=" + std::to_string(session.processId) + "\n" +
           "processStartFileTime=" + std::to_string(session.processStartFileTime) + "\n" +
           "logFile=" + WideToUtf8(session.logFilePath) + "\n";
}

std::string FormatLocalDateTimeForHeader() {
    const auto now = std::chrono::system_clock::now();
    const auto timeValue = std::chrono::system_clock::to_time_t(now);

    std::tm localTime{};
    platform::ToLocalTime(timeValue, localTime);

    std::ostringstream stream;
    stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S");
    return stream.str();
}
} // namespace

bool AcquireLatestLogSession(const std::wstring& logsDirectory, LogSession& outSession) {
    outSession = LogSession{};
    if (logsDirectory.empty()) {
        return false;
    }

    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(logsDirectory), error);
    if (error) {
        return false;
    }

    LogSession session;
    session.logsDirectory = logsDirectory;
    session.processId = platform::GetOwnProcessId();
    platform::GetProcessStartTicks(session.processId, session.processStartFileTime);

    CleanupStaleLatestLogs(logsDirectory);

    for (size_t slotIndex = 0; slotIndex < 1024; ++slotIndex) {
        session.slotIndex = slotIndex;
        session.logFilePath = platform::JoinPath(logsDirectory, BuildLatestLogFilename(slotIndex));
        session.ownerFilePath = BuildOwnerFilePath(session.logFilePath);

        const OwnerFileState ownerState = InspectOwnerFile(session.ownerFilePath);
        if (ownerState.live) {
            continue;
        }

        if (ownerState.exists) {
            platform::RemoveFile(session.ownerFilePath);

            const std::wstring archivedLogPath = ArchiveLatestLogFile(logsDirectory, session.logFilePath);
            if (!archivedLogPath.empty()) {
                QueueArchivedLogCompression(archivedLogPath);
            }
        } else if (PathExists(session.logFilePath)) {
            const std::wstring archivedLogPath = ArchiveLatestLogFile(logsDirectory, session.logFilePath);
            if (!archivedLogPath.empty()) {
                QueueArchivedLogCompression(archivedLogPath);
            }
        }

        if (!platform::CreateNewFile(session.ownerFilePath, BuildOwnerFileContents(session))) {
            continue;
        }

        session.otherOpenInstances.clear();
        for (const LogInstanceInfo& instance : EnumerateLiveLogInstances(logsDirectory)) {
            if (instance.processId == session.processId && instance.processStartFileTime == session.processStartFileTime &&
                instance.logFilePath == session.logFilePath) {
                continue;
            }

            session.otherOpenInstances.push_back(instance);
        }

        outSession = std::move(session);
        return true;
    }

    return false;
}

void ReleaseLatestLogSession(LogSession& session) {
    if (!session.ownerFilePath.empty()) {
        platform::RemoveFile(session.ownerFilePath);
    }

    session = LogSession{};
}

bool GetCurrentProcessLogFilePath(const std::wstring& logsDirectory, std::wstring& outLogFilePath) {
    outLogFilePath.clear();
    if (logsDirectory.empty()) {
        return false;
    }

    const uint32_t currentProcessId = platform::GetOwnProcessId();
    uint64_t currentProcessStartFileTime = 0;
    if (!platform::GetProcessStartTicks(currentProcessId, currentProcessStartFileTime)) {
        return false;
    }

    for (const LogInstanceInfo& instance : EnumerateLiveLogInstances(logsDirectory)) {
        if (instance.processId != currentProcessId || instance.processStartFileTime != currentProcessStartFileTime ||
            instance.logFilePath.empty()) {
            continue;
        }

        outLogFilePath = instance.logFilePath;
        return true;
    }

    return false;
}

std::string BuildLogSessionHeader(const LogSession& session) {
    std::ostringstream stream;
    stream << "========================================\n";
    stream << "Toolscreen log session\n";
    stream << "Started local time: " << FormatLocalDateTimeForHeader() << "\n";
    stream << "Process ID: " << session.processId << "\n";
    stream << "Process start FILETIME: " << session.processStartFileTime << "\n";
    stream << "Log file: " << WideToUtf8(session.logFilePath) << "\n";
    stream << "Other open instances at startup: " << session.otherOpenInstances.size() << "\n";
    if (session.otherOpenInstances.empty()) {
        stream << "  (none)\n";
    } else {
        for (const LogInstanceInfo& instance : session.otherOpenInstances) {
            stream << "  - pid=" << instance.processId << ", start=" << instance.processStartFileTime
                   << ", log=" << WideToUtf8(instance.logFilePath) << "\n";
        }
    }
    stream << "========================================\n\n";
    return stream.str();
}

// Uses a lock-free ring buffer for zero-contention log submission.
// A background thread writes to disk every 500ms.

struct LogEntry {
    std::atomic<bool> ready{ false };
    std::string formattedMessage;
};

// Lock-free ring buffer for log entries
static constexpr size_t LOG_BUFFER_SIZE = 8192;
static LogEntry g_logBuffer[LOG_BUFFER_SIZE];
static std::atomic<size_t> g_logClaimIndex{ 0 };
static std::atomic<size_t> g_logReadIndex{ 0 };
static std::mutex g_logArchiveQueueMutex;
static std::vector<std::wstring> g_pendingLogArchives;

// Background writer thread
static std::thread& g_logThread = *new std::thread; // never destroyed, see g_monitorThread
static std::atomic<bool> g_logThreadRunning{ false };

static void LogThreadMain();
static void WriteLogsToFile(int lockTimeoutMs = -1);

static void ProcessPendingLogArchives() {
    std::vector<std::wstring> pendingArchives;
    {
        std::lock_guard<std::mutex> lock(g_logArchiveQueueMutex);
        if (g_pendingLogArchives.empty()) return;
        pendingArchives.swap(g_pendingLogArchives);
    }

    for (const std::wstring& archiveSrc : pendingArchives) {
        const std::wstring gzPath = archiveSrc + L".gz";
        if (CompressFileToGzip(archiveSrc, gzPath)) {
            platform::RemoveFile(archiveSrc);
        }
    }
}

void QueueArchivedLogCompression(const std::wstring& archivedLogPath) {
    if (archivedLogPath.empty()) return;

    std::lock_guard<std::mutex> lock(g_logArchiveQueueMutex);
    g_pendingLogArchives.push_back(archivedLogPath);
}

void ProcessQueuedArchivedLogCompressions() { ProcessPendingLogArchives(); }

void StartLogThread() {
    if (g_logThreadRunning.load()) return;
    g_logThreadRunning.store(true);
    g_logThread = std::thread(LogThreadMain);
}

void StopLogThread() {
    if (g_logThreadRunning.load()) {
        g_logThreadRunning.store(false);
        if (g_logThread.joinable()) { g_logThread.join(); }
    }

    FlushLogs();
    ProcessQueuedArchivedLogCompressions();
}

static void LogThreadMain() {
    while (g_logThreadRunning.load()) {
        WriteLogsToFile();
        ProcessPendingLogArchives();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    ProcessPendingLogArchives();
}

// Internal: Write all pending log entries to file (called by background thread or FlushLogs).
// With a lock timeout, gives up (leaving entries queued) instead of waiting longer for the file lock.
static void WriteLogsToFile(int lockTimeoutMs) {
    if (g_logReadIndex.load(std::memory_order_relaxed) == g_logClaimIndex.load(std::memory_order_acquire)) return;

    // Lock only during actual file I/O (not during Log() calls)
    std::unique_lock<std::mutex> lock(g_logFileMutex, std::defer_lock);
    if (lockTimeoutMs < 0) {
        lock.lock();
    } else {
        const uint64_t deadline = platform::GetTickMs() + static_cast<uint64_t>(lockTimeoutMs);
        while (!lock.try_lock()) {
            if (platform::GetTickMs() >= deadline) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    if (!logFile.is_open()) return;

    // Another thread may have written entries while this one waited for the lock.
    size_t readPos = g_logReadIndex.load(std::memory_order_relaxed);
    const size_t claimPos = g_logClaimIndex.load(std::memory_order_acquire);

    while (readPos != claimPos) {
        LogEntry& entry = g_logBuffer[readPos % LOG_BUFFER_SIZE];

        // Use relaxed load in tight loop, acquire synchronizes with writer's release
        if (!entry.ready.load(std::memory_order_acquire)) {
            break;
        }

        logFile << entry.formattedMessage << std::endl;

        entry.ready.store(false, std::memory_order_relaxed);

        readPos = (readPos + 1) % LOG_BUFFER_SIZE;
    }

    logFile.flush();
    g_logReadIndex.store(readPos, std::memory_order_release);
}

void FlushLogs() { WriteLogsToFile(); }

// For crash handlers and process exit, where the thread holding the log file lock may have been terminated:
// an SRW-lock-backed std::mutex owned by a dead thread is never released, so never wait on it indefinitely.
void FlushLogsBestEffort(int lockTimeoutMs) { WriteLogsToFile(lockTimeoutMs); }

static void SubmitLogLine(std::string formatted);

// "init" lines from before the config is loaded. Until then nobody knows whether debug.logInit is on.
static std::mutex g_heldInitLinesMutex;
static std::vector<std::string> g_heldInitLines;
static std::atomic<bool> g_holdInitLines{ true };

static bool HoldInitLine(const std::string& message) {
    constexpr size_t kMaxHeldLines = 200;
    // Without the lock first: at process exit a thread that Windows ended may still own it.
    if (!g_holdInitLines) return false;
    std::lock_guard<std::mutex> lock(g_heldInitLinesMutex);
    if (!g_holdInitLines) return false;
    if (g_heldInitLines.size() < kMaxHeldLines) { g_heldInitLines.push_back("[" + GetTimestamp() + "] " + message); }
    return true;
}

void ReleaseHeldInitLines(bool write) {
    std::vector<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(g_heldInitLinesMutex);
        g_holdInitLines = false;
        lines.swap(g_heldInitLines);
    }
    if (!write) return;
    for (std::string& line : lines) { SubmitLogLine(std::move(line)); }
}

void LogLastHeldInitLine() {
    std::string line;
    {
        std::lock_guard<std::mutex> lock(g_heldInitLinesMutex);
        if (g_heldInitLines.empty()) return;
        line = std::move(g_heldInitLines.back());
        g_heldInitLines.pop_back();
    }
    SubmitLogLine(SanitizePathForDisplay(line));
}

#ifdef TOOLSCREEN_GUI_INTEGRATION_TESTS
void HoldInitLinesForTest() {
    std::lock_guard<std::mutex> lock(g_heldInitLinesMutex);
    g_heldInitLines.clear();
    g_holdInitLines = true;
}
#endif

void LogCategory(const char* category, const std::string& message) {
    if (strcmp(category, "init") == 0 && HoldInitLine(message)) return;

    bool enabled = false;
    if (strcmp(category, "mode_switch") == 0)
        enabled = g_config.debug.logModeSwitch;
    else if (strcmp(category, "animation") == 0)
        enabled = g_config.debug.logAnimation;
    else if (strcmp(category, "hotkey") == 0)
        enabled = g_config.debug.logHotkey;
    else if (strcmp(category, "obs") == 0)
        enabled = g_config.debug.logObs;
    else if (strcmp(category, "window_overlay") == 0)
        enabled = g_config.debug.logWindowOverlay;
    else if (strcmp(category, "browser_overlay") == 0)
        enabled = g_config.debug.logBrowserOverlay;
    else if (strcmp(category, "ninjabrain") == 0)
        enabled = g_config.debug.logNinjabrain;
    else if (strcmp(category, "file_monitor") == 0)
        enabled = g_config.debug.logFileMonitor;
    else if (strcmp(category, "image_monitor") == 0)
        enabled = g_config.debug.logImageMonitor;
    else if (strcmp(category, "performance") == 0)
        enabled = g_config.debug.logPerformance;
    else if (strcmp(category, "texture_ops") == 0)
        enabled = g_config.debug.logTextureOps;
    else if (strcmp(category, "gui") == 0)
        enabled = g_config.debug.logGui;
    else if (strcmp(category, "init") == 0)
        enabled = g_config.debug.logInit;
    else if (strcmp(category, "cursor_textures") == 0)
        enabled = g_config.debug.logCursorTextures;
    else if (strcmp(category, "hookchain") == 0)
        enabled = true;

    if (!enabled) return;
    Log(message);
}

// True lock-free log submission using two-phase commit:
// 1. Atomically claim a slot with CAS on g_logClaimIndex
static void SubmitLogLine(std::string formatted) {
    // Atomically claim a slot using CAS loop
    size_t claimPos, nextClaimPos;
    do {
        claimPos = g_logClaimIndex.load(std::memory_order_relaxed);
        nextClaimPos = (claimPos + 1) % LOG_BUFFER_SIZE;

        if (nextClaimPos == g_logReadIndex.load(std::memory_order_acquire)) {
            // Buffer full - drop this message (better than blocking)
            return;
        }
        // Try to atomically claim this slot by advancing claimIndex
    } while (!g_logClaimIndex.compare_exchange_weak(claimPos, nextClaimPos, std::memory_order_acq_rel, std::memory_order_relaxed));

    LogEntry& entry = g_logBuffer[claimPos % LOG_BUFFER_SIZE];
    entry.formattedMessage = std::move(formatted);

    // Mark slot as ready (release ensures data write is visible before ready flag)
    entry.ready.store(true, std::memory_order_release);
}

void Log(const std::string& message) { SubmitLogLine("[" + GetTimestamp() + "] " + message); }

void Log(const std::wstring& message) { Log(WideToUtf8(message)); }

#include "common/path_sanitize.inl"

void LogException(const std::string& context, const std::exception& e) {
    std::stringstream ss;
    ss << "EXCEPTION in " << context << ": " << e.what();
    Log(ss.str());
}

// Async version - fire and forget, no blocking
void WriteCurrentModeToFile(const std::string& modeId) {
    if (g_modeFilePath.empty()) return;

    static std::mutex latestMutex;
    static std::mutex writeMutex;
    static std::string latestModeId;
    static std::wstring latestFilePath;
    {
        std::lock_guard<std::mutex> lock(latestMutex);
        latestModeId = modeId;
        latestFilePath = g_modeFilePath;
    }

    // Fire-and-forget async write - never blocks the calling thread
    // NOTE: Do NOT use PROFILE_SCOPE inside short-lived detached threads; the
    // extra per-thread profiling buffer is unnecessary for this tiny write.
    std::thread([]() {
        // Each thread writes the newest mode, so quick switches cannot leave an older one in the file.
        std::lock_guard<std::mutex> writeLock(writeMutex);
        std::string modeIdCopy;
        std::wstring filePathCopy;
        {
            std::lock_guard<std::mutex> lock(latestMutex);
            modeIdCopy = latestModeId;
            filePathCopy = latestFilePath;
        }
        // Open via std::filesystem::path so wide Win32 APIs are used.
        std::ofstream modeFile(std::filesystem::path(filePathCopy), std::ios_base::out | std::ios_base::trunc);
        if (modeFile.is_open()) {
            modeFile << modeIdCopy;
            modeFile.close();
        }
    }).detach();
}

bool SwitchToMode(const std::string& newModeId, const std::string& source, bool forceCut) {
    PROFILE_SCOPE_CAT("Mode Switch", "Mode Management");

    LogCategory("mode_switch", "[MODE_SWITCH] Entry: Attempting to switch to '" + newModeId + "' from source: " + source);

    if (newModeId.empty()) {
        Log("ERROR: Attempted to switch to empty mode ID");
        return false;
    }

    // A shared hotkey can target a mode that only another profile has.
    if (const auto snapshot = GetConfigSnapshot(); snapshot && !EqualsIgnoreCase(newModeId, snapshot->defaultMode) &&
                                                   !GetModeFromSnapshot(*snapshot, newModeId)) {
        Log("Ignored switch to mode '" + newModeId + "': the active profile does not have it.");
        return false;
    }

    ClearTempSensitivityOverride();

    if (!IsResolutionChangeSupported(g_gameVersion)) {
        std::ostringstream oss;
        oss << "Mode switching disabled: Minecraft version ";
        if (g_gameVersion.valid) {
            oss << g_gameVersion.major << "." << g_gameVersion.minor << "." << g_gameVersion.patch;
        } else {
            oss << "unknown";
        }
        oss << " does not support resolution changes (requires 1.13+)";
        Log(oss.str());
        return false;
    }

    std::string currentMode;

    LogCategory("mode_switch", "[MODE_SWITCH] Acquiring g_modeIdMutex...");
    // Keep the mode ID publication serialized with StartModeTransition so render readers
    // never observe the new mode before the transition snapshot is ready.
    std::unique_lock<std::mutex> modeLock(g_modeIdMutex);
    LogCategory("mode_switch", "[MODE_SWITCH] g_modeIdMutex acquired");
    currentMode = g_currentModeId;

    if (EqualsIgnoreCase(currentMode, newModeId)) {
        Log("Mode switch to '" + newModeId + "' requested, but already in that mode.");
        return false;
    }

    std::string logMessage = "[MODE] Switching from '" + currentMode + "' to '" + newModeId + "'";
    if (!source.empty()) { logMessage += " (source: " + source + ")"; }
    LogCategory("mode_switch", logMessage);

    int fromWidth = 0, fromHeight = 0, fromX = 0, fromY = 0;
    int toWidth = 0, toHeight = 0, toX = 0, toY = 0;
    const int fullW = GetCachedWindowWidth();
    const int fullH = GetCachedWindowHeight();

    // Variable to store target mode config (copied to avoid holding lock)
    ModeConfig toModeCopy;

    bool useAnimatedPosition = false;
    float distanceRatio = 1.0f;
    {
        std::lock_guard<std::mutex> transitionLock(g_modeTransitionMutex);
        if (g_modeTransition.active && g_modeTransition.gameTransition == GameTransitionType::Bounce) {
            fromWidth = g_modeTransition.currentWidth;
            fromHeight = g_modeTransition.currentHeight;
            fromX = g_modeTransition.currentX;
            fromY = g_modeTransition.currentY;
            useAnimatedPosition = true;

            const double origDeltaW = std::abs(static_cast<double>(g_modeTransition.toWidth) - g_modeTransition.fromWidth);
            const double origDeltaH = std::abs(static_cast<double>(g_modeTransition.toHeight) - g_modeTransition.fromHeight);
            const double origDeltaX = std::abs(static_cast<double>(g_modeTransition.toX) - g_modeTransition.fromX);
            const double origDeltaY = std::abs(static_cast<double>(g_modeTransition.toY) - g_modeTransition.fromY);
            const double origDistance = std::sqrt(origDeltaW * origDeltaW + origDeltaH * origDeltaH +
                                                  origDeltaX * origDeltaX + origDeltaY * origDeltaY);

            if (origDistance > 0) {
            }

            LogCategory("mode_switch",
                        "[MODE_SWITCH] Active transition detected - using current animated position: " + std::to_string(fromWidth) + "x" +
                            std::to_string(fromHeight) + " at " + std::to_string(fromX) + "," + std::to_string(fromY));
        }
    }

    {
        std::vector<std::string> mirrorsToInvalidate;

        // Use config snapshot for thread-safe mode lookup (SwitchToMode is called from multiple threads)
        auto modeSnap = GetConfigSnapshot();
        const ModeConfig* fromMode = modeSnap ? GetModeFromSnapshot(*modeSnap, currentMode) : nullptr;
        const ModeConfig* toMode = modeSnap ? GetModeFromSnapshot(*modeSnap, newModeId) : nullptr;

        const bool preserveEyeZoomSourceMirrorsForSlideOut =
            fromMode && EqualsIgnoreCase(fromMode->id, "EyeZoom") && modeSnap && modeSnap->eyezoom.slideMirrorsIn && !forceCut;
        const bool preserveModeSourceMirrorsForSlideOut = fromMode && fromMode->slideMirrorsIn && !forceCut;
        const bool preserveSourceOnlyMirrorsForSlideOut =
            preserveEyeZoomSourceMirrorsForSlideOut || preserveModeSourceMirrorsForSlideOut;

        if (!preserveSourceOnlyMirrorsForSlideOut && modeSnap && fromMode && toMode && !EqualsIgnoreCase(fromMode->id, toMode->id)) {
            std::unordered_set<std::string> fromMirrorIds;
            std::unordered_set<std::string> toMirrorIds;
            if (fromMode) { CollectModeMirrorIds(*modeSnap, *fromMode, fromMirrorIds); }
            if (toMode) { CollectModeMirrorIds(*modeSnap, *toMode, toMirrorIds); }

            mirrorsToInvalidate.reserve(fromMirrorIds.size());
            for (const auto& mirrorId : fromMirrorIds) {
                if (toMirrorIds.find(mirrorId) == toMirrorIds.end()) { mirrorsToInvalidate.push_back(mirrorId); }
            }
        }

        if (!mirrorsToInvalidate.empty()) { InvalidateMirrorTextureCaches(mirrorsToInvalidate); }

        if (!useAnimatedPosition) {
            if (fromMode) {
                if (fromMode->stretch.enabled) {
                    if (EqualsIgnoreCase(fromMode->id, "Fullscreen")) {
                        fromWidth = fullW;
                        fromHeight = fullH;
                        fromX = 0;
                        fromY = 0;
                    } else {
                        fromWidth = fromMode->stretch.width;
                        fromHeight = fromMode->stretch.height;
                        fromX = fromMode->stretch.x;
                        fromY = fromMode->stretch.y;
                    }
                } else {
                    fromWidth = fromMode->width;
                    fromHeight = fromMode->height;
                    fromX = GetCenteredAxisOffset(fullW, fromWidth);
                    fromY = GetCenteredAxisOffset(fullH, fromHeight);
                }
            } else {
                fromWidth = fullW;
                fromHeight = fullH;
                fromX = 0;
                fromY = 0;
            }
        }

        if (toMode) {
            if (toMode->stretch.enabled) {
                if (EqualsIgnoreCase(toMode->id, "Fullscreen")) {
                    toWidth = fullW;
                    toHeight = fullH;
                    toX = 0;
                    toY = 0;
                } else {
                    toWidth = toMode->stretch.width;
                    toHeight = toMode->stretch.height;
                    toX = toMode->stretch.x;
                    toY = toMode->stretch.y;
                }
            } else {
                toWidth = toMode->width;
                toHeight = toMode->height;
                toX = GetCenteredAxisOffset(fullW, toWidth);
                toY = GetCenteredAxisOffset(fullH, toHeight);
            }

            toModeCopy = *toMode;
        } else {
            toWidth = fullW;
            toHeight = fullH;
            toX = 0;
            toY = 0;
            toModeCopy.id = newModeId;
            toModeCopy.width = fullW;
            toModeCopy.height = fullH;
            toModeCopy.gameTransition = GameTransitionType::Cut;
            toModeCopy.overlayTransition = OverlayTransitionType::Cut;
            toModeCopy.backgroundTransition = BackgroundTransitionType::Cut;
        }
        LogCategory("mode_switch", "[MODE_SWITCH] Mode dimensions calculated - from: " + std::to_string(fromWidth) + "x" +
                                       std::to_string(fromHeight) + ", to: " + std::to_string(toWidth) + "x" + std::to_string(toHeight));
    }

    if (useAnimatedPosition && toModeCopy.gameTransition == GameTransitionType::Bounce) {
        const double newDeltaW = std::abs(static_cast<double>(toWidth) - fromWidth);
        const double newDeltaH = std::abs(static_cast<double>(toHeight) - fromHeight);
        const double newDeltaX = std::abs(static_cast<double>(toX) - fromX);
        const double newDeltaY = std::abs(static_cast<double>(toY) - fromY);
        const double newDistance = std::sqrt(newDeltaW * newDeltaW + newDeltaH * newDeltaH +
                                             newDeltaX * newDeltaX + newDeltaY * newDeltaY);

        // Use snapshot for thread-safe lookup (reuse modeSnap if still valid, else re-acquire)
        auto distSnap = GetConfigSnapshot();
        const ModeConfig* targetMode = distSnap ? GetModeFromSnapshot(*distSnap, newModeId) : nullptr;
        if (targetMode) {
            int refFromW = fullW, refFromH = fullH, refFromX = 0, refFromY = 0;
            int refToW = toWidth, refToH = toHeight, refToX = toX, refToY = toY;

            const double fullDeltaW = std::abs(static_cast<double>(refToW) - refFromW);
            const double fullDeltaH = std::abs(static_cast<double>(refToH) - refFromH);
            const double fullDeltaX = std::abs(static_cast<double>(refToX) - refFromX);
            const double fullDeltaY = std::abs(static_cast<double>(refToY) - refFromY);
            const double fullDistance = std::sqrt(fullDeltaW * fullDeltaW + fullDeltaH * fullDeltaH +
                                                  fullDeltaX * fullDeltaX + fullDeltaY * fullDeltaY);

            if (fullDistance > 0) {
                distanceRatio = static_cast<float>(newDistance / fullDistance);
                distanceRatio = (std::max)(0.1f, (std::min)(1.0f, distanceRatio));

                int originalDuration = toModeCopy.transitionDurationMs;
                toModeCopy.transitionDurationMs = static_cast<int>(originalDuration * distanceRatio);

                LogCategory("mode_switch",
                            "[MODE_SWITCH] Mid-animation reversal: scaling duration from " + std::to_string(originalDuration) + "ms to " +
                                std::to_string(toModeCopy.transitionDurationMs) + "ms (ratio: " + std::to_string(distanceRatio) + ")");
            }
        }
    }

    if (forceCut) {
        toModeCopy.gameTransition = GameTransitionType::Cut;
        toModeCopy.overlayTransition = OverlayTransitionType::Cut;
        toModeCopy.backgroundTransition = BackgroundTransitionType::Cut;
    }

    LogCategory("mode_switch",
                "[MODE_SWITCH] Calling StartModeTransition with Game:" + GameTransitionTypeToString(toModeCopy.gameTransition) +
                    ", Overlay:" + OverlayTransitionTypeToString(toModeCopy.overlayTransition) +
                    ", Bg:" + BackgroundTransitionTypeToString(toModeCopy.backgroundTransition));
    // The next real game glViewport after a mode switch must republish the live source size.
    // Until then, input translation should resolve from the new mode snapshot instead of the prior mode's viewport.
    InvalidateLatestGameViewportSize();
    StartModeTransition(currentMode, newModeId, fromWidth, fromHeight, fromX, fromY, toWidth, toHeight, toX, toY, toModeCopy);
    LogCategory("mode_switch", "[MODE_SWITCH] StartModeTransition completed");

    g_currentModeId = newModeId;
    PublishCurrentModeIdBuffer(newModeId);
    LogCategory("mode_switch", "[MODE_SWITCH] Published new active mode after transition setup: " + newModeId);

    // The window thread replaces this size with that of the published mode, so post it only after publishing the new one.
    const int wmWidth = toModeCopy.width > 0 ? toModeCopy.width : toWidth;
    const int wmHeight = toModeCopy.height > 0 ? toModeCopy.height : toHeight;
    if (platform::RequestGameResize(platform::GetGameWindow(), wmWidth, wmHeight, "mode_transition:start")) {
        LogCategory("animation", std::string("[ANIMATION] ") + platform::GetLogNames().windowResize + " sent immediately: " + std::to_string(wmWidth) + "x" +
                                     std::to_string(wmHeight));
    }

    modeLock.unlock();
    LogCategory("mode_switch", "[MODE_SWITCH] g_modeIdMutex released");

    // Async file write OUTSIDE the mutex - never blocks
    WriteCurrentModeToFile(newModeId);

    return true;
}

bool GetMonitorSizeForWindow(platform::WindowHandle window, int& outW, int& outH) {
    ScreenRect r;
    if (!platform::GetDisplayRect(window, r)) { return false; }
    outW = (r.right - r.left);
    outH = (r.bottom - r.top);
    return (outW > 0 && outH > 0);
}

#if defined(TOOLSCREEN_GUI_INTEGRATION_TESTS)
namespace {
std::atomic<int> s_testCursorVisibilityOverride{ -1 };
}

void SetCursorVisibilityOverrideForTests(bool enabled, bool visible) {
    s_testCursorVisibilityOverride.store(enabled ? (visible ? 1 : 0) : -1,
                                         std::memory_order_release);
}
#endif

bool IsCursorVisible() {
#if defined(TOOLSCREEN_GUI_INTEGRATION_TESTS)
    const int testOverride =
        s_testCursorVisibilityOverride.load(std::memory_order_acquire);
    if (testOverride >= 0) { return testOverride != 0; }
#endif
    return platform::IsSystemCursorShown();
}

bool IsGameCursorFree() {
    if (IsCursorVisible()) { return true; }
    // SDL3 only: other versions hide the cursor when they grab it and at no other time.
    return g_lastSdlCursorWindow.load(std::memory_order_acquire) != nullptr && !g_nativeCursorGrabbed.load(std::memory_order_acquire);
}

bool IsHardcodedMode(const std::string& id) {
    return EqualsIgnoreCase(id, "Fullscreen") || EqualsIgnoreCase(id, "EyeZoom") || EqualsIgnoreCase(id, "Preemptive") ||
           EqualsIgnoreCase(id, "Thin") || EqualsIgnoreCase(id, "Wide");
}

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) { return false; }

    return std::equal(a.begin(), a.end(), b.begin(), [](unsigned char a, unsigned char b) {
        return std::tolower(a) == std::tolower(b);
    });
}

std::string ModeSourceTypeToString(ModeSourceType type) {
    switch (type) {
    case ModeSourceType::Mirror:
        return "mirror";
    case ModeSourceType::MirrorGroup:
        return "mirrorGroup";
    case ModeSourceType::Image:
        return "image";
    case ModeSourceType::WindowOverlay:
        return "windowOverlay";
    case ModeSourceType::BrowserOverlay:
        return "browserOverlay";
    default:
        return "mirror";
    }
}

ModeSourceType StringToModeSourceType(const std::string& value) {
    if (EqualsIgnoreCase(value, "mirror")) return ModeSourceType::Mirror;
    if (EqualsIgnoreCase(value, "mirrorGroup") || EqualsIgnoreCase(value, "group")) return ModeSourceType::MirrorGroup;
    if (EqualsIgnoreCase(value, "image")) return ModeSourceType::Image;
    if (EqualsIgnoreCase(value, "windowOverlay") || EqualsIgnoreCase(value, "window")) return ModeSourceType::WindowOverlay;
    if (EqualsIgnoreCase(value, "browserOverlay") || EqualsIgnoreCase(value, "browser")) return ModeSourceType::BrowserOverlay;
    return ModeSourceType::Mirror;
}

static void AppendModeSources(std::vector<ModeSourceRef>& outSources, ModeSourceType type, const std::vector<std::string>& ids) {
    outSources.reserve(outSources.size() + ids.size());
    for (const auto& id : ids) {
        if (id.empty()) continue;
        outSources.push_back({ type, id });
    }
}

std::vector<ModeSourceRef> BuildModeSourcesFromLegacyLists(const std::vector<std::string>& mirrorIds,
                                                           const std::vector<std::string>& mirrorGroupIds,
                                                           const std::vector<std::string>& imageIds,
                                                           const std::vector<std::string>& windowOverlayIds,
                                                           const std::vector<std::string>& browserOverlayIds) {
    std::vector<ModeSourceRef> rebuiltSources;
    rebuiltSources.reserve(mirrorIds.size() + mirrorGroupIds.size() + imageIds.size() + windowOverlayIds.size() +
                           browserOverlayIds.size());
    AppendModeSources(rebuiltSources, ModeSourceType::Mirror, mirrorIds);
    AppendModeSources(rebuiltSources, ModeSourceType::MirrorGroup, mirrorGroupIds);
    AppendModeSources(rebuiltSources, ModeSourceType::Image, imageIds);
    AppendModeSources(rebuiltSources, ModeSourceType::WindowOverlay, windowOverlayIds);
    AppendModeSources(rebuiltSources, ModeSourceType::BrowserOverlay, browserOverlayIds);
    return rebuiltSources;
}

bool ModeHasSource(const ModeConfig& mode, ModeSourceType type, const std::string& id) {
    return std::any_of(mode.sources.begin(), mode.sources.end(), [&](const ModeSourceRef& source) {
        return source.type == type && source.id == id;
    });
}

bool AddModeSource(ModeConfig& mode, ModeSourceType type, const std::string& id) {
    if (id.empty() || ModeHasSource(mode, type, id)) { return false; }
    mode.sources.push_back({ type, id });
    return true;
}

bool RemoveModeSource(ModeConfig& mode, ModeSourceType type, const std::string& id) {
    auto it = std::find_if(mode.sources.begin(), mode.sources.end(), [&](const ModeSourceRef& source) {
        return source.type == type && source.id == id;
    });
    if (it == mode.sources.end()) { return false; }
    mode.sources.erase(it);
    return true;
}

size_t RemoveAllModeSources(ModeConfig& mode, ModeSourceType type, const std::string& id) {
    const size_t originalSize = mode.sources.size();
    mode.sources.erase(std::remove_if(mode.sources.begin(), mode.sources.end(), [&](const ModeSourceRef& source) {
                           return source.type == type && source.id == id;
                       }),
                       mode.sources.end());
    return originalSize - mode.sources.size();
}

bool RenameModeSource(ModeConfig& mode, ModeSourceType type, const std::string& oldId, const std::string& newId) {
    bool changed = false;
    for (auto& source : mode.sources) {
        if (source.type == type && source.id == oldId) {
            source.id = newId;
            changed = true;
        }
    }
    return changed;
}

bool MoveModeSource(ModeConfig& mode, size_t fromIndex, size_t toIndex) {
    if (fromIndex >= mode.sources.size() || toIndex >= mode.sources.size() || fromIndex == toIndex) { return false; }

    ModeSourceRef movedSource = mode.sources[fromIndex];
    mode.sources.erase(mode.sources.begin() + static_cast<std::ptrdiff_t>(fromIndex));
    mode.sources.insert(mode.sources.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(movedSource));
    return true;
}

void CollectModeMirrorIds(const Config& config, const ModeConfig& mode, std::unordered_set<std::string>& outMirrorIds) {
    for (const auto& source : mode.sources) {
        if (source.id.empty()) continue;

        if (source.type == ModeSourceType::Mirror) {
            outMirrorIds.insert(source.id);
            continue;
        }

        if (source.type != ModeSourceType::MirrorGroup) { continue; }

        for (const auto& group : config.mirrorGroups) {
            if (group.name != source.id) continue;
            for (const auto& item : group.mirrors) {
                if (!item.enabled || item.mirrorId.empty()) continue;
                outMirrorIds.insert(item.mirrorId);
            }
            break;
        }
    }
}

void CollectModeOrderedMirrorIds(const Config& config, const ModeConfig& mode, std::vector<std::string>& outMirrorIds) {
    std::unordered_set<std::string> seenMirrorIds;
    const size_t estimatedSourceCount = mode.sources.size();
    seenMirrorIds.reserve(estimatedSourceCount * 2 + 4);

    for (const auto& source : mode.sources) {
        if (source.id.empty()) continue;

        if (source.type == ModeSourceType::Mirror) {
            if (seenMirrorIds.insert(source.id).second) { outMirrorIds.push_back(source.id); }
            continue;
        }

        if (source.type != ModeSourceType::MirrorGroup) { continue; }

        for (const auto& group : config.mirrorGroups) {
            if (group.name != source.id) continue;
            for (const auto& item : group.mirrors) {
                if (!item.enabled || item.mirrorId.empty()) continue;
                if (seenMirrorIds.insert(item.mirrorId).second) { outMirrorIds.push_back(item.mirrorId); }
            }
            break;
        }
    }
}

// Internal version - requires g_configMutex to already be held
const ModeConfig* GetMode_Internal(const std::string& id) {
    for (const auto& mode : g_config.modes) {
        if (EqualsIgnoreCase(mode.id, id)) return &mode;
    }
    return nullptr;
}

const ModeConfig* GetMode(const std::string& id) { return GetMode_Internal(id); }

ModeConfig* GetModeMutable(const std::string& id) {
    for (auto& mode : g_config.modes) {
        if (EqualsIgnoreCase(mode.id, id)) return &mode;
    }
    return nullptr;
}

MirrorConfig* GetMutableMirror(const std::string& name) {
    for (auto& mirror : g_config.mirrors) {
        if (mirror.name == name) return &mirror;
    }
    return nullptr;
}

const ModeConfig* GetModeFromSnapshot(const Config& config, const std::string& id) {
    for (const auto& mode : config.modes) {
        if (EqualsIgnoreCase(mode.id, id)) return &mode;
    }
    return nullptr;
}

const ModeConfig* GetModeFromSnapshotOrFallback(const Config& config, const std::string& id, std::string* resolvedId) {
    if (const ModeConfig* mode = GetModeFromSnapshot(config, id)) {
        if (resolvedId) {
            *resolvedId = mode->id;
        }
        return mode;
    }

    if (!config.defaultMode.empty()) {
        if (const ModeConfig* defaultMode = GetModeFromSnapshot(config, config.defaultMode)) {
            if (resolvedId) {
                *resolvedId = defaultMode->id;
            }
            return defaultMode;
        }
    }

    if (!config.modes.empty()) {
        if (resolvedId) {
            *resolvedId = config.modes.front().id;
        }
        return &config.modes.front();
    }

    if (resolvedId) {
        resolvedId->clear();
    }
    return nullptr;
}

const MirrorConfig* GetMirrorFromSnapshot(const Config& config, const std::string& name) {
    for (const auto& mirror : config.mirrors) {
        if (mirror.name == name) return &mirror;
    }
    return nullptr;
}

bool isWallTitleOrWaiting(const std::string& state) {
    return state == "wall" || state == "title" || state == "waiting" || state.rfind("generating", 0) == 0;
}

// Uses config snapshot for thread-safe mode lookup + lock-free mode ID
ModeViewportInfo GetCurrentModeViewport_Internal() {
    ModeViewportInfo info;
    // Lock-free read of current mode ID from double-buffer
    std::string modeId = GetPublishedCurrentModeId();

    // Use snapshot for thread-safe mode config lookup (called from multiple threads)
    auto vpSnap = GetConfigSnapshot();
    const ModeConfig* mode = vpSnap ? GetModeFromSnapshotOrFallback(*vpSnap, modeId) : nullptr;
    if (!mode) {
        return info;
    }

    info.valid = true;
    info.x = 0;
    info.y = 0;
    info.width = mode->width;
    info.height = mode->height;

    int screenW = GetCachedWindowWidth();
    int screenH = GetCachedWindowHeight();

    info.stretchEnabled = mode->stretch.enabled;
    if (mode->stretch.enabled) {
        if (EqualsIgnoreCase(mode->id, "Fullscreen")) {
            info.stretchX = 0;
            info.stretchY = 0;
            info.stretchWidth = screenW;
            info.stretchHeight = screenH;
        } else {
            info.stretchX = mode->stretch.x;
            info.stretchY = mode->stretch.y;
            info.stretchWidth = mode->stretch.width;
            info.stretchHeight = mode->stretch.height;
        }
    } else {
        info.stretchX = GetCenteredAxisOffset(screenW, mode->width);
        info.stretchY = GetCenteredAxisOffset(screenH, mode->height);
        info.stretchWidth = mode->width;
        info.stretchHeight = mode->height;
    }

    return info;
}

ModeViewportInfo GetCurrentModeViewport() {
    // Lock-free - just calls internal version which uses double-buffered mode ID
    return GetCurrentModeViewport_Internal();
}

// Numbers the image loads, so a slow older decode cannot replace a newer one. Guarded by g_decodedImagesMutex.
static uint64_t s_imageLoadCount = 0;
static uint64_t s_cancelledImageLoads = 0; // Loads up to this number are dropped.
// Never freed, because a load can still be running at exit.
static auto& s_newestDecodedImages = *new std::map<std::pair<DecodedImageData::Type, std::string>, uint64_t>();

template <typename Predicate> static void DropQueuedImages(Predicate matches) {
    std::erase_if(g_decodedImagesQueue, [&](DecodedImageData& decoded) {
        // Bundled images have no request number and stay.
        if (decoded.request == 0 || !matches(decoded)) return false;
        if (decoded.data) { stbi_image_free(decoded.data); }
        return true;
    });
}

void CancelImageLoad(DecodedImageData::Type type, const std::string& id) {
    std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
    s_newestDecodedImages[{ type, id }] = s_imageLoadCount;
    DropQueuedImages([&](const DecodedImageData& decoded) { return decoded.type == type && decoded.id == id; });
}

void CancelAllImageLoads() {
    std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
    s_cancelledImageLoads = s_imageLoadCount;
    s_newestDecodedImages.clear();
    DropQueuedImages([](const DecodedImageData&) { return true; });
}

void LoadImageAsync(DecodedImageData::Type type, std::string id, std::string path, const std::wstring& toolscreenPath) {
    PROFILE_SCOPE_CAT("Async Image Load", "IO Operations");
    if (path.empty()) {
        Log("Skipping image load for '" + id + "' due to empty path.");
        return;
    }

    const int videoCacheBudgetMiB = g_config.debug.videoCacheBudgetMiB;
    const size_t videoCacheBudgetBytes = GetConfiguredVideoCacheBudgetBytes(videoCacheBudgetMiB);
    uint64_t request = 0;
    {
        std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
        request = ++s_imageLoadCount;
    }

    std::thread([type, request, id, path, toolscreenPath, videoCacheBudgetMiB, videoCacheBudgetBytes]() {
        const auto logCompleted = [&]() { LogCategory("image_monitor", "Image load thread for '" + id + "' has completed."); };
        const bool finished = platform::RunGuarded("ImageLoadThread for '" + id + "'", [&]() {
            stbi_set_flip_vertically_on_load_thread(1);

            LogCategory("image_monitor", "Started thread for loading image '" + id + "' from path '" + path + "'");
            try {
                if (g_isShuttingDown.load()) { return; }

                const std::wstring final_path = platform::ResolveConfiguredPath(toolscreenPath, Utf8ToWide(path));
                std::string path_utf8 = WideToUtf8(final_path);

                const VisualMediaKind mediaKind = DetectVisualMediaKindFromPath(path);
                const bool isGif = mediaKind == VisualMediaKind::AnimatedGif;
                const bool isVideo = mediaKind == VisualMediaKind::VideoMpeg1;
                if (mediaKind == VisualMediaKind::Unsupported) {
                    LogCategory("image_monitor",
                                "Skipping unsupported visual media for '" + id + "' from '" + path + "'. " +
                                    DescribeSupportedVisualMediaFormats());
                    return;
                }

                int w, h, c;
                unsigned char* data = nullptr;
                int frameCount = 0;
                int* delays = nullptr;
                std::vector<int> decodedFrameDelays;

                if (isVideo) {
                    CachedMpegVideoResult cachedVideo;
                    if (videoCacheBudgetBytes == 0) {
                        LogCategory("image_monitor",
                                    "Skipping MPEG-1 video '" + id + "' from '" + path +
                                        "' because debug.videoCacheBudgetMiB is set to 0 and live streaming playback is disabled.");
                        return;
                    }

                    if (DecodeCachedMpegVideoFile(path_utf8, videoCacheBudgetBytes, cachedVideo)) {
                        w = cachedVideo.width;
                        h = cachedVideo.height;
                        c = 4;
                        frameCount = cachedVideo.frameCount;
                        decodedFrameDelays = std::move(cachedVideo.frameDelaysMs);

                        if (!cachedVideo.rgbaFrames.empty()) {
                            const size_t byteCount = cachedVideo.rgbaFrames.size();
                            data = static_cast<unsigned char*>(malloc(byteCount));
                            if (data) {
                                memcpy(data, cachedVideo.rgbaFrames.data(), byteCount);
                            }
                        }
                    } else {
                        LogCategory("image_monitor",
                                    "Skipping MPEG-1 video '" + id + "' from '" + path + "' because it could not be cached within the configured budget of " +
                                        std::to_string(videoCacheBudgetMiB) + " MiB: " + cachedVideo.error);
                        return;
                    }
                }

                // stb's own fopen uses the ANSI code page; open via the wide path so non-ASCII paths work.
                bool stillImageOpenFailed = false;
                auto loadStillImage = [&]() -> unsigned char* {
                    FILE* imageFile = platform::OpenFileForReading(final_path);
                    if (!imageFile) {
                        stillImageOpenFailed = true;
                        return nullptr;
                    }
                    unsigned char* result = stbi_load_from_file(imageFile, &w, &h, &c, 4);
                    fclose(imageFile);
                    return result;
                };

                if (!isVideo && isGif) {
                    FILE* f = platform::OpenFileForReading(final_path);
                    if (f) {
                        fseek(f, 0, SEEK_END);
                        long fileSize = ftell(f);
                        fseek(f, 0, SEEK_SET);

                        if (fileSize <= 0) {
                            LogCategory("image_monitor", "Skipping GIF load for '" + id + "' from '" + path + "' due to invalid file size " +
                                                           std::to_string(fileSize) + ".");
                        } else if (static_cast<unsigned long long>(fileSize) > kMaxGifLoadBytes) {
                            LogCategory("image_monitor",
                                        "Skipping GIF load for '" + id + "' from '" + path + "' because file size " +
                                            FormatByteCount(static_cast<size_t>(fileSize)) + " exceeds guard limit of " +
                                            FormatByteCount(kMaxGifLoadBytes) + ".");
                        } else if (fileSize > (std::numeric_limits<int>::max)()) {
                            LogCategory("image_monitor",
                                        "Skipping GIF load for '" + id + "' from '" + path + "' because file size " +
                                            FormatByteCount(static_cast<size_t>(fileSize)) + " exceeds stb_image int input range.");
                        } else {
                            std::vector<unsigned char> fileData(static_cast<size_t>(fileSize));
                            size_t bytesRead = fread(fileData.data(), 1, static_cast<size_t>(fileSize), f);
                            fclose(f);
                            f = nullptr;

                            if (bytesRead == static_cast<size_t>(fileSize)) {
                                data = stbi_load_gif_from_memory(fileData.data(), static_cast<int>(fileSize), &delays, &w, &h, &frameCount, &c, 4);

                                if (data && frameCount <= 1) {
                                    frameCount = 1;
                                    stbi_image_free(delays);
                                    delays = nullptr;
                                }
                            } else {
                                LogCategory("image_monitor",
                                            "Failed to read full GIF file for '" + id + "' from '" + path + "'. Expected " +
                                                std::to_string(fileSize) + " bytes, read " + std::to_string(bytesRead) + ".");
                            }
                        }

                        if (f) { fclose(f); }
                    }

                    if (!data) {
                        frameCount = 0;
                        data = loadStillImage();
                    }
                } else if (!isVideo) {
                    data = loadStillImage();
                }

                if (g_isShuttingDown.load()) {
                    if (data) stbi_image_free(data);
                    if (delays) stbi_image_free(delays);
                    return;
                }

                if (data && w > 0 && h > 0) {
                    int decodedHeight = h;
                    if (frameCount > 1) {
                        long long totalHeight = static_cast<long long>(h) * static_cast<long long>(frameCount);
                        if (frameCount <= 0 || totalHeight <= 0 || totalHeight > (std::numeric_limits<int>::max)()) {
                            LogCategory("image_monitor",
                                        "Skipping decoded animated image '" + id + "' from '" + path +
                                            "' because frame dimensions are invalid: frameCount=" + std::to_string(frameCount) +
                                            ", frameHeight=" + std::to_string(h) + ".");
                            stbi_image_free(data);
                            if (delays) stbi_image_free(delays);
                            return;
                        }
                        decodedHeight = static_cast<int>(totalHeight);
                    }

                    size_t decodedBytes = 0;
                    if (!TryComputeImageByteCount(w, decodedHeight, 4, decodedBytes)) {
                        LogCategory("image_monitor",
                                    "Skipping decoded image '" + id + "' from '" + path +
                                        "' because dimensions overflow byte-count calculation: " + std::to_string(w) + "x" +
                                        std::to_string(decodedHeight) + "x4.");
                        stbi_image_free(data);
                        if (delays) stbi_image_free(delays);
                        return;
                    }
                    if (!isVideo && decodedBytes > kMaxDecodedImageBytes) {
                        LogCategory("image_monitor",
                                    "Skipping decoded image '" + id + "' from '" + path + "' because estimated pixel storage " +
                                        FormatByteCount(decodedBytes) + " exceeds guard limit of " +
                                        FormatByteCount(kMaxDecodedImageBytes) + ".");
                        stbi_image_free(data);
                        if (delays) stbi_image_free(delays);
                        return;
                    }

                    DecodedImageData decoded;
                    decoded.type = type;
                    decoded.id = id;
                    decoded.path = path;
                    decoded.width = w;
                    decoded.channels = 4;
                    decoded.data = data;
                    decoded.request = request;
                    decoded.isVideo = isVideo;

                    if (frameCount > 1) {
                        decoded.isAnimated = true;
                        decoded.frameCount = frameCount;
                        decoded.height = decodedHeight;
                        decoded.frameHeight = h;
                        if (!decodedFrameDelays.empty()) {
                            decoded.frameDelays = decodedFrameDelays;
                        } else {
                            for (int i = 0; i < frameCount; i++) {
                                int delayMs = (delays && delays[i] > 0) ? delays[i] : 100;
                                decoded.frameDelays.push_back(delayMs);
                            }
                        }
                        if (isVideo) {
                            Log("Loaded cached MPEG-1 video '" + id + "' with " + std::to_string(frameCount) +
                                " frames, frame size: " + std::to_string(w) + "x" + std::to_string(h));
                        } else {
                            Log("Loaded animated GIF '" + id + "' with " + std::to_string(frameCount) +
                                " frames, frame size: " + std::to_string(w) + "x" + std::to_string(h));
                        }
                    } else {
                        decoded.isAnimated = false;
                        decoded.frameCount = 1;
                        decoded.height = h;
                        decoded.frameHeight = h;
                    }

                    if (delays) stbi_image_free(delays);

                    std::lock_guard<std::mutex> lock(g_decodedImagesMutex);
                    uint64_t& newestDecoded = s_newestDecodedImages[{ type, id }];
                    if (request <= (std::max)(newestDecoded, s_cancelledImageLoads)) {
                        LogCategory("image_monitor", "Dropped the outdated load of '" + id + "' from '" + path + "'.");
                        stbi_image_free(data);
                        return;
                    }
                    newestDecoded = request;
                    g_decodedImagesQueue.push_back(decoded);
                    LogCategory("image_monitor", "Successfully decoded visual media for '" + id + "' from '" + path +
                                                   "' on background thread: " + std::to_string(decoded.width) + "x" +
                                                   std::to_string(decoded.height) + ", frameCount=" +
                                                   std::to_string(decoded.frameCount) + ", queueSize=" +
                                                   std::to_string(g_decodedImagesQueue.size()) + ", bytes=" +
                                                   FormatByteCount(decodedBytes) + ".");
                } else {
                    std::string reason = "unknown error";
                    if (isVideo) {
                        reason = "MPEG-1 video could not be decoded into the configured cache budget";
                    } else if (stillImageOpenFailed) {
                        reason = "can't fopen";
                    } else if (stbi_failure_reason()) {
                        reason = stbi_failure_reason();
                    }
                    Log("ERROR: Failed to decode visual media '" + path + "' for ID '" + id + "'. Reason: " + reason);
                    if (data) stbi_image_free(data);
                    if (delays) stbi_image_free(delays);
                }
            } catch (const std::exception& ex) {
                Log("ERROR: Exception during image load for '" + id + "' from '" + path + "': " + ex.what());
            }
            logCompleted();
        });
        if (!finished) { logCompleted(); }
    }).detach();
}

void LoadAllImages() {
    PROFILE_SCOPE_CAT("Load All Images", "IO Operations");
    if (g_allImagesLoaded) {
        Log("All images have already been loaded, skipping LoadAllImages call.");
        return;
    };
    Log("Spawning background threads to load all configured images...");
    stbi_set_flip_vertically_on_load(true);

    std::vector<ModeConfig> modesToLoad;
    std::vector<ImageConfig> imagesToLoad;

    {
        modesToLoad = g_config.modes;
        imagesToLoad = g_config.images;
    }

    for (const auto& mode : modesToLoad) {
        if (mode.background.selectedMode == "image" && !mode.background.image.empty()) {
            Log("Queueing background image load for mode '" + mode.id + "': " + mode.background.image);
            LoadImageAsync(DecodedImageData::Type::Background, mode.id, mode.background.image, g_toolscreenPath);
        }
    }

    for (const auto& imageConf : imagesToLoad) {
        LoadImageAsync(DecodedImageData::Type::UserImage, imageConf.name, imageConf.path, g_toolscreenPath);
    }

    for (const auto& overlay : g_config.eyezoom.overlays) {
        if (!overlay.path.empty()) {
            LoadImageAsync(DecodedImageData::Type::UserImage, "ezoverlay_" + overlay.name, overlay.path, g_toolscreenPath);
        }
    }
}

namespace {
constexpr size_t kMaxStateFileSize = 65536;

long long NowEpochMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool ReadAliveFileBytes(const std::wstring& alivePath, unsigned char (&bytes)[16]) {
    platform::SharedFileReader file;
    std::string contents;
    if (!file.Open(alivePath) || !file.Read(contents, kMaxStateFileSize) || contents.size() < sizeof(bytes)) { return false; }
    std::memcpy(bytes, contents.data(), sizeof(bytes));
    return true;
}

bool IsHermesAlive(const std::wstring& alivePath) {
    if (alivePath.empty()) { return false; }
    unsigned char bytes[16] = {};
    if (!ReadAliveFileBytes(alivePath, bytes)) { return false; }
    return game_state_source::EvaluateHermesAlive(bytes, static_cast<uint64_t>(platform::GetOwnProcessId()), NowEpochMillis());
}

bool StateOutputFileAvailable(const std::wstring& path) {
    if (path.empty()) { return false; }
    uint64_t writeTicks = 0;
    if (!platform::GetFileWriteTicks(path, writeTicks)) { return false; }

    uint64_t processStartTicks = 0;
    if (!platform::GetProcessStartTicks(platform::GetOwnProcessId(), processStartTicks)) { return true; }

    static uint64_t s_oldWriteTime = 0;
    return game_state_source::IsStateFileFromThisRun(writeTicks, processStartTicks, s_oldWriteTime);
}
}  // namespace

void FileMonitorThread() {
    platform::RunGuarded("FileMonitorThread", [] {
        Log("[FMON] FileMonitorThread started.");
        g_isStateOutputAvailable.store(false, std::memory_order_release);
        g_activeGameStateSource.store(GameStateSourceKind::None, std::memory_order_release);

        auto steadyNowMs = []() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        };

        std::string content;
        content.reserve(512);

        platform::SharedFileReader file;
        GameStateSourceKind openSource = GameStateSourceKind::None;
        uint64_t lastWriteTime = 0;
        bool haveLastWriteTime = false;

        constexpr auto kFileMonitorSleep = std::chrono::milliseconds(8);
        constexpr long long kSourceCheckIntervalMs = 1000;
        long long lastSourceCheckMs = steadyNowMs() - kSourceCheckIntervalMs;
        GameStateSourceKind activeSource = GameStateSourceKind::None;

        auto closeActiveFile = [&]() {
            file.Close();
            openSource = GameStateSourceKind::None;
            haveLastWriteTime = false;
            g_isModernLoadingScreen.store(false, std::memory_order_release);
        };

        while (!g_stopMonitoring) {
            std::this_thread::sleep_for(kFileMonitorSleep);

            const long long nowMs = steadyNowMs();
            if (nowMs - lastSourceCheckMs >= kSourceCheckIntervalMs) {
                lastSourceCheckMs = nowMs;
                const bool hermesAlive = IsHermesAlive(g_hermesAliveFilePath);
                const bool stateOutputAvailable = StateOutputFileAvailable(g_stateOutputFilePath);
                activeSource = game_state_source::Select(hermesAlive, stateOutputAvailable);
                g_activeGameStateSource.store(activeSource, std::memory_order_release);
                g_isStateOutputAvailable.store(activeSource != GameStateSourceKind::None, std::memory_order_release);
            }

            if (activeSource == GameStateSourceKind::None) {
                closeActiveFile();
                continue;
            }

            if (activeSource != openSource) {
                closeActiveFile();
                const std::wstring& path = (activeSource == GameStateSourceKind::Hermes) ? g_stateFilePath : g_stateOutputFilePath;
                if (!file.Open(path)) { continue; }
                openSource = activeSource;
            }

            uint64_t curWriteTime = 0;
            if (file.GetWriteTicks(curWriteTime)) {
                if (haveLastWriteTime && lastWriteTime == curWriteTime) { continue; }
            }

            if (!file.Read(content, kMaxStateFileSize)) { continue; }

            std::optional<std::string> state = (openSource == GameStateSourceKind::Hermes)
                                                   ? game_state_source::DeriveStateFromHermesJson(content)
                                                   : game_state_source::DeriveStateFromStateOutputText(content);
            if (!state) { continue; }

            lastWriteTime = curWriteTime;
            haveLastWriteTime = true;

            g_isModernLoadingScreen.store(openSource == GameStateSourceKind::Hermes &&
                                              game_state_source::IsModernHermesLoadingScreen(content),
                                          std::memory_order_release);
            PublishGameStateBufferIfChanged(*state);
        }

        closeActiveFile();
        Log("[FMON] FileMonitorThread stopped.");
    });
}

// One check of the image monitor. Returns the images whose file changed, or appeared after it was missing.
std::vector<ImageConfig> FindImagesToReload(const std::vector<ImageConfig>& imagesToCheck) {
    static std::map<std::string, uint64_t> s_lastWriteTimes;
    static std::unordered_set<std::string> s_missingImages;
    std::vector<ImageConfig> changedImages;

    for (const auto& img : imagesToCheck) {
        if (img.path.empty()) continue;

        uint64_t currentWriteTime = 0;
        if (!platform::GetSettledFileWriteTicks(platform::ResolveConfiguredPath(g_toolscreenPath, Utf8ToWide(img.path)), currentWriteTime)) {
            s_missingImages.insert(img.name);
            continue;
        }

        auto it = s_lastWriteTimes.find(img.name);
        if (it != s_lastWriteTimes.end()) {
            if (it->second != currentWriteTime) {
                changedImages.push_back(img);
                it->second = currentWriteTime;
            }
        } else if (!s_missingImages.contains(img.name)) {
            // LoadAllImages loads the files that exist at startup.
            s_lastWriteTimes[img.name] = currentWriteTime;
        } else if (g_allImagesLoaded) {
            changedImages.push_back(img);
            s_lastWriteTimes[img.name] = currentWriteTime;
        }
    }
    return changedImages;
}

void ImageMonitorThread() {
    platform::RunGuarded("ImageMonitorThread", [] {
        Log("[IMON] ImageMonitorThread started.");

        while (!g_stopImageMonitoring) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));

            // Use snapshot to avoid racing GUI edits and to allow future lock-free snapshot impls.
            auto cfgSnap = GetConfigSnapshot();
            if (!cfgSnap) { continue; }

            for (const auto& img : FindImagesToReload(cfgSnap->images)) {
                Log("[IMON] Detected change in image file, queueing for reload: " + img.path);
                LoadImageAsync(DecodedImageData::Type::UserImage, img.name, img.path, g_toolscreenPath);
            }
        }
        Log("[IMON] ImageMonitorThread stopped.");
    });
}

void GetRelativeCoords(const std::string& type, int relX, int relY, int w, int h, int containerW, int containerH, int& outX, int& outY) {
    std::string anchor = type;
    if (anchor.length() > 8 && anchor.substr(anchor.length() - 8) == "Viewport") {
        anchor = anchor.substr(0, anchor.length() - 8);
    } else if (anchor.length() > 6 && anchor.substr(anchor.length() - 6) == "Screen") {
        anchor = anchor.substr(0, anchor.length() - 6);
    }

    char firstChar = anchor.empty() ? '\0' : anchor[0];

    if (firstChar == 't') {
        outY = relY;
        outX = (anchor == "topLeft") ? relX : containerW - w - relX;
    } else if (firstChar == 'c') {
        outX = (containerW - w) / 2 + relX;
        outY = (containerH - h) / 2 + relY;
    } else if (firstChar == 'p') {
        const int PIE_Y_TOP = 220, PIE_X_LEFT = 92, PIE_X_RIGHT = 36;
        int base_x = (anchor == "pieLeft") ? containerW - PIE_X_LEFT : containerW - PIE_X_RIGHT;
        outX = base_x + relX;
        outY = containerH - PIE_Y_TOP + relY;
    } else {
        outY = containerH - h - relY;
        outX = (anchor == "bottomRight") ? containerW - w - relX : relX;
    }
}

void GetRelativeCoordsForImage(const std::string& type, int relX, int relY, int w, int h, int containerW, int containerH, int& outX,
                               int& outY) {
    int anchor_x = 0, anchor_y = 0;
    char firstChar = type.empty() ? '\0' : type[0];

    if (firstChar == 't') {
        anchor_x = (type == "topLeft") ? 0 : containerW - w;
        anchor_y = 0;
    } else if (firstChar == 'c') {
        anchor_x = (containerW - w) / 2;
        anchor_y = (containerH - h) / 2;
    } else if (firstChar == 'b') {
        anchor_x = (type == "bottomLeft") ? 0 : containerW - w;
        anchor_y = containerH - h;
    }

    outX = anchor_x + relX;
    outY = anchor_y + relY;
}

void GetRelativeCoordsForImageWithViewport(const std::string& type, int relX, int relY, int w, int h, int gameX, int gameY, int gameW,
                                           int gameH, int fullW, int fullH, int& outX, int& outY) {
    if (type.length() > 8 && type.substr(type.length() - 8) == "Viewport") {
        std::string baseAnchor = type.substr(0, type.length() - 8);

        int anchor_x = 0, anchor_y = 0;
        char firstChar = baseAnchor.empty() ? '\0' : baseAnchor[0];

        if (firstChar == 't') {
            anchor_x = (baseAnchor == "topLeft") ? 0 : gameW - w;
            anchor_y = 0;
        } else if (firstChar == 'c') {
            anchor_x = (gameW - w) / 2;
            anchor_y = (gameH - h) / 2;
        } else if (firstChar == 'b') {
            anchor_x = (baseAnchor == "bottomLeft") ? 0 : gameW - w;
            anchor_y = gameH - h;
        }

        outX = gameX + anchor_x + relX;
        outY = gameY + anchor_y + relY;
    } else {
        std::string baseAnchor = type;
        if (type.length() > 6 && type.substr(type.length() - 6) == "Screen") { baseAnchor = type.substr(0, type.length() - 6); }
        GetRelativeCoordsForImage(baseAnchor, relX, relY, w, h, fullW, fullH, outX, outY);
    }
}

void GetOverlayScreenPosition(const std::string& relativeTo, int x, int y, int displayW, int displayH, const ModeViewportInfo& viewport,
                              int screenW, int screenH, int& outX, int& outY) {
    if (GetRenderBackend() != RenderBackend::Vulkan) {
        GetRelativeCoordsForImageWithViewport(relativeTo, x, y, displayW, displayH, viewport.stretchX, viewport.stretchY,
                                              viewport.stretchWidth, viewport.stretchHeight, screenW, screenH, outX, outY);
        return;
    }
    const bool inViewport = IsViewportRelativeAnchor(relativeTo) && viewport.valid;
    GetRelativeCoords(relativeTo, x, y, displayW, displayH, inViewport ? viewport.stretchWidth : screenW,
                      inViewport ? viewport.stretchHeight : screenH, outX, outY);
    if (inViewport) {
        outX += viewport.stretchX;
        outY += viewport.stretchY;
    }
}

void MoveOverlayByScreenDelta(const std::string& relativeTo, int deltaX, int deltaY, int& x, int& y) {
    if (GetRenderBackend() == RenderBackend::Vulkan) {
        int originX, originY, stepX, stepY;
        GetRelativeCoords(relativeTo, 0, 0, 0, 0, 0, 0, originX, originY);
        GetRelativeCoords(relativeTo, 1, 1, 0, 0, 0, 0, stepX, stepY);
        deltaX *= stepX - originX;
        deltaY *= stepY - originY;
    }
    x += deltaX;
    y += deltaY;
}

void CalculateFinalScreenPos(const MirrorConfig* conf, const MirrorInstance& inst, int gameW, int gameH, int finalX, int finalY, int finalW,
                             int finalH, int fullW, int fullH, int& outScreenX, int& outScreenY, float stretchX, float stretchY) {
    (void)gameW;
    (void)gameH;

    float scaleX = conf->output.separateScale ? conf->output.scaleX : conf->output.scale;
    float scaleY = conf->output.separateScale ? conf->output.scaleY : conf->output.scale;
    int outW = static_cast<int>(static_cast<int>(inst.fbo_w * scaleX) * stretchX);
    int outH = static_cast<int>(static_cast<int>(inst.fbo_h * scaleY) * stretchY);

    std::string anchor = conf->output.relativeTo;
    int offsetX = conf->output.x;
    int offsetY = conf->output.y;

    if (anchor.length() > 6 && anchor.substr(anchor.length() - 6) == "Screen") {
        anchor = anchor.substr(0, anchor.length() - 6);
        int relative_x, relative_y;
        GetRelativeCoords(anchor, offsetX, offsetY, outW, outH, fullW, fullH, relative_x, relative_y);
        outScreenX = relative_x;
        outScreenY = relative_y;
        return;
    }

    if (anchor.length() > 8 && anchor.substr(anchor.length() - 8) == "Viewport") { anchor = anchor.substr(0, anchor.length() - 8); }

    int relative_x = 0;
    int relative_y = 0;
    GetRelativeCoords(anchor, offsetX, offsetY, outW, outH, finalW, finalH, relative_x, relative_y);
    outScreenX = finalX + relative_x;
    outScreenY = finalY + relative_y;
}

void ScreenDeltaToMirrorConfigDelta(const std::string& relativeTo,
                                    int screenDx, int screenDy,
                                    int gameW, int gameH,
                                    int finalW, int finalH,
                                    int& outConfigDx, int& outConfigDy) {
    const std::string& anchor = relativeTo;

    if (anchor.length() > 6 && anchor.substr(anchor.length() - 6) == "Screen") {
        outConfigDx = screenDx;
        outConfigDy = screenDy;

        if (anchor == "topRightScreen" || anchor == "bottomRightScreen") { outConfigDx = -screenDx; }
        if (anchor == "bottomLeftScreen" || anchor == "bottomRightScreen") { outConfigDy = -screenDy; }
        return;
    }

    float xScale = (gameW > 0 && finalW > 0) ? static_cast<float>(finalW) / gameW : 1.0f;
    float yScale = (gameH > 0 && finalH > 0) ? static_cast<float>(finalH) / gameH : 1.0f;

    int gameDx = (xScale > 0.0f) ? static_cast<int>(screenDx / xScale) : screenDx;
    int gameDy = (yScale > 0.0f) ? static_cast<int>(screenDy / yScale) : screenDy;

    outConfigDx = gameDx;
    outConfigDy = gameDy;

    if (anchor == "topRightViewport" || anchor == "bottomRightViewport") { outConfigDx = -gameDx; }
    if (anchor == "bottomLeftViewport" || anchor == "bottomRightViewport") { outConfigDy = -gameDy; }
}

void ScreenDeltaToMirrorOutputDelta(const std::string& relativeTo, int screenDx, int screenDy, int& outConfigDx, int& outConfigDy) {
    ScreenDeltaToMirrorConfigDelta(relativeTo, screenDx, screenDy, 1, 1, 1, 1, outConfigDx, outConfigDy);
}

static std::atomic<int> s_lastRequestedClientW{ 0 };
static std::atomic<int> s_lastRequestedClientH{ 0 };
static std::atomic<int> s_prevRequestedClientW{ 0 };
static std::atomic<int> s_prevRequestedClientH{ 0 };

static void RememberRequestedWindowClientResize_Internal(int width, int height) {
    if (width <= 0 || height <= 0) { return; }

    const int lastRequestedW = s_lastRequestedClientW.load(std::memory_order_relaxed);
    const int lastRequestedH = s_lastRequestedClientH.load(std::memory_order_relaxed);
    if (lastRequestedW != width || lastRequestedH != height) {
        s_prevRequestedClientW.store(lastRequestedW, std::memory_order_relaxed);
        s_prevRequestedClientH.store(lastRequestedH, std::memory_order_relaxed);
        s_lastRequestedClientW.store(width, std::memory_order_relaxed);
        s_lastRequestedClientH.store(height, std::memory_order_relaxed);
    }
}

void RememberRequestedWindowClientResize(int width, int height) {
    RememberRequestedWindowClientResize_Internal(width, height);
}

bool GetRecentRequestedWindowClientResizes(int& outCurrentW, int& outCurrentH, int& outPreviousW, int& outPreviousH) {
    outCurrentW = s_lastRequestedClientW.load(std::memory_order_relaxed);
    outCurrentH = s_lastRequestedClientH.load(std::memory_order_relaxed);
    outPreviousW = s_prevRequestedClientW.load(std::memory_order_relaxed);
    outPreviousH = s_prevRequestedClientH.load(std::memory_order_relaxed);
    return outCurrentW > 0 && outCurrentH > 0;
}

void RequestCurrentModeClientResizeSync(platform::WindowHandle window, const char* source) {
    if (!platform::IsWindowUsable(window)) { return; }

    auto cfgSnap = GetConfigSnapshot();
    if (!cfgSnap) { return; }

    const std::string currentModeId = GetPublishedCurrentModeId();
    const ModeConfig* mode = GetModeFromSnapshotOrFallback(*cfgSnap, currentModeId);
    if (!mode || mode->width <= 0 || mode->height <= 0) { return; }

    if (EqualsIgnoreCase(mode->id, "Fullscreen") && mode->useRelativeSize) {
        // Real window-size changes will trigger a logic-thread recalculation that reposts
        // WM_SIZE with the freshly recomputed internal size. Avoid sending the stale
        // pre-recalc fullscreen-relative dimensions here.
        return;
    }

    platform::RequestGameResize(window, mode->width, mode->height, source);
}

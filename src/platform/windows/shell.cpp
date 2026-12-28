#include "platform/shell.h"

#include "common/utils.h"
#include "platform/text.h"
#include "platform/windows/game_window.h"

#include <commdlg.h>
#include <shellapi.h>

#include <cstring>

static HWND GetSafeFileDialogOwner(HWND ownerHwnd) {
    if (ownerHwnd == nullptr || !IsWindow(ownerHwnd)) {
        return nullptr;
    }

    HWND foreground = GetForegroundWindow();
    DWORD ownerThreadId = GetWindowThreadProcessId(ownerHwnd, nullptr);
    DWORD currentThreadId = GetCurrentThreadId();
    if (foreground == ownerHwnd || ownerThreadId == currentThreadId) {
        return ownerHwnd;
    }

    return nullptr;
}

// Label and patterns take turns, each with a zero at the end, and another zero ends the list.
static std::wstring BuildFilterText(const std::vector<platform::FileTypeFilter>& filters) {
    std::wstring text;
    for (const platform::FileTypeFilter& filter : filters) {
        text += filter.label;
        text += L'\0';
        if (filter.extensions.empty()) { text += L"*.*"; }
        for (size_t i = 0; i < filter.extensions.size(); ++i) {
            if (i > 0) { text += L';'; }
            text += L"*." + filter.extensions[i];
        }
        text += L'\0';
    }
    return text;
}

static bool ShellOpen(const std::wstring& target) {
    const HINSTANCE shellResult = ShellExecuteW(NULL, L"open", target.c_str(), NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)shellResult > 32;
}

namespace platform {

bool SetClipboardText(const std::string& text) {
    if (!OpenClipboard(g_minecraftHwnd.load())) {
        Log("ERROR: Could not open clipboard. Error code: " + std::to_string(GetLastError()));
        return false;
    }

    struct ClipboardGuard {
        ~ClipboardGuard() { CloseClipboard(); }
    } guard;

    if (!EmptyClipboard()) {
        Log("ERROR: Could not empty clipboard. Error code: " + std::to_string(GetLastError()));
        return false;
    }

    std::wstring wideText = Utf8ToWide(text);
    size_t size = (wideText.length() + 1) * sizeof(WCHAR);

    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hg) {
        Log("ERROR: GlobalAlloc failed. Error code: " + std::to_string(GetLastError()));
        return false;
    }

    void* globalData = GlobalLock(hg);
    if (!globalData) {
        Log("ERROR: GlobalLock failed. Error code: " + std::to_string(GetLastError()));
        GlobalFree(hg);
        return false;
    }

    memcpy(globalData, wideText.c_str(), size);
    GlobalUnlock(hg);

    if (!SetClipboardData(CF_UNICODETEXT, hg)) {
        Log("ERROR: SetClipboardData failed. Error code: " + std::to_string(GetLastError()));
        GlobalFree(hg);
        return false;
    }
    return true;
}

bool OpenFolder(const std::wstring& folder) { return ShellOpen(folder); }

bool OpenUrl(const std::string& url) { return ShellOpen(Utf8ToWide(url)); }

FileDialogResult ShowFileDialog(const FileDialogOptions& options) {
    FileDialogResult result;

    OPENFILENAMEW ofn = {};
    std::vector<wchar_t> selectedFileBuffer(32768, L'\0');
    if (!options.selectedFile.empty() && options.selectedFile.size() < selectedFileBuffer.size()) {
        wcsncpy_s(selectedFileBuffer.data(), selectedFileBuffer.size(), options.selectedFile.c_str(), _TRUNCATE);
    }
    const std::wstring filterText = BuildFilterText(options.filters);

    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetSafeFileDialogOwner(g_minecraftHwnd.load());
    ofn.lpstrFile = selectedFileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(selectedFileBuffer.size());
    ofn.lpstrFilter = filterText.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrTitle = options.title.empty() ? nullptr : options.title.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrInitialDir = options.initialDirectory.empty() ? nullptr : options.initialDirectory.c_str();

    if (!GetOpenFileNameW(&ofn)) {
        DWORD dialogError = CommDlgExtendedError();
        if (dialogError == FNERR_INVALIDFILENAME && !selectedFileBuffer.empty() && selectedFileBuffer[0] != L'\0') {
            selectedFileBuffer[0] = L'\0';
            if (GetOpenFileNameW(&ofn)) {
                result.chosen = true;
                result.path = selectedFileBuffer.data();
                return result;
            }
            dialogError = CommDlgExtendedError();
        }
        result.error = static_cast<long>(dialogError);
        return result;
    }

    result.chosen = true;
    result.path = selectedFileBuffer.data();
    return result;
}

} // namespace platform

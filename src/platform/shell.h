#pragma once

#include <string>
#include <vector>

// Render thread. The file dialog blocks the game until the player closes it.
namespace platform {

bool SetClipboardText(const std::string& utf8);
bool OpenFolder(const std::wstring& folder);
bool OpenUrl(const std::string& url);

struct FileTypeFilter {
    std::wstring label;                   // As the player sees it
    std::vector<std::wstring> extensions; // Without dots. Empty: every file
};
struct FileDialogOptions {
    std::wstring title; // Empty: the system's own
    std::wstring initialDirectory;
    std::wstring selectedFile;
    std::vector<FileTypeFilter> filters;
};
struct FileDialogResult {
    bool chosen = false;
    std::wstring path;
    long error = 0; // 0 with chosen == false: the player cancelled
};
FileDialogResult ShowFileDialog(const FileDialogOptions& options);

} // namespace platform

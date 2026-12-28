#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

struct BundledFontAsset {
    const char* id = nullptr;
    const char* translationKey = nullptr;
    const char* relativePath = nullptr;
    int resourceId = 0;
};

struct SystemFontAsset {
    std::string displayName;
    std::string path;
};

const std::vector<BundledFontAsset>& GetBundledFontAssets();
const BundledFontAsset* FindBundledFontAssetById(std::string_view id);
const BundledFontAsset* FindBundledFontAssetByPath(const std::string& path, const std::wstring& toolscreenPath);
const std::vector<SystemFontAsset>& GetSystemFontAssets();
void LoadSystemFontAssets();

bool PathsEqualIgnoreCase(const std::string& left, const std::string& right);
std::string ResolveToolscreenRelativePath(const std::string& path, const std::wstring& toolscreenPath);
std::string NormalizeBundledFontPath(const std::string& path, const std::wstring& toolscreenPath);
bool NormalizeBundledFontPathInPlace(std::string& path, const std::wstring& toolscreenPath);

bool ExtractBundledFontAsset(const BundledFontAsset& asset, const std::filesystem::path& rootPath, bool overwriteExisting = false);
void ExtractBundledFontAssets(const std::filesystem::path& rootPath, bool overwriteExisting = false);
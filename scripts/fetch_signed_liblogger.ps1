[CmdletBinding()]
param(
    [string]$DestinationDirectory = (Join-Path (Join-Path $PSScriptRoot '..') 'out\prebuilt-liblogger'),
    [string]$Owner = 'jojoe77777',
    [string]$Repository = 'Toolscreen',
    [string]$ReleaseTag = 'liblogger-signed-latest',
    [ValidateSet('x64', 'arm64', 'all')]
    [string]$Architecture = $(if ($env:TOOLSCREEN_LIBLOGGER_ARCH) { $env:TOOLSCREEN_LIBLOGGER_ARCH } else { 'x64' })
)

$ErrorActionPreference = 'Stop'

$architectures = if ($Architecture -eq 'all') { @('x64', 'arm64') } else { @($Architecture) }
$assetNames = foreach ($arch in $architectures) {
    "liblogger_$arch.dll"
    "liblogger_$arch.pdb"
}

$headers = @{
    'User-Agent' = 'Toolscreen-build'
    'X-GitHub-Api-Version' = '2022-11-28'
}

$token = $env:GITHUB_TOKEN
if (-not $token) {
    $token = $env:GH_TOKEN
}

if ($token) {
    $headers['Authorization'] = "Bearer $token"
}

function Remove-IfExists {
    param([string]$Path)

    if (Test-Path $Path) {
        Remove-Item -Path $Path -Force
    }
}

# Replaces the existing files only after every download succeeded.
function Save-Assets {
    param(
        [hashtable]$Urls,
        [string]$TargetDirectory,
        [hashtable]$RequestHeaders
    )

    $temporarySuffix = ".download-$PID"
    try {
        foreach ($assetName in $Urls.Keys) {
            $temporaryPath = Join-Path $TargetDirectory "$assetName$temporarySuffix"
            Invoke-WebRequest -Uri $Urls[$assetName] -Headers $RequestHeaders -OutFile $temporaryPath
        }
        foreach ($assetName in $Urls.Keys) {
            $destinationPath = Join-Path $TargetDirectory $assetName
            Move-Item -Path "$destinationPath$temporarySuffix" -Destination $destinationPath -Force
        }
    } finally {
        foreach ($assetName in $Urls.Keys) {
            Remove-IfExists -Path (Join-Path $TargetDirectory "$assetName$temporarySuffix")
        }
    }
}

$releaseDownloadBaseUrl = "https://github.com/$Owner/$Repository/releases/download/$ReleaseTag"
$releaseUrl = "https://api.github.com/repos/$Owner/$Repository/releases/tags/$ReleaseTag"

New-Item -ItemType Directory -Force -Path $DestinationDirectory | Out-Null

$assetUrls = @{}
foreach ($assetName in $assetNames) {
    $assetUrls[$assetName] = "$releaseDownloadBaseUrl/$assetName"
}

try {
    Save-Assets -Urls $assetUrls -TargetDirectory $DestinationDirectory -RequestHeaders $headers
} catch {
    try {
        $release = Invoke-RestMethod -Uri $releaseUrl -Headers $headers
    } catch {
        throw "Failed to download liblogger assets from '$releaseDownloadBaseUrl' or resolve the '$ReleaseTag' release for $Owner/$Repository. Run the manual 'Build Liblogger' workflow first. $($_.Exception.Message)"
    }

    foreach ($assetName in $assetNames) {
        $asset = $release.assets | Where-Object { $_.name -eq $assetName } | Select-Object -First 1

        if (-not $asset) {
            throw "Release '$ReleaseTag' is missing required asset '$assetName'."
        }

        $assetUrls[$assetName] = $asset.browser_download_url
    }
    Save-Assets -Urls $assetUrls -TargetDirectory $DestinationDirectory -RequestHeaders $headers
}

Write-Host "Downloaded signed liblogger assets to $DestinationDirectory"

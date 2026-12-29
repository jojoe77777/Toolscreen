<#
.SYNOPSIS
Runs Toolscreen's in-game tests against a real Minecraft dev client.

.DESCRIPTION
1. Builds a Fabric dev-client project from FabricMC/fabric-example-mod (pinned) under out/game-tests/<version>.
2. Launches it with `gradlew runClient` and TOOLSCREEN_GAME_TEST_* variables, which put Toolscreen in test mode.
3. Injects liblogger and Toolscreen.dll into the game JVM as soon as it starts, the same way EasyInjectBundled does, or lets
   toolscreen-wrapper.exe load them (-Loader wrapper).
4. Waits for the DLL to write its JSON-lines results, stops the game, and reports.

Build the DLL and injector first:
  cmake --build --preset debug --target Toolscreen toolscreen_game_test_injector toolscreen_game_test_overlay toolscreen_wrapper

.EXAMPLE
pwsh scripts/game_tests/run_game_tests.ps1 -MinecraftVersion 1.16.1
#>
[CmdletBinding()]
param(
    [string]$MinecraftVersion = "1.16.1",
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Debug",
    [string]$BuildDir = "",
    # Defaults to toolscreen_game_test_injector.exe beside the DLL, then in this repo's own build output.
    [string]$InjectorPath = "",
    # How the DLLs get into the game: "injector" from outside, "wrapper" through toolscreen-wrapper.exe and Java agents, as a launcher
    # with a wrapper command does it, or "both", as with an old pre-launch command beside the wrapper command and its own copy of the DLLs.
    [ValidateSet("injector", "wrapper", "both")]
    [string]$Loader = "injector",
    # JDK used to run Gradle and the game. Loom 1.18 needs Java 25+.
    [string]$JavaHome = "",
    # Renderer for 26.x clients (passed as --graphicsBackend). Versions before 26 always use OpenGL.
    [ValidateSet("opengl", "vulkan")]
    [string]$GraphicsBackend = "vulkan",
    # 26.4+ with Vulkan: turn on Minecraft's "prefer DXGI present" option.
    [switch]$DxgiPresent,
    # Versions before 26 only: run the game on this LWJGL version instead of its own, e.g. 3.3.3.
    [string]$LwjglVersion = "",
    # Versions before 26 only: make the game load this GLFW file instead of LWJGL's own, e.g. C:\libs\glfw3.dll.
    [string]$GlfwLibrary = "",
    # Versions before 26 only: load this Sodium version from Modrinth, e.g. mc1.18.2-0.4.1.
    [string]$SodiumVersion = "",
    # Fabric API for that Sodium version, which a dev client does not bundle, e.g. 0.77.0+1.18.2.
    [string]$FabricApiVersion = "",
    # Comma-separated substrings; only tests whose name contains one of them run.
    [string]$Filter = "",
    # Comma-separated test names that must pass; a skipped or missing one counts as a failure.
    [string]$RequiredTests = "",
    [int]$LaunchTimeoutSeconds = 900,
    [int]$TestTimeoutSeconds = 300,
    # After the tests, close the game normally (instead of killing it) and require it to exit, which runs
    # Toolscreen's DLL_PROCESS_DETACH. "log_lock" first leaves the log file lock held by a thread exit will kill.
    [ValidateSet("", "plain", "log_lock")]
    [string]$ExitMode = "",
    [int]$ExitTimeoutSeconds = 30,
    # Seeds the toolscreen folder before launch: a file is copied to toolscreen\config.toml, a folder's contents
    # (config.toml, backups\, profiles\...) are copied into toolscreen\.
    [string]$ConfigFixture = "",
    # 26.x only: load straight into this world (a folder name in out/game-tests/<version>/run/saves) instead of the
    # title screen. Create the world once by hand with -KeepGameOpen.
    [string]$QuickPlayWorld = "",
    # Run the tests at monitor size: "borderless" uses Toolscreen's borderless toggle, "fullscreen" the game's F11.
    [ValidateSet("", "borderless", "fullscreen")]
    [string]$WindowMode = "",
    # Run on an invisible desktop of its own, without sound: you can keep working, and several versions can run at the same time.
    # The tests that need the keyboard, mouse or focus are skipped there.
    [switch]$Hidden,
    [switch]$KeepGameOpen
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$FabricExampleModUrl = "https://github.com/FabricMC/fabric-example-mod"
$FabricExampleModCommit = "44465cb0eb83932c72ece5934d32ddfc758802ed"

# Starts this script again on the other desktop. Everything it starts ends with it.
if ($Hidden -and -not $env:TOOLSCREEN_GAME_TEST_ON_HIDDEN_DESKTOP) {
    if ($KeepGameOpen) { throw "-KeepGameOpen would leave a game open that you cannot see." }
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
public static class HiddenDesktop {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Startup {
        public int Size; public string Reserved, Desktop, Title; public int X, Y, Width, Height, Columns, Rows, Fill, Flags;
        public short Show, Reserved2Size; public IntPtr Reserved2, Input, Output, Error;
    }
    [StructLayout(LayoutKind.Sequential)] struct Started { public IntPtr Process, Thread; public int ProcessId, ThreadId; }
    [StructLayout(LayoutKind.Sequential)]
    struct Limits {
        public long ProcessTime, JobTime; public uint Flags; public UIntPtr MinimumSet, MaximumSet; public uint Processes; public UIntPtr Affinity;
        public uint Priority, Scheduling; public ulong Io1, Io2, Io3, Io4, Io5, Io6; public UIntPtr ProcessMemory, JobMemory, PeakProcess, PeakJob;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateDesktop(string name, IntPtr device, IntPtr mode, int flags, uint access, IntPtr security);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcess(string program, string command, IntPtr a, IntPtr b, bool inherit, uint flags, IntPtr environment, string folder,
                                     ref Startup startup, out Started started);
    [DllImport("kernel32.dll")] static extern IntPtr CreateJobObject(IntPtr security, IntPtr name);
    [DllImport("kernel32.dll")] static extern bool SetInformationJobObject(IntPtr job, int kind, ref Limits limits, int size);
    [DllImport("kernel32.dll")] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll")] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
    [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32.dll")] static extern IntPtr GetStdHandle(int which);

    public static int Run(string desktop, string command) {
        if (CreateDesktop(desktop, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero) == IntPtr.Zero) throw new Win32Exception();
        var limits = new Limits { Flags = 0x2000 }; // Kill on close
        var job = CreateJobObject(IntPtr.Zero, IntPtr.Zero);
        if (!SetInformationJobObject(job, 9, ref limits, Marshal.SizeOf(limits))) throw new Exception("No job object");
        var startup = new Startup { Desktop = "WinSta0\\" + desktop, Flags = 0x100, Input = GetStdHandle(-10), Output = GetStdHandle(-11), Error = GetStdHandle(-12) };
        startup.Size = Marshal.SizeOf(startup);
        Started started; // Suspended, and with a lower priority than your own programs
        if (!CreateProcess(null, command, IntPtr.Zero, IntPtr.Zero, true, 0x4004, IntPtr.Zero, null, ref startup, out started)) throw new Win32Exception();
        AssignProcessToJobObject(job, started.Process);
        ResumeThread(started.Thread);
        while (WaitForSingleObject(started.Process, 200) != 0) {} // Lets Ctrl+C through
        int code;
        GetExitCodeProcess(started.Process, out code);
        return code;
    }
}
'@
    $command = "`"$((Get-Process -Id $PID).Path)`" -NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    foreach ($parameter in $PSBoundParameters.GetEnumerator()) {
        if ($parameter.Value -is [switch]) {
            if ($parameter.Value) { $command += " -$($parameter.Key)" }
        } else {
            $command += " -$($parameter.Key) `"$($parameter.Value -replace '\\$', '\\')`""
        }
    }
    $env:TOOLSCREEN_GAME_TEST_ON_HIDDEN_DESKTOP = "1"
    try { exit [HiddenDesktop]::Run("ToolscreenTest$PID", $command) }
    finally { Remove-Item Env:TOOLSCREEN_GAME_TEST_ON_HIDDEN_DESKTOP }
}

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $BuildDir) { $BuildDir = Join-Path $RepoRoot "out\build" }
$BinDir = Join-Path $BuildDir "bin\$Configuration"
$WorkRoot = Join-Path $RepoRoot "out\game-tests"
$TemplateDir = Join-Path $RepoRoot "tests\game\fabric"
$ProjectDir = Join-Path $WorkRoot $(if (-not $Hidden) { $MinecraftVersion } elseif ($MinecraftVersion.StartsWith("1.")) { "$MinecraftVersion-hidden" } else { "$MinecraftVersion-$GraphicsBackend-hidden" })
$RunDir = Join-Path $ProjectDir "run"
$ToolscreenDir = Join-Path $RunDir "toolscreen"
$StageDir = if ($Hidden) { Join-Path $ProjectDir "dlls" } else { Join-Path $WorkRoot "dlls" }
$ResultsPath = Join-Path $ProjectDir "results.jsonl"
$GradleLog = Join-Path $ProjectDir "gradle-run.log"

function Write-Step([string]$Message) { Write-Host "==> $Message" -ForegroundColor Cyan }

function Get-GameJavaProcesses {
    # The game JVM is launched by Loom's dev launch injector with an arg file inside this project's loom cache.
    $marker = (Join-Path $ProjectDir "build\loom-cache").ToLowerInvariant()
    Get-CimInstance Win32_Process -Filter "Name='java.exe' OR Name='javaw.exe'" |
        Where-Object { $_.CommandLine -and $_.CommandLine.ToLowerInvariant().Contains($marker) -and
                       $_.CommandLine -match "devlaunchinjector|KnotClient" }
}

function Stop-ProcessTree([int]$ProcessId) {
    Start-Process -FilePath "taskkill.exe" -ArgumentList "/PID", $ProcessId, "/T", "/F" -WindowStyle Hidden -Wait | Out-Null
}

# Rewriting an unchanged DLL makes antivirus rescan it on the next load, which can stall the injected
# LoadLibraryW for many seconds, so only copy files that actually changed.
function Copy-IfChanged([string]$Source, [string]$Destination) {
    if (Test-Path $Destination) {
        $src = Get-Item $Source
        $dst = Get-Item $Destination
        if ($src.Length -eq $dst.Length -and $src.LastWriteTimeUtc -eq $dst.LastWriteTimeUtc) { return }
    }
    Copy-Item -Force $Source $Destination
}

function Stop-LeftoverGames {
    foreach ($proc in @(Get-GameJavaProcesses)) {
        Write-Host "Stopping leftover game process $($proc.ProcessId)"
        Stop-ProcessTree $proc.ProcessId
    }
}

# ---- Inputs ----------------------------------------------------------------------------------------

$isModernVersion = -not $MinecraftVersion.StartsWith("1.")
# Loom before 1.20 fails on the LWJGL version "3.4.3-mojang" that 26.4 ships, and Loom 1.20 needs a newer Gradle.
$needsNewLoom = $isModernVersion -and [version]($MinecraftVersion -replace '-.*$', '') -ge [version]"26.4"
$loomVersion = if ($needsNewLoom) { "1.20.2" } else { "1.18.2" }
$loaderVersion = if ($needsNewLoom) { "0.20.1" } else { "0.19.5" }
$ExpectedBackend = if ($isModernVersion) { $GraphicsBackend } else { "opengl" }
$gradleArgs = "--no-daemon --console=plain runClient"
if ($isModernVersion) { $gradleArgs += " -PgraphicsBackend=$GraphicsBackend" }
if ($DxgiPresent -and (-not $needsNewLoom -or $GraphicsBackend -ne "vulkan")) {
    throw "-DxgiPresent needs a 26.4+ client with -GraphicsBackend vulkan."
}
if ($LwjglVersion) {
    if ($isModernVersion) { throw "-LwjglVersion is only supported on clients before 26." }
    $gradleArgs += " -PlwjglVersion=$LwjglVersion"
}
if ($SodiumVersion) {
    if ($isModernVersion) { throw "-SodiumVersion is only supported on clients before 26." }
    $gradleArgs += " -PsodiumVersion=$SodiumVersion"
    if ($FabricApiVersion) { $gradleArgs += " -PfabricApiVersion=$FabricApiVersion" }
}
if ($GlfwLibrary) {
    if ($isModernVersion) { throw "-GlfwLibrary is only supported on clients before 26." }
    $gradleArgs += " `"-PglfwLibrary=$((Resolve-Path $GlfwLibrary).Path)`""
}
if ($QuickPlayWorld) {
    if (-not $isModernVersion) { throw "-QuickPlayWorld is only supported on 26.x clients." }
    if (-not (Test-Path (Join-Path $RunDir "saves\$QuickPlayWorld\level.dat"))) {
        throw "No world '$QuickPlayWorld' in $(Join-Path $RunDir 'saves'). Create it once by hand with -KeepGameOpen."
    }
    $gradleArgs += " `"-PquickPlayWorld=$QuickPlayWorld`""
}

$toolscreenDll = Join-Path $BinDir "Toolscreen.dll"
$loggerDll = Join-Path $BinDir "liblogger_x64.dll"
$layerJson = Join-Path $BinDir "VK_LAYER_TOOLSCREEN_obs_redirect.json"
$injectorExe = $InjectorPath
if (-not $injectorExe) {
    $injectorExe = Join-Path $BinDir "toolscreen_game_test_injector.exe"
    $repoInjector = Join-Path $RepoRoot "out\build\bin\$Configuration\toolscreen_game_test_injector.exe"
    if (-not (Test-Path $injectorExe) -and (Test-Path $repoInjector)) { $injectorExe = $repoInjector }
}
$wrapperExe = Join-Path $BinDir "toolscreen-wrapper.exe"
$requiredFiles = @($toolscreenDll, $loggerDll, $layerJson, $injectorExe) + $(if ($Loader -ne "injector") { @($wrapperExe) } else { @() })
foreach ($required in $requiredFiles) {
    if (-not (Test-Path $required)) {
        throw "Missing $required. Build first: cmake --build --preset $($Configuration.ToLowerInvariant()) --target Toolscreen toolscreen_game_test_injector toolscreen_game_test_overlay toolscreen_wrapper"
    }
}

if (-not $JavaHome) { $JavaHome = $env:TOOLSCREEN_GAME_TEST_JAVA_HOME }
if (-not $JavaHome) { $JavaHome = $env:JAVA_HOME }
if (-not $JavaHome -or -not (Test-Path (Join-Path $JavaHome "bin\java.exe"))) {
    throw "No JDK found. Pass -JavaHome or set TOOLSCREEN_GAME_TEST_JAVA_HOME (Loom 1.18 needs Java 25+)."
}
$javaRelease = Join-Path $JavaHome "release"
if (Test-Path $javaRelease) {
    $versionLine = Select-String -Path $javaRelease -Pattern '^JAVA_VERSION="(\d+)' | Select-Object -First 1
    if ($versionLine -and [int]$versionLine.Matches[0].Groups[1].Value -lt 25) {
        throw "$JavaHome is Java $($versionLine.Matches[0].Groups[1].Value); Loom 1.18 and 26.x clients need Java 25+."
    }
}

# ---- Dev client project ------------------------------------------------------------------------------

Write-Step "Preparing Fabric dev client for Minecraft $MinecraftVersion ($ExpectedBackend)"
New-Item -ItemType Directory -Force -Path $WorkRoot | Out-Null
$templateRepo = Join-Path $WorkRoot "fabric-example-mod"
$haveTemplate = (Test-Path (Join-Path $templateRepo ".git")) -and
                ((& git -C $templateRepo rev-parse HEAD 2>$null) -eq $FabricExampleModCommit)
if (-not $haveTemplate) {
    if (Test-Path $templateRepo) { Remove-Item -Recurse -Force $templateRepo }
    & git clone --quiet $FabricExampleModUrl $templateRepo
    if ($LASTEXITCODE -ne 0) { throw "git clone of $FabricExampleModUrl failed" }
    & git -C $templateRepo checkout --quiet $FabricExampleModCommit
    if ($LASTEXITCODE -ne 0) { throw "git checkout $FabricExampleModCommit failed" }
}

New-Item -ItemType Directory -Force -Path $ProjectDir | Out-Null
# Only the Gradle wrapper comes from the example mod; the build files are ours and the project has no mod sources.
Copy-Item -Recurse -Force (Join-Path $templateRepo "gradle") $ProjectDir
Copy-Item -Force (Join-Path $templateRepo "gradlew"), (Join-Path $templateRepo "gradlew.bat") $ProjectDir
$buildTemplate = if ($isModernVersion) { "build.gradle" } else { "build.remap.gradle" }
Copy-Item -Force (Join-Path $TemplateDir $buildTemplate) (Join-Path $ProjectDir "build.gradle")
Copy-Item -Force (Join-Path $TemplateDir "settings.gradle") $ProjectDir
if ($needsNewLoom) {
    $wrapperProperties = Join-Path $ProjectDir "gradle\wrapper\gradle-wrapper.properties"
    (Get-Content -Raw $wrapperProperties) -replace 'gradle-[\d.]+-bin\.zip', 'gradle-9.9.4-bin.zip' |
        Set-Content -NoNewline -Encoding ascii $wrapperProperties
}
(Get-Content -Raw (Join-Path $TemplateDir "gradle.properties")).Replace("@MINECRAFT_VERSION@", $MinecraftVersion).
    Replace("@LOOM_VERSION@", $loomVersion).Replace("@LOADER_VERSION@", $loaderVersion) |
    Set-Content -NoNewline -Encoding ascii (Join-Path $ProjectDir "gradle.properties")

Stop-LeftoverGames

# A toolscreen folder in the game directory makes Toolscreen keep its config and logs there instead of
# %USERPROFILE%\.config\toolscreen, so tests never touch the developer's real config.
if (Test-Path $ToolscreenDir) { Remove-Item -Recurse -Force $ToolscreenDir }
New-Item -ItemType Directory -Force -Path $ToolscreenDir | Out-Null
if ($ConfigFixture) {
    if (Test-Path -PathType Container $ConfigFixture) {
        Copy-Item -Recurse -Force (Join-Path $ConfigFixture "*") $ToolscreenDir
    } else {
        Copy-Item -Force $ConfigFixture (Join-Path $ToolscreenDir "config.toml")
    }
}

# Stage the payload the way EasyInjectBundled extracts it: Toolscreen.dll beside liblogger and the layer JSON.
# The wrapper takes them from the folder x64 beside it.
$payloadDir = if ($Loader -eq "injector") { $StageDir } else { Join-Path $StageDir "x64" }
New-Item -ItemType Directory -Force -Path $payloadDir | Out-Null
Copy-IfChanged $loggerDll (Join-Path $payloadDir "liblogger_x64.dll")
Copy-IfChanged $toolscreenDll (Join-Path $payloadDir "Toolscreen.dll")
Copy-IfChanged $layerJson (Join-Path $payloadDir "VK_LAYER_TOOLSCREEN_obs_redirect.json")
if ($Loader -ne "injector") { Copy-IfChanged $wrapperExe (Join-Path $StageDir "toolscreen-wrapper.exe") }
# Two copies of the stand-in overlay, so the hook-chain test can unload one and chain behind a distinct second one.
$overlayDll = Join-Path $BinDir "toolscreen_game_test_overlay.dll"
if (Test-Path $overlayDll) {
    Copy-IfChanged $overlayDll (Join-Path $payloadDir "game_test_overlay_a.dll")
    Copy-IfChanged $overlayDll (Join-Path $payloadDir "game_test_overlay_b.dll")
}
$toolscreenPdb = Join-Path $BinDir "Toolscreen.pdb"
if (Test-Path $toolscreenPdb) { Copy-IfChanged $toolscreenPdb (Join-Path $payloadDir "Toolscreen.pdb") }

Remove-Item -Force -ErrorAction SilentlyContinue $ResultsPath
# JVM fatal-error reports from earlier runs; a normal exit must not add one.
Get-ChildItem -Path $RunDir -Filter "hs_err_pid*.log" -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue

# Set it on every run, because the client keeps its options.txt.
if ($isModernVersion) {
    $optionsPath = Join-Path $RunDir "options.txt"
    $options = @(if (Test-Path $optionsPath) { Get-Content $optionsPath | Where-Object { $_ -notmatch '^preferDXGIPresent:' } })
    if ($options.Count -gt 0 -or $DxgiPresent) {
        $options += "preferDXGIPresent:$(if ($DxgiPresent) { 'true' } else { 'false' })"
        [IO.File]::WriteAllLines($optionsPath, [string[]]$options)
    }
}

if ($Hidden) {
    New-Item -ItemType Directory -Force -Path $RunDir | Out-Null
    $optionsPath = Join-Path $RunDir "options.txt"
    $options = @(if (Test-Path $optionsPath) { Get-Content $optionsPath | Where-Object { $_ -notmatch '^soundCategory_master:' } }) + "soundCategory_master:0.0"
    [IO.File]::WriteAllLines($optionsPath, [string[]]$options)
}

# ---- Launch ------------------------------------------------------------------------------------------

Write-Step "Launching dev client (first run downloads Minecraft; log: $GradleLog)"
$env:JAVA_HOME = $JavaHome
$env:TOOLSCREEN_GAME_TEST_RESULTS = $ResultsPath
$env:TOOLSCREEN_GAME_TEST_EXPECTED_VERSION = $MinecraftVersion
$env:TOOLSCREEN_GAME_TEST_EXPECTED_BACKEND = $ExpectedBackend
$env:TOOLSCREEN_GAME_TEST_TOOLSCREEN_DIR = $ToolscreenDir
$env:TOOLSCREEN_GAME_TEST_FILTER = $Filter
$env:TOOLSCREEN_GAME_TEST_EXIT = $ExitMode
# 26.x adds " - Singleplayer" to the window title once the world has loaded.
$env:TOOLSCREEN_GAME_TEST_WINDOW = $WindowMode
$env:TOOLSCREEN_GAME_TEST_WAIT_FOR_TITLE = $(if ($QuickPlayWorld) { " - Singleplayer" } else { "" })

$gradle = Start-Process -FilePath "cmd.exe" -WorkingDirectory $ProjectDir -PassThru -WindowStyle Hidden `
    -ArgumentList "/c", "`"`"$(Join-Path $ProjectDir 'gradlew.bat')`" $gradleArgs > `"$GradleLog`" 2>&1`""

# Ends the game that Gradle started and starts the same command again through the wrapper. Returns the wrapper's process.
function Start-GameWithWrapper($Game) {
    if ($Game.CommandLine -notmatch '^("[^"]+"|\S+)\s') { throw "Unknown command line of the game." }
    Stop-ProcessTree $gradle.Id
    Stop-LeftoverGames
    $script:wrapperLog = Join-Path $ProjectDir "wrapper-run.log"
    Start-Process -FilePath (Join-Path $StageDir "toolscreen-wrapper.exe") -ArgumentList $Game.CommandLine -WorkingDirectory $RunDir -PassThru `
        -RedirectStandardOutput (Join-Path $ProjectDir "wrapper-game.log") -RedirectStandardError $script:wrapperLog
}

$exitCode = 1
$wrapper = $null
try {
    $gamePid = $null
    $deadline = (Get-Date).AddSeconds($LaunchTimeoutSeconds)
    while (-not $gamePid) {
        if ($gradle.HasExited) { throw "Gradle exited ($($gradle.ExitCode)) before the game started. See $GradleLog" }
        if ((Get-Date) -gt $deadline) { throw "The game JVM did not start within $LaunchTimeoutSeconds s. See $GradleLog" }
        $game = @(Get-GameJavaProcesses) | Select-Object -First 1
        if ($game) { $gamePid = [int]$game.ProcessId } else { Start-Sleep -Milliseconds 100 }
    }

    if ($Loader -ne "injector") {
        Write-Step "Starting the game again through the wrapper"
        $wrapper = Start-GameWithWrapper $game
        $null = $wrapper.Handle # Without it, PowerShell forgets the exit code.
        $gamePid = $null
        $deadline = (Get-Date).AddSeconds(60)
        while (-not $gamePid) {
            if ($wrapper.HasExited -or (Get-Date) -gt $deadline) { throw "The wrapper did not start the game. See $wrapperLog" }
            $game = @(Get-GameJavaProcesses) | Where-Object { $_.ParentProcessId -eq $wrapper.Id } | Select-Object -First 1
            if ($game) { $gamePid = [int]$game.ProcessId } else { Start-Sleep -Milliseconds 100 }
        }
        if (-not (Select-String -Path $wrapperLog -Pattern "Loading Toolscreen" -SimpleMatch -Quiet)) {
            throw "The wrapper started the game without Toolscreen: $(Get-Content -Raw $wrapperLog)"
        }
    }
    if ($Loader -ne "wrapper") {
        $injected = $StageDir
        if ($Loader -eq "both") {
            $injected = Join-Path $StageDir "second"
            New-Item -ItemType Directory -Force -Path $injected | Out-Null
            foreach ($name in "liblogger_x64.dll", "Toolscreen.dll") { Copy-IfChanged (Join-Path $payloadDir $name) (Join-Path $injected $name) }
        }
        # Inject straight away, before the window exists, like the launcher watcher (Vulkan capture depends on it).
        Write-Step "Injecting into game process $gamePid"
        & $injectorExe --pid $gamePid --dll (Join-Path $injected "liblogger_x64.dll") --dll (Join-Path $injected "Toolscreen.dll")
        if ($LASTEXITCODE -ne 0) { throw "Injection failed (exit $LASTEXITCODE)" }
    }

    Write-Step "Waiting for in-game test results"
    $deadline = (Get-Date).AddSeconds($TestTimeoutSeconds)
    $done = $false
    while (-not $done) {
        if (-not (Get-Process -Id $gamePid -ErrorAction SilentlyContinue)) { throw "The game exited before the tests finished. See $(if ($wrapper) { $wrapperLog } else { $GradleLog })" }
        if ((Get-Date) -gt $deadline) { throw "Tests did not finish within $TestTimeoutSeconds s." }
        if (Test-Path $ResultsPath) {
            $done = [bool](Select-String -Path $ResultsPath -Pattern '"event":"done"' -SimpleMatch -Quiet)
        }
        if (-not $done) { Start-Sleep -Milliseconds 250 }
    }

    if ($ExitMode) {
        Write-Step "Waiting for the game to exit normally ($ExitMode)"
        $deadline = (Get-Date).AddSeconds($ExitTimeoutSeconds)
        while ((Get-Process -Id $gamePid -ErrorAction SilentlyContinue) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 250 }
        $exited = -not (Get-Process -Id $gamePid -ErrorAction SilentlyContinue)
        if (-not $exited) {
            # Record what the stuck JVM is doing before it gets killed.
            $jcmd = Join-Path $JavaHome "bin\jcmd.exe"
            if (Test-Path $jcmd) { & $jcmd $gamePid Thread.print *> (Join-Path $ProjectDir "exit-hang-threads.txt") }
        }
        Start-Sleep -Milliseconds 500
        $crashReports = @(Get-ChildItem -Path $RunDir -Filter "hs_err_pid*.log" -ErrorAction SilentlyContinue)
        # Detach records its completion in the results file without the log lock, which a terminated thread may hold.
        $detachCompleted = [bool](Select-String -Path $ResultsPath -Pattern '"event":"detached"' -SimpleMatch -Quiet)
        $aborted = [bool](Select-String -Path (Join-Path $ToolscreenDir "logs\latest.log") -Pattern "ABORT() CALLED" -SimpleMatch -Quiet -ErrorAction SilentlyContinue)
        $problem = if (-not $exited) { "The game did not exit within $ExitTimeoutSeconds s after a normal close." }
                   elseif ($crashReports.Count -gt 0) { "The JVM wrote a fatal error report on exit: $($crashReports[0].FullName)" }
                   elseif ($aborted) { "Toolscreen called abort() on exit." }
                   elseif ($wrapper -and -not $wrapper.WaitForExit(5000)) { "The wrapper did not end with the game." }
                   elseif ($wrapper -and $wrapper.ExitCode -ne 0) { "The wrapper ended with code $($wrapper.ExitCode)." }
                   else { "" }
        # Not a failure: if ExitProcess killed a thread while it held a critical section the detaching thread then
        # needs (the process heap, a CRT stream), Windows ends the process at once by design.
        $note = if (-not $problem -and -not $detachCompleted) { "Exited cleanly, but Windows ended the process before Toolscreen's detach finished." } else { "" }
        $exitEntry = @{ event = "test"; name = "lifecycle.process_exit_$ExitMode"; durationMs = 0
                        status = $(if ($problem) { "fail" } else { "pass" })
                        message = $(if ($problem) { $problem } else { $note }) }
        Add-Content -Path $ResultsPath -Value ($exitEntry | ConvertTo-Json -Compress)
    }
    $exitCode = 0
}
catch {
    Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
}
finally {
    if (-not $KeepGameOpen) {
        if ($wrapper -and -not $wrapper.HasExited) { Stop-ProcessTree $wrapper.Id }
        Stop-ProcessTree $gradle.Id
        Stop-LeftoverGames
    }
}

# ---- Report ------------------------------------------------------------------------------------------

$failed = 0
$passedTests = @()
if (Test-Path $ResultsPath) {
    foreach ($line in Get-Content $ResultsPath) {
        $entry = $line | ConvertFrom-Json
        switch ($entry.event) {
            "test" {
                $color = switch ($entry.status) { "pass" { "Green" } "skip" { "Yellow" } default { "Red" } }
                $suffix = if ($entry.message) { " - $($entry.message)" } else { "" }
                Write-Host ("{0,-5} {1} ({2} ms){3}" -f $entry.status.ToUpperInvariant(), $entry.name, $entry.durationMs, $suffix) -ForegroundColor $color
                if ($entry.status -eq "fail") { $failed++ }
                if ($entry.status -eq "pass") { $passedTests += $entry.name }
            }
            "done" { Write-Host "Passed $($entry.passed), failed $($entry.failed), skipped $($entry.skipped)" }
            "error" { Write-Host "Runner error: $($entry.message)" -ForegroundColor Red; $failed++ }
        }
    }
} else {
    Write-Host "No results were written." -ForegroundColor Red
}
foreach ($name in ($RequiredTests -split "," | ForEach-Object { $_.Trim() } | Where-Object { $_ })) {
    if ($passedTests -notcontains $name) {
        Write-Host "Required test $name did not pass." -ForegroundColor Red
        $failed++
    }
}
Write-Host "Toolscreen log: $(Join-Path $ToolscreenDir 'logs\latest.log')"

if ($exitCode -ne 0 -or $failed -gt 0) { exit 1 }
exit 0

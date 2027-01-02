# Toolscreen

![GitHub release](https://img.shields.io/github/v/release/jojoe77777/Toolscreen)
[![Discord](https://img.shields.io/discord/1472102343381352539?label=discord&logo=discord)](https://discord.gg/A2v6bCJg6K)

A screen mirroring and overlay tool for Minecraft Java Edition speedrunning. Resize your game, add overlays, and use EyeZoom — all without OBS projectors or leaving fullscreen.

> **Windows 10/11** · Fully legal for [speedrun.com](https://www.speedrun.com/mc) and [MCSR Ranked](https://mcsrranked.com/)
>
> **macOS 11 or newer (experimental)** · So far only an automatic test has played with the macOS version, on a virtual Mac without a graphics card, so expect problems. It is not cleared for speedrun.com or MCSR Ranked. Do not use it in runs.

<p align="center">
  <img src="docs/images/screenshot.png" alt="Toolscreen screenshot" width="800">
</p>

## Features

- **Screen Mirroring** — Mirror parts of your screen to other monitors or positions with configurable capture zones
- **EyeZoom** — Magnify the area around your crosshair for precise ender eye readings
- **Mode System** — Create presets (Fullscreen, Thin, Wide, EyeZoom, custom) and switch between them with hotkeys
- **Image Overlays** — Display images on top of your game (e.g. Ninjabrain Bot)
- **Window Overlays** — Capture and display any window directly in-game (e.g. a timer, Ninjabrain Bot)
- **Key Rebinding** — Remap keys and configure custom input behavior
- **Hotkey System** — Bind mode switching, overlay toggling, and sensitivity adjustments to any key

## Requirements

- **Windows 10 or 11** (x64 or ARM64), or **macOS 11 or newer** (Apple Silicon or Intel, experimental). Linux is not supported
- **Java 17+** (only to run the `.jar` installer)
- **Minecraft Java Edition**
- **Supported launchers:** Prism Launcher, MultiMC, Modrinth App, ATLauncher, MCSRLauncher

## Download

**[Download the latest release](https://github.com/jojoe77777/Toolscreen/releases/latest)**

- **Windows:** the `.exe` or the `.jar` installer — both do the same thing
- **macOS:** `Toolscreen.app` in the `macos.zip` file, or the `.jar` installer — both do the same thing. The app needs no Java

## Installing on Windows

> Prefer video? Check out the [video guide](https://www.youtube.com/watch?v=YqS-fxPx_jo)
> If you're starting speedrunning from scratch, try the [full comprehensive setup guide](https://www.youtube.com/watch?v=l-q-_4R8_6M)

1. Download the [latest release](https://github.com/jojoe77777/Toolscreen/releases/latest)
2. Locate your instance folder:
   - **Prism Launcher**: right-click instance → "Folder"
   - **MultiMC**: right-click instance → "Instance Folder"
3. Copy the installer (`.exe` or `.jar`) into the instance folder and double-click it
4. Follow the on-screen instructions — **accept the Windows Defender exclusion prompts**

> If your antivirus blocks the install, temporarily disable it and try again. Toolscreen loads its own DLLs into Minecraft, which may trigger false positives.
5. Launch Minecraft and look for the Toolscreen popup in the top-left corner

If you share an instance, the other player has to run the installer in it too, or remove the wrapper command from its settings. If you delete `%USERPROFILE%\.config\toolscreen`, run the installer again for one instance.

## Installing on macOS

1. Download the [latest release](https://github.com/jojoe77777/Toolscreen/releases/latest): `Toolscreen-<version>-macos.zip`, or the `.jar` if you have Java. If it has no macOS version yet, [build it yourself](#macos)
2. Locate your instance folder:
   - **Prism Launcher**: right-click instance → "Folder"
   - **MultiMC**: right-click instance → "Instance Folder"
   - **Modrinth App**: ⋮ button on the instance → "Open folder"
   - **ATLauncher**: right-click instance → "Open Folder"
3. Move `Toolscreen.app` (or the `.jar`) into the instance folder and double-click it
4. macOS blocks it the first time, because Apple has not notarized it. Close the message, open **System Settings > Privacy & Security**, scroll down and click **Open Anyway**
5. When it says "Installation completed", click **Done**. Prism Launcher and MultiMC are closed for the change and open again after that
6. Launch Minecraft and look for the Toolscreen popup in the top-left corner

Before each start of the game, Toolscreen looks for a newer version on GitHub and asks whether you want it. To turn that off, set the environment variable `TOOLSCREEN_NO_UPDATE=1` in the instance settings.

To run commands before the update check and the game, edit `prelaunch.txt` in the instance folder. The installer creates it if missing. The wrapper runs each line in order in a fresh `/bin/sh` shell from that folder, even with updates off. Blank lines and lines starting with `#`, `;` or `//` are ignored. If a command fails, the launch stops and the launcher log shows the line number and exit code. Review this file before launching a shared instance. Windows commands may need rewriting for macOS.

The installer copies Toolscreen to `~/.config/toolscreen/dylibs` and sets its own wrapper command in the instance, in place of any other one. Your other commands stay. The old instance file stays next to the new one, with the ending `.before-toolscreen`, and uninstalling brings your wrapper command back.

- **MCSRLauncher:** its own Toolscreen option is for Windows. On macOS, use the installer in the instance folder
- **Another launcher:** install Toolscreen for any instance first, then add `-agentpath:/Users/<your name>/.config/toolscreen/dylibs/liblogger.dylib -agentpath:/Users/<your name>/.config/toolscreen/dylibs/Toolscreen.dylib` to the Java arguments, in this order. Remove both before you uninstall Toolscreen, or the game does not start.
- **One start without Toolscreen:** set the environment variable `TOOLSCREEN_DISABLE=1` in the instance settings.
- **The popup does not appear:** look for lines with `[Toolscreen]` in the launcher's log. They say why the game started without it.
- **Window overlays** need macOS 12.3 or newer and the Screen Recording permission in System Settings under Privacy & Security. macOS asks for it in the name of your launcher.
- **Browser overlays** show video and WebGL without a permission on macOS 14.4 or newer. From macOS 12.3 they need the Screen Recording permission for that. On older systems, video stays empty.

Not supported on macOS:

- Clicking and typing in a window overlay. It only shows the window
- A separate picture for OBS. OBS records what you see, so the settings "Only on OBS", "Only on my screen" and "Hide animations in game" are missing
- Choosing what only the OBS Virtual Camera shows. The camera itself is meant to work with OBS 30 or newer
- Settings for Windows itself, such as turning off Caps Lock. Instead of the Windows mouse speed there is a mouse speed for menus

## Configuration

Press <kbd>Ctrl</kbd> + <kbd>I</kbd> in fullscreen to open settings.

- **Basic Mode** — The most common settings, simplified for quick setup
- **Advanced Mode** — Full access to all features and fine-grained control

Hover over the `(?)` icons for tooltips explaining each setting.

## Uninstalling

Double-click the Toolscreen installer in the instance folder (`.jar`, `.exe` or `Toolscreen.app`) and select **Uninstall**.

**macOS:** this turns Toolscreen off for the instance. To turn it off everywhere and delete the program, quit your launchers and run this in Terminal: `bash ~/.config/toolscreen/dylibs/Toolscreen.app/Contents/Resources/install.sh --uninstall`

## Sponsors

<table>
  <tr>
    <td width="48" align="center">
      <img src="https://signpath.org/assets/favicon-50x50.png" alt="SignPath logo" width="24">
    </td>
    <td>
      Free code signing on Windows provided by <a href="https://signpath.io/">SignPath.io</a>, certificate by <a href="https://signpath.org/">SignPath Foundation</a>.
    </td>
  </tr>
</table>

## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

The Windows x64 and ARM64 release binaries built in this repository, including `Toolscreen.dll`, the matching architecture's `liblogger_*.dll`, `toolscreen-wrapper.exe` (x64 only), and the packaged installers, are signed through the GitHub Actions + SignPath trusted-build flow.

- Repository owner: [jojoe77777](https://github.com/jojoe77777)
- Authors: [jojoe77777](https://github.com/jojoe77777)
- Committers: [jojoe77777](https://github.com/jojoe77777)
- Reviewers: [jojoe77777](https://github.com/jojoe77777)
- Approvers: [jojoe77777](https://github.com/jojoe77777)

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

When you use the optional downloader or release-update functionality, Toolscreen connects to GitHub release endpoints for this repository. That traffic is governed by the [GitHub General Privacy Statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement).

## Community

Need help or want to share your setup? Join the [Discord server](https://discord.gg/A2v6bCJg6K).

## Building

### Windows

Run the manual `Build Liblogger` GitHub Actions workflow once to publish the reusable logger assets. That workflow builds Linux `x64`/`x86`/`arm64`/`arm32`, Windows `x64`/`x86`/`arm64`, and a macOS universal `liblogger.dylib` containing both `x64` and `arm64`. The Windows x64 and ARM64 logger DLLs are code-signed. When you change `liblogger/`, raise the version in `liblogger/LibLoggerVersion.cmake` and run the workflow again before a release: the signed build stops while the published version differs, and other builds only warn.

After that, run `build.bat` for x64 or `build.bat arm64` for ARM64. The script downloads the matching signed logger DLL and PDB, then stages them alongside the Toolscreen artifacts in `out/build/` or `out/build-arm64/` respectively.

Run `build.bat --test` to execute the regular local and GitHub test flow.
Run `build.bat --manual-ninjabrain-tests` to build and run the opt-in Ninjabrain integration suite in its separate manual test tree.

If you intentionally need to rebuild liblogger locally instead of consuming the published signed artifact, configure CMake with `-DTOOLSCREEN_BUILD_LIBLOGGER_FROM_SOURCE=ON`.

For standalone logger artifacts on non-Windows hosts:

- `liblogger/build.sh` builds the Linux `.so` outputs into `liblogger/dist/linux/`
- `liblogger/build-macos.sh` builds the macOS `.dylib` output into `liblogger/dist/macos/`

### macOS

Install Xcode 26 or newer and a JDK, run `brew install cmake ninja`, and then:

- `./build-macos.sh` builds `out/build-macos/bin/Release/Toolscreen.dylib` for Apple Silicon and Intel, with `liblogger.dylib` next to it
- `./build-macos.sh debug` builds for this Mac's processor only
- `./build-macos.sh --test --package` also runs the tests and writes the zip file to `out/package-macos/`

Set `TOOLSCREEN_CODESIGN_IDENTITY` to sign the package with your own certificate. `scripts/macos/check_package.sh <package folder> <java home>` checks a package and loads it into Java. `scripts/macos/check_game.py` plays Minecraft 1.16.1 with it: it switches modes, opens the settings, creates a world and checks pictures of the window. `scripts/macos/check_features.py` tests the features one group at a time, also with Minecraft 1.8.9, 26.3 and 26.4.1; run it on your own Mac, because GitHub does not. `scripts/macos/check_app.py` presses the buttons of `Toolscreen.app`, updates included. GitHub runs `check_package.sh`, `check_game.py` and `check_app.py` for every build and keeps the pictures for 7 days.

The app looks for updates in the latest release on GitHub. It needs the zip file of the package there, with its name unchanged: `Toolscreen-<version>-macos.zip`. A release without one leaves the Macs on their version.

The code for each system lives in `src/platform/windows` and `src/platform/macos`. Everything else in `src` is shared and names neither system; `scripts/check_shared_code.py` checks that.

## Font

The installer windows use [Figtree](https://github.com/erikdkennedy/figtree), Copyright 2022 The Figtree Project Authors, under the [SIL Open Font License 1.1](src/platform/macos/app/fonts/OFL.txt).

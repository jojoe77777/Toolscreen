Toolscreen for macOS

For macOS 11 or newer. This version is experimental. It is not cleared for speedrun.com or MCSR Ranked, so do not use it in runs.

Install
1. Open your instance folder. Prism Launcher: right-click the instance and choose Folder. MultiMC: Instance Folder.
2. Move Toolscreen.app into that folder and double-click it. macOS blocks it the first time, because Apple has not notarized it.
   Close the message, open System Settings > Privacy & Security, scroll down and click "Open Anyway".
3. Click Done when it says "Installation completed", and start the game from the launcher.

To uninstall, double-click Toolscreen.app in the instance folder again and click Uninstall.

Before each start of the game, Toolscreen looks for a newer version on GitHub and asks whether you want it.

To run commands before the update check and the game, edit prelaunch.txt in the instance folder.
Each line runs in a fresh /bin/sh shell from that folder. Blank lines and lines starting with #, ; or // are ignored.
If a command fails, the launch stops. Review prelaunch.txt before launching a shared instance.

Without the app, in Terminal:   bash Toolscreen.app/Contents/Resources/install.sh --help

If the game does not start with Toolscreen, look for lines with [Toolscreen] in the launcher's log.

Toolscreen for macOS

This version is experimental. It is not cleared for speedrun.com or MCSR Ranked, so do not use it in runs.

Install
1. Quit your launcher.
2. Open Terminal, type "bash " (with the space), drag install.sh into the window and press Return.
3. Choose the instances that should use Toolscreen. For MCSR Launcher, drag the instance folder in after install.sh as well:
   bash install.sh <instance folder>
4. Start the game from the launcher.

Do not double-click install.sh: macOS blocks scripts that way when they come from the internet. The script removes the
quarantine mark from Toolscreen's own files, because Toolscreen is not notarized by Apple.

Turn off for one instance:   bash install.sh --remove <instance folder>
Remove Toolscreen:           bash install.sh --uninstall

If the game does not start with Toolscreen, look for lines with [Toolscreen] in the launcher's log.

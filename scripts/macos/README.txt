Toolscreen for macOS

For macOS 11 or newer. This version is experimental. It is not cleared for speedrun.com or MCSR Ranked, so do not use it in runs.

Install
1. Quit your launcher.
2. Double-click Toolscreen.app. macOS blocks it the first time, because Apple has not notarized it. Close the message, open
   System Settings > Privacy & Security, scroll down and click "Open Anyway".
3. Choose the instances that should use Toolscreen and click Install. For MCSR Launcher, click "Add Instance Folder..." and choose
   the folder of the instance.
4. Start the game from the launcher.

Before each start of the game, Toolscreen looks for a newer version on GitHub and asks whether you want it. You can turn that off
in the app. To turn Toolscreen off for an instance or to uninstall it, open the app again.

Without the app, in Terminal:   bash Toolscreen.app/Contents/Resources/install.sh --help

If the game does not start with Toolscreen, look for lines with [Toolscreen] in the launcher's log.

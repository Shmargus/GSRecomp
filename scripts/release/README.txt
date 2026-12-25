Golden Sun Recompiled
=====================

Native PC versions of Golden Sun (The Broken Seal) and Golden Sun: The Lost
Age, made from your own cartridge ROMs.

Starting
--------
Start GoldenSunLauncher (GoldenSunLauncher.exe on Windows) and click The
Broken Seal or The Lost Age. On first play, accept the preparation prompt and
choose your own matching USA/Europe ROM. Preparation happens once; later
selections start the game directly. New releases are offered before starting
either game. Choose Install update to download, verify and install the new
version, or Open GitHub to get it yourself. The launcher reopens when the
update finishes. Your ROMs, saves, controls, settings and music are kept.
Automatic updates on Linux use curl, sha256sum and unzip.

On Linux you need a 64-bit system with SDL2 and OpenGL (both come with
SteamOS and most desktop distributions). If the launcher does not open,
install your distribution's SDL2 package (libsdl2-2.0-0 on Debian/Ubuntu,
sdl2 on Arch, SDL2 on Fedora).

On a Mac you need Apple Silicon. Open Golden Sun Recompiled. The first time,
macOS blocks it: go to System Settings, Privacy & Security, and choose Open
Anyway. The launcher offers to install Apple's Command Line Tools if they are
missing; they build the game code. Your files are in
~/Library/Application Support/Golden Sun Recompiled (Open files folder in the
launcher's settings). To update, download the new version and replace the app.

Settings
--------
The gold cogwheel in the launcher, and F1 in the game.
Controls: use Controller and Alternate to bind the D-pad and stick together.
Hotkeys: bind Soft Reset to return to the current game's title screen. Soft
Reset keeps disk saves; unsaved progress is lost.

Music mods
----------
Recordings in the Music folder can replace the games' music. See
Music/README.txt.

Folders
-------
ROMs       Selected .gba files are copied here.
Saves      Saves and savestates. Existing matching .sav files and
           savestates are copied in; the originals are kept. Conflicting
           imports are kept in Saves/Imported.
Controls   Keyboard, controller and hotkey bindings, shared by both games.
Music      Music mods (optional).
games      Each game's engine, tools and other settings. Keep it beside the
           launcher.

This download contains no game code, ROM, BIOS or generated game library.
Everything from the games comes from your ROMs, on your computer.

Problems? Press F12 in the game right after it happens; the launcher packs a
bug report you can send with Send report.
https://github.com/Shmargus/GSRecomp

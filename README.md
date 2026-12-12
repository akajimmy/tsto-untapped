# The Simpsons: Tapped Out: Untapped

*The Simpsons: Tapped Out*, running natively on Windows. Not an emulator: the game's own Android code is converted to C and built into a normal Windows program, on your PC, from your own copy of the game.

![The title screen, running natively on Windows](docs/images/tsto-intro-title.png)

EA switched Tapped Out's servers off in January 2025. Untapped brings the game back on the desktop in one of two ways:

- **Online, on Project Springfield.** Your town lives on the Project Springfield community server (https://teamtsto.org/), as it would on a phone.
- **Offline, on your PC.** Your town lives on a small server on your own PC, which starts and stops with the game. No account, and no internet once it is set up.

This is a free fan project. It is not made, endorsed or supported by Electronic Arts, Disney, Fox or Project Springfield, and it contains no game code, pictures or other game files. You bring your own copy of the game.

## Installing

1. Get the game's Android file (the APK):
   - **for the online version:** Project Springfield's APK, version 4.70.5, from https://teamtsto.org/, and a Project Springfield account;
   - **for the offline version:** EA's own APK of the game, version 4.69.5.
2. Download **Tapped Out Untapped Setup** from this repository's Releases page and run it.
3. Choose online or offline, point it at the APK, and choose a folder.

The setup then builds the game on your PC:

- it takes the game's code and pictures out of your APK;
- it downloads free tools (a compiler and a few libraries, about 240 MB) and checks each one against a checksum written into the setup;
- it converts the game's code to C and compiles it. That takes about 15 minutes on a fast PC, and can take an hour on a slow one;
- **offline only:** it also downloads the local server (sp00nznet's tsto-springfield, from GitHub) and the game's content from EA's content server, about 3.4 GB, for as long as EA still offers it.

Everything goes into the folder you choose, and no administrator rights are needed. The setup is not signed, so Windows SmartScreen warns about it the first time: choose More info, then Run anyway.

**What you need:** Windows 10 (version 1809 or later) or Windows 11, 64-bit; about 6.5 GB of free space (10 GB for the offline version); an internet connection while setting up.

**The first start** takes much longer than later ones: the game asks to download the rest of its content, about 4 GB online (from Project Springfield) or 3 GB offline (from the copy the setup made). Say yes.

**Updating:** run a newer setup into the same folder. Your town, settings and sign-in are kept.

**Uninstalling:** through Windows' list of apps. It asks whether to keep your content, settings and sign-in, and asks twice before it deletes an offline town.

## Playing

Start **Tapped Out** from the Start menu or the shortcut the setup made.

| Control | What it does |
|---|---|
| Left mouse button | Tap: press buttons, collect, select |
| Right mouse button, held and dragged, or W A S D | Move around town |
| Right click on a building or decoration | Pick it up to move it |
| Mouse wheel | Zoom in and out |
| F1 | Settings |
| F11 | Fullscreen on and off |
| Escape | The phone's Back button: closes menus; in town it asks to quit |

**Online:** sign in with the game's own login. The server emails you a code, which you type in. Click a text box to type into it; Ctrl+V pastes. If the game asks which town to keep, keep the one on the server.

**New to Project Springfield?** Play the tutorial to its end first; the game then takes you back to the Start screen, and its login is in the Friends screen under Account Management. Use **Log In** with any email address: logging in with an email that has no account yet creates one. Don't use Sign Up; it stops at a minimum-age warning that this version of the game never clears.

**Offline:** there is nothing to sign in to. To bring a town along, give the setup a town backup file; it also reads teamtsto.org backups.

## What it adds to the game

All of these are in the settings (F1 in the game, or **Tapped Out Settings**), and each can be set back to the phone game's behaviour.

- **Desktop mouse:** a click presses what is under it and a drag moves the town, instead of the mouse acting as a finger.
- **Zoom:** further out and further in than on a phone (0.3 to 1.5, or limits of your own), with the wheel, at the speed you choose. The game starts at the zoom it was closed at.
- **Icons in proportion:** the icons floating over buildings and characters shrink as you zoom out, all of them or by kind.
- **A new store,** if you want it: a category column, a grid of cards and a detail pane, with the cards per row and the size of the screen to choose. The game's own store stays the default.
- **Rewards:** one pile per reward, collected without waiting.
- **Smooth edges:** the town drawn at 1.5 or 2 times the window's size and scaled down.
- **The font:** plain, the cartoon font, or whatever the server chooses.
- **Small fixes:** the store always opens at its first page, and job lists at the top.

## What does not work yet

- **NoWinter** (the green town without snow) does nothing yet in a copy the setup installed.
- **The offline version** has been tested less than the online one. The tutorial, saving and loading work; the store, the events and large towns have so far only been played on Project Springfield's content.
- **Donuts, offline:** the local server always reports the same donut count. It is a number in that server's code, not a setting.
- **Real-money purchases** and EA's other online services are gone for good; the port switches the real-money store off.

## If something goes wrong

- **Show log** in Tapped Out Settings opens the folder with the game's logs. If the setup itself stopped, its log is build\setup.log in the install folder.
- Before you share a game log: it can hold your account id and a temporary sign-in token. It does not hold your email address or the login code.
- The build folder is only needed to build again faster. You can delete it to save about 1.5 GB; an update then takes longer.

## Building from source

The setup is a wrapper around one script, which can also be run by hand from a clone of this repository:

1. Run: py setup\install.py APK FOLDER
2. For the offline version, add: --server local

Any Python 3 can start it; it downloads its own Python 3.13 and the same tools as the setup, writes its progress and a full log to FOLDER\build, and can be stopped and run again (finished steps are skipped). setup\make_setup.py builds the setup .exe itself, with Inno Setup.

## How it works

Tapped Out is not a Java game. Everything that matters, the renderer, the simulation and the town, is in one 28 MB ARM64 library inside the APK (libscorpio.so, Bight Games' Scorpio engine). The Java side is a small bridge that owns the window, the graphics and the touch input.

So the port replaces Android with a Windows host: a loader that maps the library, a layer that answers the calls it makes into Android's C library, OpenGL and OpenAL, and a window with mouse and keyboard input. A lifter converts the ARM64 machine code to C, which an ordinary compiler builds for the PC's processor. The game's own functions run unchanged; the port's additions (the mouse, the zoom, the store and the rest) are small hooks around them.

For the details:

- docs\ARCHITECTURE.md: how the pieces fit together.
- CODE-MAP.md: what is where in the game's code, as found while making the port.
- docs\triage-libscorpio-arm64.md: measurements of the game's library.
- androidrecomp\docs: the loader, the lifter, the runtime and the Android layer, none of which is specific to this game.

## Credits

- **sp00nznet** started this port (tstorecomp) and wrote the kit under it (androidrecomp, folded into this repository with its history). This repository is a fork of that work: https://github.com/sp00nznet
- **The offline server** is sp00nznet's tsto-springfield (https://github.com/sp00nznet/tsto-springfield), based on d-fens' tsto_server (https://github.com/d-fens/tsto_server). It has no licence, so it is not part of this project: it stays a submodule, and the setup downloads it from GitHub.
- **Project Springfield** (https://teamtsto.org/) runs the community server the online version plays on.

## Licence

The code in this repository is MIT licensed; see LICENSE.

*The Simpsons: Tapped Out* and The Simpsons belong to Electronic Arts, Disney and Fox. This project is not affiliated with or endorsed by any of them, and it ships no game code, pictures, sounds or other game content.

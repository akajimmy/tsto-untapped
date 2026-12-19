# The Simpsons: Tapped Out: Untapped

EA shut Tapped Out down in January 2025. This puts it back on your PC. "Untapped" is a native PC port of "The Simpsons: Tapped Out" optimized for control on a PC.

[![AI assisted](https://img.shields.io/badge/AI-assisted-5b8def)](#credits) [![Licence: MIT](https://img.shields.io/badge/licence-MIT-2ea44f)](LICENSE)

![The title screen, running on Windows](docs/images/untapped-title.png)

![A whole town on screen, zoomed out](docs/images/untapped-town.png)

**This is 1.1 beta.** It has been used fairly extensively and tested thoroughly but issues are likely to arise. Please report them.

## Two ways to play

Choose your server mode during setup:

* **Online, on Project Springfield.** Your town is on the Project Springfield community server (https://teamtsto.org/), and can be accessed from other devices.
* **Offline, on your PC.** Your town is on a small server on your own PC that starts and stops with the game. No account or internet connection required after setup, except to download another language's files the first time you choose it.

## What's different from the phone game

Many improvements have been added to improve the play experience on desktop. Most are optional and can be switched on and off through the F1 settings menu.

* **Native Mouse Support.** Removed the touch emulation. Click things normally to select. Drag with the right button, or use W A S D or the arrow keys, to move around. Right click a building to pick it up. A click outside a dialog closes it, and the wheel scrolls any list.
* **A much faster town.** Three to four times the frame rate of the first releases, and big towns show everything at once when zoomed out. Measured on one PC at 2560 x 1440, zoomed far out: a level 101 town of about 1,250 buildings went from 20 frames a second to 74, a level 102 town of about 3,900 buildings from 12 to 46.
* **Zoom with the wheel,** with configurable min/max zoom much further out and further in than default values. Far enough out to see the whole town. The zoom stays the same when you visit a friend and come home, and from one session to the next if you want.
* **Icons that shrink when you zoom out,** so a big town isn't buried under dollar signs and thumbs. Land price tags too.
* **Enhanced Shopping Experience,** if you want it, designed for a larger monitor: grid view, categories, filtering and sorting. The game's own store is still available.
* **Reward Pickup Enhancements,** picked up without the wait and/or combined into a single pile.
* **New Job List,** if you want it: compact lists you can sort and act from. See below.
* **Sizes** for the town screen's level and money bar, its top buttons, its bottom buttons and the task list, each on its own. A smaller task list shows more tasks at once.
* **Mute Merrymakers:** no sound when you click one in the winter event.
* **Smooth edges:** the town is drawn at 1.5 or 2 times the window's size and scaled down to reduce jagged edges.
* **Toggle Fullscreen** with F11 or resize the window to any size.
* **Town portraits** are saved to your Pictures folder.
* **Put the SPRING in Springfield! Mode** overrides the winter look for those who prefer green all year round.
* **Font override,** if you prefer less stylized text.

![The new store: categories, a grid of cards and a detail pane](docs/images/untapped-store.png)

### The new Job List

Switched on with **New Job List** in F1, Gameplay (it is off by default, and the game's own lists stay available). It replaces the game's job windows with compact lists:

* **A character's jobs** in one list with time, cash and XP on each row. Sort by the game's order, by time or by cash per hour, with one button.
* **Buildings and depots** open in the same compact style: what the building offers, what it is doing now and its reward. A depot's list says how many are working there.
* **The Town Census** lists everyone with what they are doing. Sort by Idle first, Idle last, A to Z or Time left.
* **Act from the list:** start a job, speed one up or cancel it. Only the Speed Up button spends donuts; a job that costs nothing to finish says Free, and a finished job shows Go to.
* **The eye button** hides the jobs that cannot be started right now.
* Jobs you can watch in the town carry the game's walking-figures picture.
* **Job Lists by the Idle Button** opens the lists in one place, for giving out one job after another. **Always Start at Top of Job Lists** does what it says.

The lists are in English whatever the game's language is.

![A character's jobs in the new list, sorted by time](docs/images/untapped-joblist.png)

![The Town Census in the new list](docs/images/untapped-census.png)

![The F1 settings](docs/images/untapped-settings.png)

![Zoomed in](docs/images/untapped-zoom-in.png)

## Installing

Requires: Windows 10 (1809 or later) or Windows 11, 64-bit, ~6.5 GB free (10 GB for offline), internet during setup.

1. Get the game's Android file (the APK).

   * **Online:** Project Springfield's APK, version 4.70.5 (https://teamtsto.org/), plus a Project Springfield account.
   * **Offline:** EA's own APK, version 4.69.5.
2. Download **Tapped Out Untapped Setup** from the [Releases page](../../releases) and run it.
3. Pick online or offline, point it at the APK, pick a folder.

The setup builds the game from the APK on your PC. Be patient, this can take about 15 minutes on a fast PC and longer on a slow one.

**Windows and antivirus warnings.** The setup is not signed, so Windows SmartScreen warns before it runs. Some antivirus programs also take the game away as soon as the setup has built it, because it is a new program that no one else has run; Bitdefender has done so, calling it a potentially unwanted application. If the setup fails near the end, allow the install folder in your antivirus program and run the setup again.

### What the setup does

* It takes the game's code and pictures out of your APK.
* It downloads free tools, a compiler and a few libraries, about 240 MB. Each one is checked against a checksum written into the setup.
* It converts the game's code to C and compiles it.
* **Offline only:** it downloads the local server (sp00nznet's tsto-springfield, from GitHub) and the game's content from EA's content server, about 3.4 GB, for as long as EA keeps that server up.

Everything goes into the folder you picked. It doesn't need administrator rights.

### Updating and uninstalling

* **Update:** run a newer setup into the same folder. Your town, settings and sign-in stay.
* **Uninstall:** from Windows' list of apps. It asks whether to keep your content, settings and sign-in, and asks twice before deleting an offline town.

## Playing

Start **Tapped Out** from the Start menu.

|Control|What it does|
|-|-|
|Left click|Tap: press buttons, collect, select|
|Left click outside a dialog|Closes it, like its close button|
|Right button held and dragged, W A S D or the arrow keys|Move around town|
|Right click on a building or decoration|Pick it up to move it|
|Mouse wheel|Zoom in the town; scroll in a list|
|F1|Settings|
|F11|Fullscreen on and off|
|Escape|Equivalent to a mobile Back button. Closes menus; quits.|

## If something goes wrong

* **Check the logs.** They are all in the install folder:
  * build\setup.log: the setup, everything it and its tools said.
  * app\\_springfield.log (online) or app\\_play.log (offline): the game's last session. **Show log** in Tapped Out Settings opens its folder. The session before is kept beside it, with -prev in the name. The first line of app\\_play.log is the address of the local server's dashboard. For information about configuring the local server, refer to sp00nznet's GitHub page: https://github.com/sp00nznet/tsto-springfield
  * app\\_launcher.log: starting the game, before the game's own log begins.
  * app\\_server-play.log (offline only): the local server.
* Before you share a game log, know that it can hold your account id and a temporary sign-in token. It doesn't hold your email address or the login code.
* The build folder is only there to make the next build faster. Delete it to get about 1.5 GB back; the next update then takes longer.

## How it works

The renderer, the simulation and the town are all in one 28 MB ARM64 library inside the APK (libscorpio.so, Bight Games' Scorpio engine). A small Java bridge owns the window, the graphics and the touch input.

The port replaces Android with a Windows host:

* a loader that maps the library;
* a layer that answers the calls it makes into Android's C library, OpenGL and OpenAL;
* a window with mouse and keyboard input.

A lifter converts the ARM64 machine code to C, and an ordinary compiler builds that for your PC's processor. Nearly all of the game's own functions run unchanged. The mouse, the zoom, the store, the job lists and the rest are hooks around them, and a handful of the game's slowest routines (deciding what is on screen, sorting what is drawn, reading its data files) were rewritten for speed, each checked against the original's results. The graphics calls run on a thread of their own.

More detail:

* [CODE-MAP.md](docs/CODE-MAP.md): what is where in the game's code, as found while making the port.
* [docs\triage-libscorpio-arm64.md](docs/triage-libscorpio-arm64.md): measurements of the game's library.
* [androidrecomp\docs](androidrecomp/docs): the loader, the lifter, the runtime and the Android layer. None of that is specific to this game.

## Building from source

The setup is a wrapper around one script. You can run it yourself from a clone of this repository:

1. Run: py setup\install.py APK FOLDER
2. For the offline version, add: --server local

Any Python 3 can start it. It downloads its own Python 3.13 and the same tools as the setup, writes its progress and a full log to FOLDER\build, and can be stopped and run again (finished steps are skipped). setup\make_setup.py builds the setup .exe, with Inno Setup.

## Credits

* **sp00nznet** started this port (tstorecomp) and wrote the kit under it (androidrecomp, folded into this repository with its history). This repository is a fork of that work: https://github.com/sp00nznet
* **The offline server** is sp00nznet's tsto-springfield (https://github.com/sp00nznet/tsto-springfield), based on d-fens' tsto_server (https://github.com/d-fens/tsto_server). It has no licence, so it isn't part of this project: it stays a submodule, and the setup downloads it from GitHub.
* **Project Springfield**, the community server the online version plays on, is developed by **BodNJenie**. TeamTSTO (https://teamtsto.org/) runs its socials. Thank you to BodNJenie and to the TeamTSTO team: **Ethan Primmer**, **Dractiums**, **Solar Dragon**, **Firedtom**, **Rudeboy**, **HellRider**, **Joee** and **Auracle**.
* **zlib-ng** (https://github.com/zlib-ng/zlib-ng) unpacks the game's files. Version 2.3.3 is in androidrecomp/third_party/zlib-ng, unchanged, under the zlib licence.

**Untapped is fully unofficial.** It has no affiliation with Electronic Arts, with sp00nznet, d-fens or anyone else named above, or with Project Springfield. The credits say whose work this builds on or connects to; none of them made, reviewed, endorsed or supports this project, so please don't take problems with Untapped to them.

AI usage: this application was developed with the aid of AI coding tools, but was designed, reviewed, and tested by a human.

## Licence and disclaimer

The code in this repository is MIT licensed; see [LICENSE](LICENSE).

This is a free fan project. *The Simpsons: Tapped Out* and The Simpsons belong to Electronic Arts, Disney and Fox. This project isn't made, endorsed or supported by any of them, or by Project Springfield. It ships no game code, pictures, sounds or other game content.


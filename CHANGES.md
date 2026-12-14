# Changes

## First release (setup 0.9.2), December 2026

The first public version of The Simpsons: Tapped Out: Untapped. It starts from sp00nznet's tstorecomp, which booted the game into the tutorial on Windows with the HUD not yet drawn, and makes it a game you can play from start to end. The work is about 470 commits, from 30 November to 11 December 2026.

### The game plays

- The HUD, menus, the store and dialogs are drawn and work, also after the window is resized or switched to fullscreen.
- Sound, saving, events and quest chains work. Typing into text boxes works, with Ctrl+V to paste.
- Signing in to Project Springfield works, with the code the server emails you.
- Quitting goes through the game's own Quit dialog, and the game waits for its last save to reach the server before it closes.
- The portrait of your Springfield (the camera button in move mode) works: Save puts the picture in your Pictures folder, under Tapped Out Untapped.
- Crashes fixed, among them:
  - a crash when zooming out on a first start, after the house was placed in the tutorial;
  - a graphics buffer freed while still in use;
  - a shutdown crash after everything had been saved.
- Buildings no longer pop out of view at the edge of the screen. The Home Whale draws, and the winter snow no longer covers the town.
- The town loads faster: the game's slowest loading routines were rewritten as readable C++ that does the same work.

### Desktop controls

- A desktop mouse: a click presses what is under it, a drag moves the town, and a right click picks up a building or decoration. Clicks in scrolled lists land on the row drawn there.
- W A S D and the arrow keys move the town.
- The mouse wheel zooms, gliding to each step, also while a building is selected or being moved.
- Escape is the phone's Back button. F11 switches fullscreen. F1 opens the settings.
- The window keeps the monitor's shape when resized, has its own title and taskbar icon, and remembers its size and place.

### Settings, all optional

- Zoom limits further out and further in than on a phone, and the game starts at the zoom it was closed at.
- The floating icons and the land price tags shrink as you zoom out, all of them or by kind, and are easier to click.
- A new store: a category column, a grid of cards, a Featured page and a detail pane. The game's own store stays the default; it now always opens at its first page, and the Kwik-E-Mart popup no longer flashes.
- Rewards in one pile each, collected without waiting.
- Smooth edges, the choice of font, and NoWinter (the town without snow).
- Settings are changed in the F1 panel in the game (four tabs: Look, Controls, Store, Gameplay) or in Tapped Out Settings; each player's settings.ini is their own and starts from settings-default.ini.

### The setup

- A Windows setup builds the game on the player's PC from their own APK: no game files are shipped.
- Two versions: online on Project Springfield, or offline on the player's PC with sp00nznet's server, downloaded from GitHub, and EA's content.
- It brings its own compiler (llvm-mingw) and libraries, checks every download against a checksum, needs no administrator rights, can be stopped and resumed, updates an existing copy without touching the town or settings, and uninstalls with a question about what to keep.

### For developers

- androidrecomp, the kit under the port, is merged into this repository with its history.
- Rewritten from the game's machine code as readable C++: the culling, the store's pages and cards, the lookups by id, the weather grid and the reward arithmetic. Each matches the game's own routine.
- CODE-MAP.md describes what is where in the game's code.
- What does not work yet is listed in README.md.

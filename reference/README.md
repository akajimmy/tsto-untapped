# Reference screenshots

Known-good pictures of the game's screens, for checking the port's layout. All are 1920x1080, the size the port starts at, so a port screenshot and a MuMu screenshot of the same screen can be compared directly.

## mumu (the phone build in MuMu, Nick's real Springfield town)

Taken 2026-11-29 during the MuMu modding (copied from D:\GAMES\_MODDING\TSTO-zoom\shots, where the full sets are) and 2026-11-30 (new). The 2026-11-29 store shots include the MuMu store mods (sort, hide-locked); the layout is the stock one.

| File | Screen | Taken |
|---|---|---|
| town-hud.png, town-hud-2.png, town-hud-now.png | Town with the HUD | 11-29, 11-29, 11-30 |
| town-sidebar.png | Town, sidebar notebook in its TASKS state | 11-30 |
| popup-message.png | Message popup (Sideshow Bob), HUD hidden | 11-30 |
| daily-challenges.png | Daily Challenges (opens by itself at start) | 11-30 |
| event-hub.png | Event hub, Talking Turkey Pt. 1 | 11-30 |
| character-tasks.png | Quest panel from the sidebar (Hank Scorpio) | 11-30 |
| friends.png | Friends map with its own HUD | 11-30 |
| store-front.png | The Store, front page | 11-29 |
| store-categories.png, store-buildings.png, store-characters.png, store-decorations-1.png, store-decorations-2.png, store-events.png, store-homer.png, store-mystery.png, store-quests.png | Store category pages | 11-29 |
| options.png | Options (store gear) | 11-29 |
| quest-1.png, wheel-1.png | Store, quest item focus and wheel scroll tests | 11-29 |
| title-tap.png, boot.png | Title screen, startup | 11-29 |
| kwikemart-error.png | Kwik-E-Mart connection popup (removed by the MuMu mod) | 11-29 |
| zoom-out-0.3.png, zoom-0.9.png | Camera zoom 0.3 and 0.9 | 11-29 |

## port (tstorecomp test build, off-screen runs at 1920x1080)

| File | Screen | Matches MuMu? |
|---|---|---|
| town-hud.png | Town with the HUD | yes |
| store-front.png | The Store, front page | yes (layout identical; content differs: Get Help button, badge) |
| event-hub.png | Event hub, Talking Turkey Pt. 1 | yes, identical |
| event-blackfriday.png | Black Friday 2026 event hub (the top-right icon in that run) | no MuMu picture yet |
| character-tasks.png | Quest panel from the sidebar | to compare |
| friends.png | Friends map | to compare |

Taking more: tools\mumu_shot.ps1 NAME X Y WAIT taps (as a 120 ms swipe) and saves reference\mumu\NAME.png over adb; MuMu has to be running (MuMuManager.exe control -v 0 launch, then the game). Port side: _run.cmd with taps (FRAME-X-Y) and ARC_WINDOW_SCRIPT shot= steps.

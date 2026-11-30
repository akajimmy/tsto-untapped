# tstorecomp code map: what is where in libscorpio.so

All addresses are image offsets in libscorpio.so (Tapped Out 4.69, the copy in work-springfield\lib\arm64-v8a). The lifted C for an address is in androidrecomp\generated, in the function named fn0_ADDRESS.

Each entry says how it is known: **confirmed** (seen in a run: log, trace, watch or save) or **static** (read from the code only; a guess until a run shows it).

## Folders and builds (2026-11-30)

- **stable\**: the build Nick plays. play-native.cmd runs stable\arc_boot.exe and prints stable\BUILD.txt (when it was promoted, from which androidrecomp commit). It changes only through promote-stable.cmd, on Nick's word; demote-stable.cmd puts the previous one (stable-prev\) back.
- **androidrecomp\build-opt**: the test build. _build_opt.cmd rebuilds it; _run.cmd always runs it.
- **testruns\**: test-run logs (NAME.log), last-frame screenshots (shots\NAME.ppm) and the copy of the town kept during a run. Test runs are muted, off-screen, and put the town back when they end.
- **logs\**: server logs from _reset_town.ps1 and _restart_server.ps1. Play logs stay in the root: _play.log, _play-prev.log, _server-play.log.
- **_archive\DATE\**: old logs, data and one-off scripts moved out of the root by _archive_clutter.ps1 (moved.txt lists every file). Nothing is deleted.
- tools\logsum.py names stacks in play logs with stable\arc_boot.map and in test logs with build-opt's map (--map PATH overrides).

## How to look things up

Use tools\re.py (run it with the project's Python, .venv\Scripts\python.exe):

- **fn ADDRESS**: the function containing ADDRESS, one instruction per line, annotated with imported function names (sscanf, difftime, alSourcePlay, ...), strings formed by adrp+add, data slots and what they point to, and names from tools\re_names.txt.
- **callers ADDRESS**: every direct call or branch to it.
- **refs ADDRESS**: every adrp+add/ldr that forms the address, and data slots pointing at it. A function with no callers but a data slot is a virtual method.
- **class SLOT**: the C++ class and method number of a vtable slot (from the typeinfo name).
- **find TEXT**: where a string is and the code using it. **str ADDRESS**: the text at an address. **slot ADDRESS**: what a data slot points to. **import NAME**: an import's PLT stub and its callers.

Add every identified function to tools\re_names.txt (ADDRESS NAME) so it shows up by name everywhere. After re-lifting, delete tools\re_cache.json.

Runtime tools (environment variables for arc_boot, set before run-tsto.bat or play-native.cmd):

- **ARC_TRACE_FN=a,b,c**: a line each time one of those guest functions is entered.
- **ARC_WATCH=ADDRESS**: arguments, return value and a guest backtrace of an indirectly called function (virtual methods, callbacks).
- **ARC_TRACE_CALLS=name,name** with **ARC_TRACE_CALLS_BT=1**: libc and other imports as they are called, with backtraces.
- **ARC_TRACE_DATES=1**: every date the game parses (sscanf) and every mktime call.
- **ARC_MEM_STATS=1**: heap, address space, per-heap and GL counters every 10 to 30 s (on in play-native.cmd).
- **ARC_TRACE_AUDIO=1**, **ARC_AUDIO_PEEK=1**: OpenAL calls; the sound categories' live state (on in play-native.cmd).
- **ARC_TRACE_EXIT=1**: every guest function the exit pause runs.

Debug and test tools added 2026-11-30 evening (all confirmed working in hidden runs win3 and win4):

- **tools\logsum.py LOG**: a short report of a run log: stage timeline with durations, slow frames, window events, memory and fps per minute, failures, how the run ended. **--full** adds every stall, dump and fault report with stacks named: arc_boot.exe frames become guest functions through the linker map (androidrecomp\build-opt\arc_boot.map, so use it with the build that wrote the log), and known ones get their re_names.txt name. **--sym OFFSET** names one arc_boot.exe offset.
- **Thread report**: the stall watch (no frame for ARC_STALL_SECONDS, default 30) now reports every live guest thread: the import it is inside and for how long (or "in guest code"), its host stack, and its guest frame chain. The host stack of a lifted thread IS the guest call stack, exact even when the guest frame chain is broken (it was, in the 16:23 maximize stall).
- **ARC_DUMP_REQUEST=PATH**: the same report on demand: create that file and the running game writes the report to its log and deletes the file. play-native.cmd sets it to _dump.request beside the script, so a session that looks stuck can be inspected without touching its window.
- **ARC_HIDDEN_WINDOW=1**: the test window is created hidden, given no taskbar button and no focus, moved left of the whole desktop, then shown (renders normally). _run.cmd sets it by default; ARC_HIDDEN_WINDOW=0 shows the window.
- **ARC_WINDOW_SCRIPT=FRAME:ACTION,...**: window actions in a test run: maximize, restore, minimize, size=WxH, shot=FILE.ppm (screenshot of that frame). In a hidden run maximize and restore are refused (Windows would put the window on a real monitor); use size=WxH.
- **[window] log lines**: every window state change (shown, maximized, minimized, restored, focus gained or lost, resized, moved) and each OGLESResize call with how long the game took.
- **ARC_STAGE_CONSOLE=1**: stage and slow-frame lines in the launching console (play-native.cmd sets it).
- Lead from the first dump (confirmed in win3, at DLCTask): the render thread was inside DSA_verify (libscorpio 0x158d9b8, called from 0x7236b0), a signature check during the pre-title load. Candidate for the intermittent 5 to 8 s pre-title stall; not measured yet.

## Lifecycle (JNI entry points)

- jni_pause 0x145edc8: App_Get 0x13c8e84, then App_OnPause 0x13c9954, which calls the game object's (+0x358) virtual 0x18 (fn 0x9d8a30, which calls Sound_OnPause_SuspendDevice 0x726e00) and sets the paused flag +0xedb. **Confirmed** by ARC_TRACE_EXIT. It does not save and does not touch the sound categories' mute flags.
- jni_resume 0x145edec: App_OnResume 0x13c9990, the game object's virtual 0x20, clears +0xedb. **Static.** The port calls it once after load (arc_boot), currently switched off for the music diagnostic (ARC_NO_RESUME in play-native.cmd).

## Fonts (confirmed)

- FontChooser 0x9d965c: picks helveticaneue.ttf when byte +0x6e of the settings object at *0x1adea98 is 0, comiccrazyrevised.otf otherwise.
- Config_ApplyCustomFontFlag 0x7a2988 sets that byte from the server key CustomFontEnabled (Config_GetBool 0xda9874; a missing key reads 0). When the flag changes it rebuilds the fonts: FontManager_Get 0x13c86c8, ClearFileCache 0x9d55cc, RegisterFonts 0x9d5738, then 0xe955ec and 0xa603bc.
- The font manager caches open font files by name (+0x108). DLCTask remounts core/res-core (Packs_RemountCoreResCore 0xd7d82c, from 0x729674), which closes the pack under those files. Without a rebuild after the remount, the next new font size reads 0 bytes (Font_StreamRead 0x1427b54), FT_Open_Face 0x147b94c returns no face, and Font_SetCharSize 0x1427be4 reads through null. Fix: arc_boot runs the rebuild once after Load Completed (ARC_FONT_REBUILD_AFTER_LOAD).

## Event and season dates (confirmed)

- Date_Parse 0xe22348: sscanf "%d-%d-%d %d:%d:%d" into a struct tm, year minus 1900, month minus 1, then Date_TmToTime 0xe21e90 (the game's own timegm). A failed parse leaves zeros, which is year 0, far in the past.
- Requirement_TimeWindow 0x73b54c reads startDate / endDate and asks Date_NowInWindow 0xe22488: start before or at now, now before end, 0 meaning no limit. It compares with **difftime**, which returns a double.
- difftime was bound through the integer bridge, so its result never reached the guest's d0 and every event and season check was random: Breakout Bounty convicts, Thanksgiving quests deleted, spring butterflies, blizzards. Fixed in shim_math.cpp (difftime is a context native). Other difftime user: 0x172e374.
- Any import that RETURNS a float or double needs a context native, even when its arguments are integers.
- Dates come from the gamescripts: dates.xml and each EVENT_dates.xml, with placeholders __EVENT_GameConfig:Dates:NAME__ filled from the server's gameplayconfig first, then from EVENT_gameconfig.xml defaults. Project Springfield schedules its events by editing those defaults in its gamescripts revision (r3606561736): ColdTurkey (Thanksgiving) 2026-11-18 to 2026-12-02, XMAS2017 Dec 2025 to Jan 2026, seasons in dates.xml, and others.

## Saving (confirmed)

- The game uploads the town on a timer: Game_Init 0xdd66d0 reads ServerSaveInterval (client config) and passes it to the game object's virtual 0x410; missing or 0 means the game's own default, 10 seconds. LocalSaveInterval (10) is the local save to work\assets\save\.
- At every launch the game downloads the server copy (GET protoland) and uses it, not the newer local save. The local server used to send 100 s; now 10.
- The save worker: SaveWorker_Loop 0xdcaa34, SaveWorker_Step 0xdcaa9c (logs "Server save on thread!" and "Server save Done!").
- On close arc_boot hides the window, mutes the sound, and keeps the game running until one more "Server save Done!" (at most 15 s), then calls jni_pause.

## Audio

- OpenAL: the game imports 33 OpenAL functions; the port implements them on XAudio2 (androidrecomp\runtime\shim_audio.cpp). Audio_OpenDevice 0x13f70bc calls alcOpenDevice. **Confirmed.**
- Settings_ApplyAudioPrefs 0x12d2534 reads four Java preferences through static JNI calls: getBooleanPreference(String) play_music and play_sfx, getFloatPreference(String) slider_music and slider_sfx. No default is passed; the defaults live in the APK's Java. The port answers from work\assets\prefs.txt, then ARC_PREF_KEY (run-tsto.bat sets play_music, play_sfx true and both sliders 1.0). Float-returning JNI calls (CallFloatMethod and the rest) were not handled at all before; they now answer in v0. **Confirmed** (log lines [jni] getBooleanPreference and getFloatPreference).
- Sound manager: singleton at *0x1adff68. +0x4c sfx volume, +0x50 music volume (Sound_SetSfxVolume 0x726ee0, Sound_SetMusicVolume 0x726f00), +0x54 "push to mixer" flag, +0x60 the mixer, +0x40 mute refcount, +0x44 pending releases.
- Mixer: category pointers from +0x28 to +0x30. A category's gain (Category_EffectiveGain 0x13e6fec) is 0 if +0x41 (muted) or +0x42 (paused) is set, else volume +0x44 times every modifier in its set (+0x10, values at node +0x28) times the master pair. Category_Mute 0x13e7074 and Category_Unmute 0x13e70c0 set and clear +0x41 and push the gain to each sound (Sound_ApplyGain 0x13e75ac).
- Muting music is refcounted: Sound_RequestMute 0x727010 mutes on the first request and adds 1 to +0x40; Sound_ReleaseMute 0x726e80 adds 1 to +0x44; Sound_Update 0x726f6c (each frame, from Game_UpdateFrame 0x9d4f70) subtracts +0x44 from +0x40 and unmutes when it reaches 0. **Static.**
- Who requests and releases (static, class names from vtables): LoadingState enter 0x122a74c and exit 0x122bd84; GameState enter 0x1235a74 and method 8 0x123d824; FriendState enter 0x12325a0 and method 8 0x1234758; TriggerVideoAction start 0x11fc2f4 and end 0x11fc548; 0x105b2f0 (called from 0xe5e09c, 0xe5e694) and 0x105bfec.
- Mute all / unmute all (Sound_MuteAll 0x727050, Sound_UnmuteAll 0x72706c) are only used by GameState_Scratch (0x8556cc / 0x856984) and GameState_Minigame (0x965aa0 / 0x965ef4).
- The mute refcount balances in play (confirmed, ARC_TRACE_FN): each LoadingState mutes on enter and releases on exit; entering the town requests one more mute, released by GameState method 8 (0x123d824, every frame) once the game controller's state +0x88 reaches 4 (the end of the load fade, counted down in Game_UpdateFrame 0x9d4f70) and the GameState's "loading sequence pending" flag +0x173 is set. Categories then read muted 0. An early user session read muted 1 throughout; not explained, and not seen again.
- **Music silence, FIXED 2026-11-30 (confirmed):** the music was muted-then-NaN, not muted. The port's OpenAL kept only gain, pitch, buffer and looping, and answered 0 for every other attribute. The game's sound controller BGStreamingOALSoundController (vtable 0x1a50a78 area) reads back what it set: its gain setter (method 16, 0x13ed310) applies a volume only if AL_SOURCE_RELATIVE (0x202) reads 1; its positional gain (0x13ed4bc) computes (d^2 - ref^2) / (max^2 - ref^2) from AL_REFERENCE_DISTANCE 0x1020, AL_MAX_DISTANCE 0x1023, AL_ROLLOFF 0x1021 and the position (0x1004). With all of them 0 the music gain was 0/0 = NaN, which XAudio2 plays as silence. Now every source attribute, position, direction and velocity, and the listener's, read back what the game set, with OpenAL's defaults when unset; NaN or negative gains are rejected like OpenAL does. Music fades in from 0 to 0.8 after load (snd2 run).
- Telemetry: ARC_AUDIO_PEEK prints the manager, every category (muted, paused, volume, modifiers, master pair) and its instances, plus per source the game's gain, XAudio2's voice volume, state and queue (ShimAudioReport).
- The port calls jni_resume once after Load Completed, as a phone does at startup (arc_boot; ARC_NO_RESUME=1 skips). Music works with or without it; kept for lifecycle parity.

## Graphics (confirmed)

- The game draws about 270 times a frame from client-side arrays. The GL shim tracks buffer bindings and attribute pointers itself (no glGet per draw) and must mirror GL's rules: deleting a buffer detaches it from attributes still reading it. Missing that crashed nvoglv64.dll on a Daily Challenges "Go to" (an attribute offset 0xc read as an address).
- Every guest call runs on one long-lived thread. A thread per call made the NVIDIA driver keep per-thread memory (about 100 MB a minute) and capped the frame rate at about 10 fps.

## Startup and load speed (confirmed 2026-11-30, hidden runs hash1 to hash4)

- Timeline of a launch: title screen (FrontEndState) at about 9 s; the town load is LoadGameTaskList, from the tap to MainState > GameState. All loading runs inside single render frames, which is why the donut only moves between them: one frame can take several seconds.
- Town load went from 41.6 s (prof1) to 16.2 s (hash4); launch to in-game from 54.6 s to 26.7 s. Three port costs fixed, all in androidrecomp:
- Import calls: arc_dispatch_miss in runtime\arm64_runtime.c scanned the context-native table and then the native table linearly on every call out of the guest. Now two hash tables (arc_find_ctx, arc_find_native).
- Indirect calls into lifted code (virtual calls) did a binary search over about 70k functions each time. arc_dispatch_lifted in generated\dispatch.c now has a per-thread target cache (t_dispatch_cache, 8192 slots). The same change is in tools\lifter.py, so a regenerated dispatch.c keeps it.
- arc_frame_note (every lifted function entry, ARC_FRAMES build) now tests one flag unless a trace or census is asked for; the 16-entry crash ring is still recorded.
- What the load itself does (the game's own work, not port cost): the XML attribute value getter 0xd9fa8c (decodes entities lazily with strncmp against quot, amp, apos, lt, gt) runs about 30M times in the first load frame; 0xda31e0 is the attribute lookup. 0xfc776c is a one-instruction virtual getter (returns 6) called 65M times in one frame; 0x10d5868 similar, 55M. Their callers are not identified yet.
- Tools: ARC_SLOW_FRAME_MS=N logs frames over N ms as [slow]; with ARC_FN_CENSUS=1 each slow frame also gets a top list of guest functions (ARC_FN_CENSUS_TOP=N). [stage] lines come from the game's SetNextState log. ARC_STAGE_CONSOLE=1 echoes stage and slow-frame lines to the launching console (play-native.cmd sets it).

## Window size (confirmed 2026-11-30, hidden runs win3 and rs1)

- OGLESResize (JNI, 0x145fa74, static reading): stores the size at App +0x60 and +0x70 (App_Get 0x13c8e84, then 0x13c994c), clears 32 bytes at 0x1b00d58, and calls virtual slot 0x38 of the object at 0x1b009f0 with 0. Returns at once (0 ms measured).
- What a resize does in a run: the town camera follows the new size (more of the town shows; nothing is rescaled), but the HUD keeps its launch layout (1600x900: bottom and right HUD cut off; 2560x1377: HUD gone) and one full-screen layer still covers only the launch-size rectangle, leaving a visible seam. Back at the launch size everything is correct again.
- The Java width and height fields (GetIntField) are read once at launch and never again after a resize (logged per size change). The port now answers them with the current size anyway (ShimSetScreenSize); it changes nothing visible.
- OGLESInit (JNI, 0x145f9d4, static reading): stores the size at App +0x70, builds a 0x80-byte display object (constructor 0x1460b00), installs it as the current one at 0x1b009f0 (0x1444440: the old one hands its state over through virtual 0xd0 / 0xc8, then is destroyed), and 0x14444c8 passes it to about 25 subsystems in turn. Then 0x1444090 on the singleton at 0x1ae5ff8, and the display object's virtual 0x10.
- Calling OGLESInit again before OGLESResize (ARC_RESIZE_REINIT=1, off by default) does not relayout anything: the seam and the HUD stay as they were (run ri1, confirmed).
- UI screens are laid out for the size current when they are created: a popup opened after a resize was centred correctly at 1600x900 and at 2560x1377 (runs rs1, ri1). The HUD is built once at town load and is not rebuilt. While a popup is open the game hides the HUD; screenshots for HUD checks must be taken with no popup up.
- **The hang after maximizing (16:23, 17:52, 18:03) was the port's own telemetry, not the game** (confirmed from the 18:03 thread report): the window thread was blocked in HeapSummary (arc_boot main+0x5522), called every 30 s for every heap in the process by the ARC_MEM_STATS memory walk, while the game thread sat idle waiting for its next frame. HeapSummary takes each heap's lock, including the graphics driver's; around a maximize a thread holding one of those locks needs the window thread to answer, and the window thread is waiting for the lock. Test runs never set ARC_MEM_STATS, which is why they never hung. The per-heap pass is now opt-in only (ARC_HEAP_SUMMARY=1).

## UI menus (confirmed 2026-11-30 evening, runs peek3, pp1, pp2, hide1, m75, rl1 to rl5)

- **MenuManager**: one object, pointer at the global 0x1ae0128 (created by 0x129255c, 0x628 bytes, no vtable). Menus by id 0 to 0x9a (155 ids) at +0x80 + id*8. Current UI size (ints, larger side first) at +0x598 / +0x59c, UI scale at +0x5a8, UI scene root at +0x558. Menu names by id: the string table at 0x1a41fd0 (e.g. 2 eMenu_MainHUD, 75 eMenu_HUDFriendPoint).
- **ShowMenu(manager, id, iMenuResourceProvider*, bool, bool, bool)**: 0x1292e70 (its own debug string names it; logs "Show Menu - ID:%d ( %s )"). Creates the menu if needed, then the layout helper 0x1293354 sets the menu's size (+0x94/+0x98) and, only if the menu is not already showing, builds and lays it out (virtual +0x10 of the menu, e.g. 0xbbe938, down to element layout 0x140fd4c).
- **GetMenu(manager, id, create)**: 0x1293234 (creates without showing).
- **HideMenu(manager, menu, id)**: 0x129439c: posts game event 0xe4 with the id, detaches the menu root from the scene (+0x558, virtual 0xb8), calls the menu's Hide (vtable +0x30, method 6; base 0x1283c80 clears +0xa5, tells the manager, destroys the root node at +0x10).
- **A menu object**: vtable at +0, root UI node +0x10, provider +0x28, manager +0x30, id +0x80, size +0x94 (2 floats), showing flag +0xa5 (byte).
- Classes seen on screen in town (id: class): 2 CustomHUDMenu, 3 CustomHUDSidebar, 12 GenericMessageNoTitle (popup), 24 CustomBottomButtons, 25 CustomSpecialEventsButtons, 71 CustomToolMenu, 75 CustomFriendPointMenu; many DataDrivenMenuEntry. ARC_PEEK_UI=FRAME lists every menu with its vtable; tools\re.py class VTABLE+0x10 names it.
- **HUD handler** (class HUDHandler; FriendHUDHandler and PeerHUDHandler share the methods): the per-frame HUD controller 0x1255858 (from Game_UpdateFrame). On town entry it creates menus 2, 25, 71, 75 with GetMenu (0x12517b0) and keeps them at +0xf8, +0x118, +0x120, +0x128; its show block 0x12575c0 calls ShowMenu 2, 25, 71, 24 and (if the sidebar is on) 3, all with provider 0. When a popup opens it hides the HUD (frame 1111 in hide1, inside 0x1255858); when the popup closes, method 20 (vtable +0xa0, 0x1252644) shows every HUD-family menu that is not showing, each with its own data (menu 75 builds its currency counts first).
- **Resize behaviour**: the renderer (BGOGLES2Renderer, resize = method 7, 0x1460ce0) sets the viewport and calls the manager's resize 0x12928e8, which writes the new size into every menu (+0x94) and rebuilds fonts. A menu that is showing does not re-lay itself out; one shown afterwards does (a popup closing after a resize brings the HUD back correctly laid out, pp1).
- **Working (runs hh1, pd1): HUD relayout on resize** = the HUD handler's own pair, HideHUD 0x12552c4 (handler) then method 20 (vtable +0xa0, 0x1252644). The handler is the provider kept at the HUD menu's +0x28. Three resizes in a row (1600x900, 2560x1377, 1920x1080) relaid the whole HUD for each size. When any non-HUD menu is open (popup, store) nothing is done: the game re-lays out the HUD itself when it closes. Still behind ARC_RESIZE_RELAYOUT=1 until the popup-open path has been seen in a run.
- **The seam, FIXED (runs seam1, popup1)**: every render state copies the default viewport (globals 0x1b00a10 x, 0x1b00a14 y, 0x1b00a08 w, 0x1b00a0c h; set by SetDefaultViewport 0x144541c, which the renderer resize calls) when it is created (constructor 0x14445a8, rectangle as 16-bit values at state +0x58..+0x5e), and the per-batch state apply 0x1444dc0 turns that copy into the scissor each frame (clamped to App display +0x70, cached at +0x34..+0x40). The town's states are created at town entry (0x10ff01c and others), so after a resize they clip roads, ground and characters to the old size; buildings use a state that follows. The scissor reaches BGOGLES2Renderer's scissor method 0x1461558 (virtual, vtable slot 0x1a55b38, no direct callers), which treats (0, 0, current size) as the whole screen and otherwise calls glScissor(width - (w + x), y, w, h). Fix: arc_boot overrides 0x1461558 (arc_register_override, see "Mod hooks") and passes a request for (0, 0, any earlier screen size) on as (0, 0, current size). ARC_SCISSOR_FIX=0 turns it off. The game's own per-state reset (0x14453e8, copies the current defaults into a state) exists, but the town's states are not reachable from outside.
- Earlier notes on the seam (run tr3, tr5): a tiled backdrop, texture 13, about 56 opaque 6-index quads drawn first in the frame, covers only the launch-size rectangle; outside it a flat colour (program 7, 0.635 0.808 0.886) shows. The quads are batched sprites flushed by 0x143c6c8 (from 0x14465dc in the frame render), so the owner that queues them is not on the draw's stack; it is one of the one-time readers of the renderer size at town entry (list from run rw1 in the session notes: 0x140429c, 0x11e12b0, 0x105b2f0, 0xe19d78, 0x1240cd8, 0x1240f6c, 0xe1f60c, 0x11b28c0, 0x1421f38, 0x10544e4, 0xe1f548, 0x127922c). Next: watch the backdrop's vertex data or the batch queue for texture 13.
- Earlier attempt, kept for the record: relaying out the HUD on resize. MenuManager::HideMenu on each showing menu plus HUDHandler method 20 hid the HUD and popup without bringing them back visibly, and faulted on the third resize (0x141cb08, UI node walk). The hide to pair with method 20 is the HUD handler's own popup hide, still to be found. Kept as ARC_RESIZE_RELAYOUT=1, off by default.
- Also stale after a resize: the squared screen diagonal in town units cached at 0x1adfb88 by 0x71b8f0 (camera singleton 0x1adfb90, screen to town 0x105d7e0), and one full-screen layer that keeps the launch rectangle.

## UI layout: files, element tree, positions (2026-11-30)

- **Layout files** (game data, in the game scripts package work\assets\dlc\Main\gamescripts-r..., file 1 is a zip; more in event packages): .mnt lists a screen's elements, .mns its resources. 199 .mnt and 67 .mns in the scripts, e.g. mainhud.mnt (182 lines), movemode.mnt, questtrackprogresspanelmenu.mnt. The store's cards are drawn by code, not from a file (MuMu notes, D:\GAMES\_MODDING\TSTO-zoom\STORE-LAYOUT.md).
- **Format**: StartGroup "Name type ..." / EndGroup nest elements; StdLayer "Name type texture flags", {x0,y0,x1,y1} is one element with its rectangle on the design canvas; TextLayer adds alignment and a second rectangle. The root line gives the canvas and mode, e.g. StartGroup "MainHUD 960 640 resize" (960 x 640 canvas; mode resize or fixsize, parsed at 0x140d180 and passed with the size to 0x1414990). Anchoring: StdLayer "set anchor position X Y" pins a group to a fraction of the screen (0 1 = bottom left); an invisible anchor element (BSE_GENR_Anchor, hide) at a design rectangle plus "set canvas NAME" and "set anchor object NAME" make the group's elements position relative to it. Branches: "start branch", "else branch", "end branch". The parser matches single words ("canvas" at 0x140edec).
- **Element classes** (confirmed, ARC_UI_DUMP): type g = BGMenuGraphic (vtable 0x1a51a80), r = BGMenuRect (0x1a51b78), f = BGMenuSlider (0x1a51d50), t = BGMenuTextLine (0x1a51310), b = BGMenuButton (0x1a518b0), c = BGMenuContainer (0x1a51c48). A menu's root element (menu +0x10) is a BGMenuContainer.
- **Element fields** (confirmed unless marked): 4x4 transform from +0x8, translation x at +0x14, y at +0x24, z at +0x34 (screen pixels, whole numbers); scale at +0x70 / +0x74; drawable byte +0xd1; type flags +0xb0 (g 0x8, r 0x30, f 0x104, t 0x110, b 0x24, c 0x2). Children: element +0xe0 points at a list whose first two words are begin and end (BGMenuContainer methods load it). SetPosition(element, x, y, z) = 0x13fb7f0 (rounds to whole pixels, rebuilds the matrix when a scale is set, 0x13dfe80, and clears dirty byte +0xd3).
- **Building**: a menu's build method (base 0x129b9cc, vtable +0x10) loads its layout (0x14096d0 / 0x14096e4 -> 0x141c4ac); 0x140fd4c works out the canvas-to-screen mapping from the menu's size (+0x94) and the canvas size, and elements are placed once with SetPosition. Nothing re-places an existing tree: the UI manager's resize only stores the new size.
- **Positions** (confirmed for the main HUD at 1920x1080): UI scale 1.5; an element's screen position = its anchor element's screen position + (its design position - the anchor's design position) x 1.5. XPProgressBar {121,568,...} under the bottom-left anchor at design (2,635), screen (4,1072): (183, 972) in the dump. So a resize realignment is: move each anchor group by (anchor fraction x size change) and shift its elements with it.
- **Anchors at build time** (static reading): the "set" handler 0x140edec matches area, anchor (object 0x1414b9c, screen 0x1414b40, position 0x1414bf8), canvas, const, arealocal. The layout builder keeps a stack of open groups (builder +0x8 = end of the stack; the current group is the last entry) and passes each directive to the current group's virtual method (+0x68 anchor position, +0x58 anchor object, +0x48 anchor screen, +0x40 area). Those group objects are the builder's own, not the elements: BGMenuContainer's method at +0x68 (0x1405200) is something else, the top-left of its children (minimum of child position plus offset). Open: whether the anchor ever reaches the elements. If it does not, a realignment can take each group's anchor from the screen's .mnt file and match the file's groups to the element tree in order (the dump shows the same order as the file).
- **Tools**: ARC_UI_DUMP=FRAME prints every showing menu's element tree (class vtable, position, scale, drawable, flags); tools\vtmethods.py VTABLE lists a class's virtual methods with their first instructions.

## Mod hooks (tool, confirmed 2026-11-30)

- **arc_register_override(address, fn)** (runtime\arm64_runtime.c): a host function replaces a guest function whenever the game reaches it through a pointer (virtual call, callback). It may change the arguments in the context and call the original with arc_call_original(c, target). Direct calls between lifted functions are plain C calls and are not seen; tools\re.py callers ADDRESS shows whether a function has any. First use: the scissor fix above.
- **Mouse wheel** (runtime\window.cpp): in town (only HUD-family menus showing) a notch is a two-finger pinch around the cursor, the game's own zoom gesture; with any other menu open it is a vertical drag (scrolls lists). Touches carry a finger index (App::PointerPressed 0x13c9a70 queues kind, x, y, id). ARC_WHEEL_ZOOM=0 keeps the wheel as a scroll. Test runs: ARC_WINDOW_SCRIPT step wheel=N@XxY.

## Data watchpoints (tool, confirmed 2026-11-30)

- **ARC_HWWATCH**: CPU debug registers on the guest thread; every code location reading or writing the watched bytes is logged once with its call chain, and counted. Presets: screen (display size fields), hud or hud+0xOFF:LEN (a field of CustomHUDMenu), ui+0xOFF:LEN (a field of the MenuManager); or up to four raw addresses 0xADDR:LEN. ARC_HWWATCH_FRAME=N arms it at frame N. Read results with tools\logsum.py LOG --hw (names every frame). Hidden runs cannot maximize (Windows would move the window onto a monitor).

## Other confirmed facts

- Breakout Bounty convicts: character 248003 EscapedConvict; the special event 248000 (specialeventlist.xml) spawns one every 75 s while running (SpawnOverTime); tapping one spawns three more.
- Java isThreadComplete (0x12d3328) gates the DLCTask remount of core/res-core.
- The timezone data import is an 8-byte long (seconds west); the port had a 4-byte zero.

// settings_panel.h -- the F1 settings panel (local, 2026-12-03, Nick: "a basic F1 overlay settings panel for my
// mods", "like an overlay that appears within the game window", "make it look nice, but simple"; style C of
// tools\mock_settings_overlay.py, his wording for each setting).
//
// The port draws it over the game's frame; the game keeps running under it and gets no input while it is open.
// Each change is written to settings.ini (ARC_SETTINGS_INI) at once. Settings the mods can take while running are
// applied at once through LiveSetting, which the mods' Setting() and the host read before the environment; the rest
// say "next start".
#pragma once

namespace arc {

// A setting's value: the panel's live value when it has set one (an empty value means unset), else the
// environment's. Safe from any thread; the returned string stays valid for the life of the process.
const char* LiveSetting(const char* name);

bool SettingsPanelOpen();
void SettingsPanelToggle();
// One SDL event (an SDL_Event*), window pixels w x h. True when the panel took it (the game must not see it).
bool SettingsPanelEvent(const void* sdl_event, int w, int h);
// Over the finished game frame, with the GL context current, before the screenshot and the present.
void SettingsPanelDraw(int w, int h);
// The Game Font setting changed: the host runs the game's font rebuild (once per call that returns true).
bool SettingsPanelTakeFontChange();
// Test tooling: a left click at window pixels x, y, as if from the mouse.
void SettingsPanelClick(int x, int y);

}  // namespace arc

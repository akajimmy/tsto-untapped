// download.cpp -- a content download of 100 MB or more gets its "Continue" dialog (local, 2026-12-09).
//
// The download manager's update (0x733e64) starts a download by itself while less than 100 MB (0x19000 KB) is
// missing. From there on it first asks with the UI_LargeDownload dialog (0x736aac), and it only shows that dialog
// when its flag 21 is set. The one place that sets flag 21 is the end of the age check state (CoppaVerifyState's
// update, 0x792dac). On 2026-12-09 the port never entered that state, so the town load waited forever with nothing
// on the screen, and this mod set the flag at the first frame with the game's own setter.
//
// 2026-12-15: since the server settings are matched to the device (2026-12-14, CODE-MAP "Server setting overrides"),
// the age check DOES run, in the first load of a session, and a new player's first start needs both: the date of
// birth screen and the large download. With the flag set at frame 0 the download dialog (menu 14) opened first and the
// date of birth screen was drawn over it: the Month and Year boxes did not answer (a press on Year went to a button
// of the hidden dialog) and Confirm never appeared, so a new install could not get past that screen. On a phone the
// order is the game's: the age check, then its end sets the flag, then the dialog.
//
// So the flag is now set here only when the game is not going to set it itself:
//   * nothing is done until the manager is at the point of asking (100 MB or more missing, flag 21 clear);
//   * while the game says the age check applies (0x74d87c, the test it adds the state by) and the state has not run
//     yet, wait for it;
//   * while the state is running (its update was called in the last second), wait: the player may be on its screen
//     for as long as they like, and its end sets the flag;
//   * otherwise, after two seconds of loading at that point, set the flag: the age check is off on this server, or
//     it ended without setting the flag.
// The dialog, its answer and the download are the game's.
// The hook is on LoadingState's update, which calls the manager's update: the manager's own is called directly from
// the generated code, where a hook on it is not reached.
// ARC_LARGE_DOWNLOAD=0 turns it off. CODE-MAP "Large content downloads".

#include <cstdint>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

constexpr uint64_t kLoadingUpdate = 0x122b878;    // LoadingState::Update(this, seconds), every frame of a load
constexpr uint64_t kDownloadManager = 0x1adf010;  // the download manager, 0 until something asks for it
constexpr uint64_t kDownloadSetFlag = 0x728d64;   // download manager set flag(this, number, on)
constexpr uint64_t kDownloadFlags = 0x6c;         // the flags, one bit each
constexpr uint64_t kMissingKb = 0x68;             // KB still to download
constexpr uint32_t kAskFromKb = 0x19000;          // the manager asks from 100 MB on
constexpr uint64_t kMayAsk = 21;                  // the dialog may be shown
constexpr uint64_t kAgeUpdate = 0x792dac;         // CoppaVerifyState::Update(this, seconds)
constexpr uint64_t kAgeApplies = 0x74d87c;        // () -> the age check applies on this server and region
constexpr long kAgeQuietFrames = 60;              // the age state counts as running this long after its last update
constexpr long kWaitUpdates = 120;                // loading updates at the point of asking before the flag is set here

long g_age_last = -1;   // frame of the age state's last update, -1 = it has not run in this session
long g_waited = 0;      // loading updates spent at the point of asking
int g_said = 0;         // which wait was last logged (1 not started, 2 running), so each is logged once

void AgeUpdateHook(Hooked& h) {
  if (g_age_last < 0) Log("[mods] large downloads: the game's age check is running (frame %ld)\n", FrameNumber());
  g_age_last = FrameNumber();
  h.Original();
}

void LoadingUpdateHook(Hooked& h) {
  const uint64_t manager = Ptr(At(kDownloadManager));
  if (manager && !(Get<uint32_t>(manager + kDownloadFlags) >> kMayAsk & 1)) {
    if (Get<uint32_t>(manager + kMissingKb) < kAskFromKb) {
      g_waited = 0;
    } else {
      ++g_waited;
      const long frame = FrameNumber();
      const bool age_running = g_age_last >= 0 && frame - g_age_last < kAgeQuietFrames;
      // The game's own test is asked twice a second, not every frame.
      static bool applies = false;
      if (g_waited % 30 == 1) {
        const Result r = CallHooked(kAgeApplies);
        applies = r.ok && (r.x0 & 1);
      }
      if (age_running) {
        if (g_said != 2) Log("[mods] large downloads: waiting for the age check to end (frame %ld)\n", frame);
        g_said = 2;
        g_waited = 0;
      } else if (applies && g_age_last < 0) {
        if (g_said != 1) Log("[mods] large downloads: the age check applies, waiting for it to start (frame %ld)\n", frame);
        g_said = 1;
      } else if (g_waited >= kWaitUpdates) {
        Call(kDownloadSetFlag, {manager, kMayAsk, 1});
        Log("[mods] large downloads: the game may ask (frame %ld; %u KB missing, age check %s)\n", frame,
            Get<uint32_t>(manager + kMissingKb), g_age_last >= 0 ? "ended without allowing it" : "not on this server");
      }
    }
  }
  h.Original();
}

}  // namespace

namespace detail {

void InstallDownload() {
  if (SettingOff("ARC_LARGE_DOWNLOAD")) return;
  Hook(kLoadingUpdate, LoadingUpdateHook);
  Hook(kAgeUpdate, AgeUpdateHook);
}

}  // namespace detail
}  // namespace mods

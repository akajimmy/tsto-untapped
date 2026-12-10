// download.cpp -- a content download of 100 MB or more gets its "Continue" dialog (local, 2026-12-09).
//
// The download manager's update (0x733e64) starts a download by itself while less than 100 MB (0x19000 KB) is
// missing. From there on it first asks with the UI_LargeDownload dialog (0x736aac), and it only shows that dialog
// when its flag 21 is set. The one place that sets flag 21 is the age check state (CoppaVerifyState's update,
// 0x792dac), which the port never enters, so the town load waited forever with nothing on the screen. This sets the
// flag with the game's own setter; the dialog, its answer and the download are the game's.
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
constexpr uint64_t kMayAsk = 21;                  // the dialog may be shown

void LoadingUpdateHook(Hooked& h) {
  const uint64_t manager = Ptr(At(kDownloadManager));
  if (manager && !(Get<uint32_t>(manager + kDownloadFlags) >> kMayAsk & 1)) {
    Call(kDownloadSetFlag, {manager, kMayAsk, 1});
    Log("[mods] large downloads: the game may ask (frame %ld)\n", FrameNumber());
  }
  h.Original();
}

}  // namespace

namespace detail {

void InstallDownload() {
  if (SettingOff("ARC_LARGE_DOWNLOAD")) return;
  Hook(kLoadingUpdate, LoadingUpdateHook);
}

}  // namespace detail
}  // namespace mods

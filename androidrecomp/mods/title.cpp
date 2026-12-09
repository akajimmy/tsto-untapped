// title.cpp -- straight into town: no "tap to continue" on the title screen (local, 2026-12-02, Nick: "skip the tap
// to continue and load straight into town", and not by letting it load and simulating a tap).
//
// The game has its own way to leave the title without a tap (CODE-MAP "Title screen skip"): FrontEndState's update
// (0x122ff54, vtable 0x1a3f920) checks its byte +0xaa ("continue requested"); when set it clears it and calls the
// TapToContinue state's own tapped method (0x7cf0e8: hides the title, logs "TappedToContinue", sets +0x21), after
// which that state's update (0x7cee8c) starts the town load. The game sets +0xaa itself in 0x75d26c, when it sends
// the player back to the front end to continue at once. This mod sets the same byte once per launch, as soon as the
// TapToContinue state has been entered: a hook after its OnEnter (0x7ced58, vtable 0x19e9918 method 3). The
// FrontEndState is that state's parent (+0x10). Later visits to the title (after a logout) are left alone.
// ARC_SKIP_TITLE=0 turns it off, and run-tsto.bat then taps the title as before (ARC_AUTO_CONTINUE).

#include <cstdint>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace {

constexpr uint64_t kTapToContinueOnEnter = 0x7ced58;  // FrontEndState_TapToContinue::OnEnter(this)
constexpr uint64_t kStateParent = 0x10;               // BGState: the state machine that owns it (FrontEndState)
constexpr uint64_t kFrontEndContinue = 0xaa;          // FrontEndState byte: continue requested (read by 0x122ff54)

bool g_done = false;

void TapToContinueEnterHook(Hooked& h) {
  const uint64_t self = h.X(0);
  h.Original();
  if (g_done) return;
  g_done = true;
  const uint64_t front_end = Ptr(self + kStateParent);
  if (!front_end) {
    Log("[mods] title skip: no front end state, title left as it is\n");
    return;
  }
  Ref<uint8_t>(front_end + kFrontEndContinue) = 1;
  Log("[mods] title skip: continue requested at frame %ld\n", FrameNumber());
}

}  // namespace

namespace detail {

void InstallTitle() {
  if (SettingOff("ARC_SKIP_TITLE")) return;
  Hook(kTapToContinueOnEnter, TapToContinueEnterHook);
}

}  // namespace detail
}  // namespace mods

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
#include "mods.h"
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

// The date of birth screen of a first start (menu 66, eMenu_COPPAVerification) is a panel of 1440 x 806 pixels whatever
// the window, so in a 1280 x 720 one its title, tick box and Confirm button hung over the edges (2026-12-17). The game's
// layout routine 0x1293354 has a scale for that (manager +0x5a8, normally 1): the menu is laid out on an area that much
// larger and its root shrunk to the window. This hook sets it for this one menu while it is laid out. The resize code in
// arc_boot.cpp asks SmallWindowScale too. ARC_FIT_AGE_SCREEN=0 turns it off.
constexpr uint64_t kLayoutMenu = 0x1293354;  // (manager, menu, provider, menu id, bool, bool, bool)
constexpr uint64_t kManagerWidth = 0x598, kManagerHeight = 0x59c, kManagerScale = 0x5a8;

void LayoutMenuHook(Hooked& h) {
  const uint64_t manager = h.X(0);
  const int id = static_cast<int>(h.X(3));
  float scale = SmallWindowScale(id, Ref<int32_t>(manager + kManagerWidth), Ref<int32_t>(manager + kManagerHeight));
  const float size = detail::HudMenuSize(id);  // the HUD's own sizes (hud.cpp)
  scale /= size;
  const uint64_t menu = h.X(1);
  const bool laid = menu && !Ref<uint8_t>(menu + 0xa5);  // (a menu that is showing is left as it is)
  if (scale == 1.0f) {
    h.Original();
    if (laid) detail::HudMenuLaidOut(id, menu);
    return;
  }
  const float before = Ref<float>(manager + kManagerScale);
  Ref<float>(manager + kManagerScale) = before * scale;
  h.Original();
  Ref<float>(manager + kManagerScale) = before;
  if (laid) detail::HudMenuLaidOut(id, menu);
  // The bottom buttons' area is what the game places a building's or a character's panel by (menu 19; GitHub issue 4,
  // 2026-12-22: with Bottom Buttons at 50 the panel stood off the window's right edge, at 70 half off; 0x9046b0 and
  // 14 routines like it give the panel the area +0x94 wide and +0x98 less +0xa0 high). Laid out, the menu says the
  // window's size again. Not the other sized menus: the task list counts its rows by its own.
  if (menu && id == 24 && size != 1.0f && !SettingOff("ARC_HUD_BOTTOM_AREA")) {
    static int said = 0;
    if (said++ < 3)
      Log("[mods] menu %d: laid out on %.0fx%.0f, says %.0fx%.0f again\n", id, Ref<float>(menu + 0x94), Ref<float>(menu + 0x98),
          Ref<float>(menu + 0x94) / scale, Ref<float>(menu + 0x98) / scale);
    Ref<float>(menu + 0x94) /= scale, Ref<float>(menu + 0x98) /= scale;
    // (+0xa0: the height the game keeps for the buttons, a share of the area it was laid out on, 270 of 1080)
    // The game writes it when the menu is made, not at each layout: it is brought down once for each value it writes.
    static uint32_t mine = 0xffffffff;
    if (Ref<uint32_t>(menu + 0xa0) != mine)
      mine = Ref<uint32_t>(menu + 0xa0) = static_cast<uint32_t>(static_cast<float>(Ref<uint32_t>(menu + 0xa0)) / scale + 0.5f);
  }
  if (size == 1.0f) Log("[mods] menu %d laid out %.3f times the window, to fit\n", id, scale);
}

}  // namespace

float SmallWindowScale(int menu_id, int width, int height) {
  constexpr int kAgeScreen = 66;
  constexpr float kFitsWidth = 1600, kFitsHeight = 900;  // the panel and a margin
  static const bool off = SettingOff("ARC_FIT_AGE_SCREEN");
  if (off || menu_id != kAgeScreen || width <= 0 || height <= 0) return 1.0f;
  const float w = kFitsWidth / static_cast<float>(width), h = kFitsHeight / static_cast<float>(height);
  const float scale = w > h ? w : h;
  return scale > 1.0f ? scale : 1.0f;
}

// The screen's background is one picture over the whole area it was laid out on, the first thing in its root: moving the
// menu's parts after a resize left it at the old size, with black below (2026-12-17). It is scaled with the area.
void StretchMenuBackground(int menu_id, uint64_t root, float width_ratio, float height_ratio) {
  constexpr int kAgeScreen = 66;
  constexpr uint64_t kGraphicVt = 0x1a51a80, kSetSize = 0x13fb5b4;  // (element; x scale, y scale), kept at +0xc4 and +0xc8
  if (menu_id != kAgeScreen || !root) return;
  const uint64_t kids = Ptr(root + 0xe0), e = kids && Ref<uint64_t>(kids) < Ref<uint64_t>(kids + 8) ? Ptr(Ref<uint64_t>(kids)) : 0;
  if (!e || Ptr(e) != At(kGraphicVt) || Ref<float>(e + 0x14) != 0.0f || Ref<float>(e + 0x24) != 0.0f) {
    Log("[mods] menu %d: its background is not where it was expected, left as it is\n", menu_id);
    return;
  }
  const float x = Ref<float>(e + 0xc4), y = Ref<float>(e + 0xc8);
  Call(kSetSize, Regs{e}.S(0, x * width_ratio).S(1, y * height_ratio));
  Log("[mods] menu %d: background scale %.3f, %.3f to %.3f, %.3f\n", menu_id, x, y, Ref<float>(e + 0xc4), Ref<float>(e + 0xc8));
}

namespace detail {

void InstallTitle() {
  Hook(kLayoutMenu, LayoutMenuHook);
  if (SettingOff("ARC_SKIP_TITLE")) return;
  Hook(kTapToContinueOnEnter, TapToContinueEnterHook);
}

}  // namespace detail
}  // namespace mods

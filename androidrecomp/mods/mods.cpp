// mods.cpp -- the game mods' entry points (local, 2026-12-02): install the hooks, run the per-frame steps.
//
// Where each mod lives:
//   store.cpp       sort / filter / hide-locked, open at the left, the sort-and-filter button in the title bar, the
//                   store's own scroll (wheel, resize), the Kwik-E-Mart catalogue wait cut
//   camera.cpp      zoom limits, wheel zoom, zoom memory (view.ini), the HUD zoom buttons and zoom bar image, WASD pan
//   indicators.cpp  floating indicators shrink with the zoom
//   weather.cpp     the weather sprite grid grows with the screen (a game bug a bigger window or zoom-out triggers)
//   tap.cpp         a click on a building's own ground goes to it when the game's pick is a building behind it
//   town.cpp        whether the town is on screen, the town's lists for the wheel, the building panel refresh, the
//                   save-now at exit
//   joblist.cpp     the new character job list, and opening a job list beside the idle citizens button

#include "mods.h"

#include <cstring>

#include "game.h"
#include "mods_internal.h"

namespace mods {

using namespace game;

namespace detail {

uint64_t Menu(uint64_t mgr, int id) {
  if (!mgr || id < 0 || id >= kMenuCount) return 0;
  static uint64_t checked = 0;  // the manager is a singleton: its slot table is checked once
  if (checked != mgr) {
    if (!Readable(mgr + 0x80, kMenuCount * 8)) return 0;
    checked = mgr;
  }
  return Ref<uint64_t>(mgr + 0x80 + id * 8);
}

bool Showing(uint64_t menu) { return menu && Get<uint8_t>(menu + 0xa5) != 0; }

}  // namespace detail

const char* KnownLibrary(const char* sha256_hex) {
  // libscorpio.so of The Simpsons: Tapped Out 4.70.5 (Project Springfield's APK), arm64-v8a. It is EA's last version,
  // 4.69.5, with 84 bytes changed; setup\from_apk.py --vanilla makes the second copy from EA's APK. The two copies differ
  // in 42 bytes at file offset 0x373234: the content address, which the host rewrites in memory anyway
  // (ARC_CONTENT_URL). A new game version means: re-lift, re-check every address, then add its hash here.
  static const struct { const char* sha; const char* name; } kKnown[] = {
      {"162772cd6ec9d6e9ac1bc55995c357888d918d21e80541b0ecde470b4132cf64", "4.70.5 as shipped (lib-shipped)"},
      {"ae7c33fa363f0ca4fa85fd6cc60560f2b1a46386dce2492d3fa8a0da713c648e",
       "4.70.5 with the content address set to the local server (work\\lib)"},
  };
  for (const auto& k : kKnown)
    if (strcmp(k.sha, sha256_hex) == 0) return k.name;
  return nullptr;
}

void Install() {
  detail::InstallWeather();
  detail::InstallDrops();
  detail::InstallLanding();
  detail::InstallItems();
  detail::InstallUpdate();
  detail::InstallReward();
  detail::InstallBonus();
  detail::InstallPool();
  detail::InstallIdFind();
  detail::InstallAtlasSource();
  detail::InstallTextPool();
  detail::InstallXml();
  detail::InstallIntern();
  detail::InstallDsa();
  detail::InstallStore();
  detail::InstallStoreSource();
  detail::InstallCamera();
  detail::InstallIndicators();
  detail::InstallTown();
  detail::InstallJobList();
  detail::InstallTitle();
  detail::InstallHud();
  detail::InstallDownload();
  detail::InstallTap();
  detail::InstallDrawSort();
}

bool Frame(const FrameIn& in, FrameOut* out) {
  *out = FrameOut();
  detail::TextPoolFrame();
  detail::XmlFrame();
  detail::InternFrame();
  // ARC_WHEEL_ZOOM=0 keeps the wheel a scroll everywhere: no town, no store wheel.
  static const bool wheel_modes = !SettingOff("ARC_WHEEL_ZOOM");
  // The switch only decides what the wheel does (2026-12-18: it also kept the job list from its frame's work).
  const uint64_t menus = Ptr(At(detail::kMenuManager));
  const bool town = menus && detail::TownShowing(menus);
  const uint64_t mgr = wheel_modes ? menus : 0;
  out->town = wheel_modes && town;
  out->friend_map = wheel_modes && menus && detail::FriendMapShowing(menus);
  detail::JobListFrame(town ? menus : 0, in);
  detail::ListAreas(out->town ? mgr : 0, &out->scroll_areas);
  if (!detail::KwikWaitFrame()) return false;
  if (!detail::StoreFrame(mgr, in, out)) return false;
  return detail::CameraFrame(mgr, in, out);
}

}  // namespace mods

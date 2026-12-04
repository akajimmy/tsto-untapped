// tap.cpp -- a click on a building's own ground goes to that building when the game's pick is a building behind it
// (local, 2026-12-04; CODE-MAP "What is under a screen point", "Tap pick: the building in front").
//
// Nick could not tap the Java server while it was under construction: a click on its lot selected the driving range
// behind it or the hair palace beside it. The game's town tap (0x8a9090) picks a building with 0xe1bb0c(touch,
// predicate 0x8a88c8, kind): every building whose touch box the ray crosses scores priority + 1 / (d^2 + 1) + age, and
// the highest wins. Touch boxes are wider than the buildings (method +0x90, stretched by the definition's +0x1e0), and
// with TouchPriority on a finished building with jobs gets priority 3 (0x11eb5dc) against 2 for one under
// construction, so the driving range's box over the lot won on the lot's own ground. A phone does the same with this
// town; with a mouse the click point is exact, so here the building that holds the click's ground point wins when it is
// drawn in front of the game's pick. A click on a tall building's roof still goes to that building: the one whose
// ground is under the roof is behind it.
//
// ARC_TAP_FOOTPRINT=0 turns it off.

#include <cmath>
#include <cstdint>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kBuildingPick = 0xe1bb0c;     // (touch, predicate function, kind) -> building
constexpr uint64_t kTapPredicate = 0x8a88c8;     // the town tap's building predicate
constexpr uint64_t kScreenToRay = 0xe19fec;      // (float2 window point, float6 out: near, far)
constexpr uint64_t kBuildingFunctor = 0x1067d8c; // (functor, near, far, predicate object, kind); score is slot +0x10
constexpr uint64_t kPredicateVtable = 0x19fc5f0; // ObjectTouchPredicateFunction
constexpr uint64_t kSceneHolder = 0x1aec538;     // [holder] + 0xd0 = scene; buildings in the container [scene + 0x5b0]

struct Box { float x0, y0, z0, x1, y1, z1; };

// The object's 3D box (method +0x88, s0 = 0, as the building score reads it): min x, y, z then max x, y, z.
bool BoxOf(uint64_t obj, Box* b) {
  alignas(16) static float f[6];
  std::memset(f, 0, sizeof(f));
  const uint64_t m = Ptr(Ptr(obj) + 0x88);
  if (!m) return false;
  Regs r{obj, Addr(f)};
  r.X(8, Addr(f)).S(0, 0.0f);
  if (!CallAt(m, r).ok) return false;
  *b = {f[0], f[1], f[2], f[3], f[4], f[5]};
  return b->x1 > b->x0 && b->z1 > b->z0;
}

// The camera looks towards +x and -z: a box is drawn in front of another when it lies wholly on the camera's side of
// it along one ground axis (the same test the isometric draw order uses).
bool InFront(const Box& a, const Box& b) { return a.z0 >= b.z1 - 0.5f || a.x1 <= b.x0 + 0.5f; }

void TapPickHook(Hooked& h) {
  const uint64_t touch = h.X(0), fn = h.X(1), kind = h.X(2);
  h.Original();
  const uint64_t pick = h.X(0);
  if (!pick || fn != At(kTapPredicate) || !kind) return;

  // The ray and its ground point, from the touch's window point (two ints at +8), as 0xe1bb0c makes them.
  int32_t pt[2] = {0, 0};
  if (!Read(touch + 8, &pt)) return;
  alignas(16) static float scr[2], ray[6];
  scr[0] = static_cast<float>(pt[0]);
  scr[1] = static_cast<float>(pt[1]);
  std::memset(ray, 0, sizeof(ray));
  if (!Call(kScreenToRay, {Addr(scr), Addr(ray)}).ok) return;
  const float dy = ray[4] - ray[1];
  if (std::fabs(dy) < 0.0001f) return;
  const float t = -ray[1] / dy;
  const float gx = ray[0] + (ray[3] - ray[0]) * t, gz = ray[2] + (ray[5] - ray[2]) * t;

  Box pb;
  if (!BoxOf(pick, &pb)) return;
  if (gx >= pb.x0 && gx <= pb.x1 && gz >= pb.z0 && gz <= pb.z1) return;  // the pick holds the point itself

  // Score every building with the tap's own predicate and kind: a score of 0 or more is a hit the tap accepts.
  const uint64_t holder = Ptr(At(kSceneHolder));
  const uint64_t scene = holder ? Ptr(holder + 0xd0) : 0;
  const uint64_t cont = scene ? Ptr(scene + 0x5b0) : 0;
  const uint64_t cvt = cont ? Ptr(cont) : 0;
  if (!cvt) return;
  alignas(16) static uint8_t functor[0x30];
  alignas(16) static uint64_t pred[2], ib[4], ie[4];
  std::memset(functor, 0, sizeof(functor));
  std::memset(ib, 0, sizeof(ib));
  std::memset(ie, 0, sizeof(ie));
  pred[0] = At(kPredicateVtable);
  pred[1] = At(kTapPredicate);
  if (!Call(kBuildingFunctor, {Addr(functor), Addr(&ray[0]), Addr(&ray[3]), Addr(pred), kind}).ok) return;
  Regs rb{cont};
  rb.X(8, Addr(ib));
  Regs re{cont};
  re.X(8, Addr(ie));
  if (!CallAt(Ptr(cvt + 0x70), rb).ok || !CallAt(Ptr(cvt + 0x78), re).ok) return;
  const uint64_t score = Ptr(Ptr(Addr(functor)) + 0x10);
  if (!score) return;

  // libc++ deque iterator: +0 current, +0x10 block end, +0x18 map slot; 32 entries per block.
  uint64_t cur = ib[0], blk_end = ib[2], slot = ib[3];
  const uint64_t end = ie[0];
  uint64_t best = 0;
  for (int n = 0; cur && cur != end && n < 40000; ++n) {
    const uint64_t obj = Ptr(cur);
    if (obj && obj != pick) {
      Box b;
      if (BoxOf(obj, &b) && gx >= b.x0 && gx <= b.x1 && gz >= b.z0 && gz <= b.z1 && InFront(b, pb)) {
        const Result s = CallAt(score, {Addr(functor), obj});
        if (s.ok && s.s0 >= 0) {
          best = obj;
          break;  // the ground point lies in at most one footprint (CODE-MAP "Overlap")
        }
      }
    }
    cur += 8;
    if (cur == blk_end) {
      slot += 8;
      cur = Ptr(slot);
      blk_end = cur + 0x100;
    }
  }
  if (!best) return;
  Log("[tap] click at %d,%d: building %#llx holds the ground point %.0f,%.0f and is in front of the pick %#llx; it "
      "gets the tap\n",
      pt[0], pt[1], static_cast<unsigned long long>(best), gx, gz, static_cast<unsigned long long>(pick));
  h.SetX(0, best);
}

}  // namespace

void InstallTap() {
  if (SettingOff("ARC_TAP_FOOTPRINT")) return;
  Hook(kBuildingPick, TapPickHook);
}

}  // namespace mods::detail

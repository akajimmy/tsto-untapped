// game_pc.cpp -- game.h on the PC port (local, 2026-12-02): the recompiler's overrides and guest calls.
//
// Hooks: every hooked address gets the same runtime override (Dispatch), which finds the mod's function for that
// address and hands it a Hooked over the guest context. While a hook runs, its context is this thread's "current"
// one, so a game::Call made inside the hook runs on a copy of it (the old arc_boot overrides did exactly this:
// Arm64Ctx t = *c; set registers; arc_call_original(&t, f)). Outside a hook a call goes to the host's frame caller.

#include "game_pc.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "arm64_context.h"
#include "settings_panel.h"
#include "shim.h"

extern "C" {
typedef void (*ArcOverrideFn)(Arm64Ctx* c, uint64_t target);
void arc_register_override(uint64_t address, ArcOverrideFn fn);
void arc_call_original(Arm64Ctx* c, uint64_t target);
}

namespace {

uint64_t g_base = 0;
bool (*g_readable)(const void*, size_t) = nullptr;
game::pc::FrameCaller g_frame_caller;
// Filled before the game's first frame and only read after, so no lock.
std::unordered_map<uint64_t, game::HookFn> g_hooks;
thread_local Arm64Ctx* t_current = nullptr;  // the context of the hook running on this thread, if any

Arm64Ctx* Ctx(void* impl) { return static_cast<Arm64Ctx*>(impl); }

void Dispatch(Arm64Ctx* c, uint64_t target) {
  const auto it = g_hooks.find(target);
  if (it == g_hooks.end()) {
    arc_call_original(c, target);
    return;
  }
  Arm64Ctx* const outer = t_current;
  t_current = c;
  game::Hooked h(c, target);
  it->second(h);
  t_current = outer;
}

}  // namespace

namespace game {

uint64_t Base() { return g_base; }

bool Readable(uint64_t addr, size_t n) {
  return addr && g_readable && g_readable(reinterpret_cast<const void*>(addr), n);
}

Result CallAt(uint64_t address, const Regs& regs) {
  Result out;
  if (Arm64Ctx* c = t_current) {
    Arm64Ctx t = *c;
    pc::FillRegs(&t, regs);
    arc_call_original(&t, address);
    pc::TakeResult(&t, &out);
    out.ok = true;
    return out;
  }
  if (g_frame_caller) out.ok = g_frame_caller(address, regs, &out);
  return out;
}

uint64_t Hooked::X(int i) const { return Ctx(impl_)->x[i]; }
void Hooked::SetX(int i, uint64_t v) { Ctx(impl_)->x[i] = v; }
float Hooked::S(int i) const { return Ctx(impl_)->q[i].f32[0]; }
void Hooked::SetS(int i, float v) { arc_s_w(Ctx(impl_), static_cast<unsigned>(i), v); }
double Hooked::D(int i) const { return Ctx(impl_)->q[i].f64[0]; }
void Hooked::Original() { arc_call_original(Ctx(impl_), target_); }

void Hook(uint64_t offset, HookFn fn) {
  const uint64_t at = g_base + offset;
  g_hooks[at] = fn;
  arc_register_override(at, Dispatch);
}

// The F1 panel's live values first (2026-12-03), then the environment play.ps1 set from settings.ini.
const char* Setting(const char* name) { return arc::LiveSetting(name); }

float SettingFloat(const char* name, float fallback) {
  const char* v = arc::LiveSetting(name);
  return v ? static_cast<float>(atof(v)) : fallback;
}

long SettingLong(const char* name, long fallback) {
  const char* v = arc::LiveSetting(name);
  return v ? atol(v) : fallback;
}

void Log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}

long FrameNumber() { return arc::ShimFrameNumber(); }

bool SaveTextFile(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  const bool wrote = fwrite(text.data(), 1, text.size(), f) == text.size();
  fclose(f);
  if (!wrote) return false;
#if defined(_WIN32)
  return MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
  return rename(tmp.c_str(), path.c_str()) == 0;
#endif
}

namespace pc {

void Bind(uint64_t image_base, bool (*readable)(const void*, size_t), FrameCaller frame_caller) {
  g_base = image_base;
  g_readable = readable;
  g_frame_caller = std::move(frame_caller);
}

void FillRegs(Arm64Ctx* c, const Regs& regs) {
  for (int i = 0; i < 9; ++i) c->x[i] = regs.x[i];
  for (int i = 0; i < 4; ++i) {
    if (regs.fp[i] == 1) arc_s_w(c, static_cast<unsigned>(i), regs.s[i]);
    else if (regs.fp[i] == 2) arc_d_w(c, static_cast<unsigned>(i), regs.d[i]);
  }
}

void TakeResult(const Arm64Ctx* c, Result* out) {
  out->x0 = c->x[0];
  out->s0 = c->q[0].f32[0];
  out->d0 = c->q[0].f64[0];
}

}  // namespace pc
}  // namespace game

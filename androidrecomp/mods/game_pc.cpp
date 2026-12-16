// game_pc.cpp -- game.h on the PC port (local, 2026-12-02): the recompiler's overrides and guest calls.
//
// Hooks: every hooked address gets the same runtime override (Dispatch), which finds the mod's function for that
// address and hands it a Hooked over the guest context. While a hook runs, its context is this thread's "current"
// one, so a game::Call made inside the hook runs on a copy of it (the old arc_boot overrides did exactly this:
// Arm64Ctx t = *c; set registers; arc_call_original(&t, f)). Outside a hook a call goes to the host's frame caller.

#include "game_pc.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
int arc_lifted_function(uint64_t target);  // generated\dispatch.c
int arc_overrides_dropped(void);            // overrides refused because the runtime table was full
}

namespace {

uint64_t g_base = 0;
bool (*g_readable)(const void*, size_t) = nullptr;
game::pc::FrameCaller g_frame_caller;
// Filled before the game's first frame and only read after, so no lock.
// One flat open-addressing table (2026-12-06): a hook on a function the game calls millions of times in a load
// (the XML attribute lookup, 11.7 million calls) paid two std::unordered_map finds per call before; this is one
// probe, usually the first slot. 512 slots for at most a few hundred hooks.
struct HookSlot {
  uint64_t at = 0;
  game::HookFn fn = nullptr;
  std::atomic<long> calls{0};
};
constexpr size_t kHookSlots = 512;
HookSlot g_hook_table[kHookSlots];
int g_hook_count = 0;
size_t HookIndex(uint64_t at) { return static_cast<size_t>((at >> 2) ^ (at >> 11)) & (kHookSlots - 1); }
HookSlot* HookSlotFor(uint64_t at) {
  for (size_t i = HookIndex(at);; i = (i + 1) & (kHookSlots - 1)) {
    HookSlot& s = g_hook_table[i];
    if (s.at == at) return &s;
    if (s.at == 0) return nullptr;
  }
}
// Start-up self-check (2026-12-04): hooks refused by Hook, and how often each hook ran.
int g_hook_errors = 0;
thread_local Arm64Ctx* t_current = nullptr;  // the context of the hook running on this thread, if any

Arm64Ctx* Ctx(void* impl) { return static_cast<Arm64Ctx*>(impl); }

void Dispatch(Arm64Ctx* c, uint64_t target) {
  HookSlot* const slot = HookSlotFor(target);
  if (!slot) {
    arc_call_original(c, target);
    return;
  }
  // A plain load and store, not an atomic add: the count is for the start-up self-check, and a lock-prefixed add
  // on every call was 2 percent of load 1 (2026-12-06 profile). Two threads may lose an increment between them.
  slot->calls.store(slot->calls.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  Arm64Ctx* const outer = t_current;
  t_current = c;
  game::Hooked h(c, target);
  slot->fn(h);
  t_current = outer;
}

}  // namespace

namespace game {

uint64_t Base() { return g_base; }

#if defined(_WIN32)
// Whether [addr, addr + n) can be read, found by reading one byte of each 4 KB page under a fault guard (2026-12-16).
// Asking Windows instead (VirtualQuery, a system call) for every field the mods read was 20 to 50 percent of a town
// frame. A stack's guard page is put back as it was: reading it would use it up.
static int ProbeFilter(const EXCEPTION_POINTERS* e) {
  const EXCEPTION_RECORD* r = e->ExceptionRecord;
  if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR)
    return EXCEPTION_EXECUTE_HANDLER;
  if (r->ExceptionCode == STATUS_GUARD_PAGE_VIOLATION) {
    void* at = reinterpret_cast<void*>(r->ExceptionInformation[1]);
    MEMORY_BASIC_INFORMATION info;
    DWORD old;
    if (VirtualQuery(at, &info, sizeof info) && info.State == MEM_COMMIT)
      VirtualProtect(at, 1, info.Protect | PAGE_GUARD, &old);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
static __declspec(noinline) bool Probe(uint64_t addr, size_t n) {
  if (addr < 0x10000 || addr >= 0x7fffffff0000ull) return false;
  const uint64_t last = addr + (n ? n - 1 : 0);
  if (last < addr) return false;
  __try {
    for (uint64_t at = addr;;) {
      (void)*reinterpret_cast<const volatile char*>(at);
      if ((at >> 12) == (last >> 12)) return true;
      at = ((at >> 12) + 1) << 12;
    }
  } __except (ProbeFilter(GetExceptionInformation())) {
    return false;
  }
}
// ARC_READ_CHECK=query asks Windows as before; =both does both and logs the first differences (a test).
static const int g_read_check = [] {
  const char* e = getenv("ARC_READ_CHECK");
  return !e ? 0 : strcmp(e, "query") == 0 ? 1 : strcmp(e, "both") == 0 ? 2 : 0;
}();
static std::atomic<long> g_probe_same{0}, g_probe_different{0};
static bool ProbeBoth(uint64_t addr, size_t n) {
  const bool a = g_readable(reinterpret_cast<const void*>(addr), n), b = Probe(addr, n);
  if (a == b) {
    const long k = g_probe_same.fetch_add(1) + 1;
    if (k % 1000000 == 0) fprintf(stderr, "[read-check] %ld answers the same, %ld different\n", k, g_probe_different.load());
  } else if (g_probe_different.fetch_add(1) < 20) {
    fprintf(stderr, "[read-check] DIFFERENT at %#llx, %zu bytes: Windows says %d, the read %d\n",
            static_cast<unsigned long long>(addr), n, a, b);
  }
  return a;
}
#endif

std::atomic<uint32_t> g_once_epoch{0};  // odd while a ReadableOnce lives
ReadableOnce::ReadableOnce() { g_once_epoch.fetch_add(1); }
ReadableOnce::~ReadableOnce() { g_once_epoch.fetch_add(1); }
bool Readable(uint64_t addr, size_t n) {
  if (!addr || !g_readable) return false;
#if defined(_WIN32)
  if (g_read_check == 0) return Probe(addr, n);
  if (g_read_check == 2) return ProbeBoth(addr, n);
#endif
  const uint32_t epoch = g_once_epoch.load(std::memory_order_relaxed);
  const uint64_t page = addr >> 12;
  if (!(epoch & 1) || n == 0 || (addr + n - 1) >> 12 != page) return g_readable(reinterpret_cast<const void*>(addr), n);
  struct Seen { uint64_t page; uint32_t epoch; };
  thread_local Seen seen[256] = {};
  Seen& s = seen[(page ^ (page >> 8)) & 255];
  if (s.page == page && s.epoch == epoch) return true;
  if (!g_readable(reinterpret_cast<const void*>(addr), n)) return false;
  s.page = page, s.epoch = epoch;
  return true;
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
Result CallHooked(uint64_t offset, const Regs& regs) { return CallHookedAt(g_base + offset, regs); }

Result CallHookedAt(uint64_t address, const Regs& regs) {
  Arm64Ctx* const c = t_current;
  if (!c) return CallAt(address, regs);
  Result out;
  Arm64Ctx t = *c;
  pc::FillRegs(&t, regs);
  Dispatch(&t, address);
  pc::TakeResult(&t, &out);
  out.ok = true;
  return out;
}

Result CallHookedStack(uint64_t offset, const Regs& regs, std::initializer_list<uint64_t> stack) {
  Result out;
  Arm64Ctx* const c = t_current;
  if (!c || stack.size() > 24) return out;
  Arm64Ctx t = *c;
  pc::FillRegs(&t, regs);
  t.sp = (c->sp - 0x100) & ~static_cast<uint64_t>(15);
  uint64_t* slot = reinterpret_cast<uint64_t*>(t.sp);
  for (uint64_t v : stack) *slot++ = v;
  Dispatch(&t, g_base + offset);
  pc::TakeResult(&t, &out);
  out.ok = true;
  return out;
}

void Hooked::Original() { arc_call_original(Ctx(impl_), target_); }

void Hook(uint64_t offset, HookFn fn) {
  const uint64_t at = g_base + offset;
  // A hook on an address that is not a function start never runs, and a second hook on one address silently
  // replaced the first. Both are refused and counted; the host stops at start-up when the count is not 0.
  if (!arc_lifted_function(at)) {
    fprintf(stderr, "[mods] HOOK ERROR: +%#llx is not the start of a function in the generated code\n",
            static_cast<unsigned long long>(offset));
    ++g_hook_errors;
    return;
  }
  if (HookSlotFor(at)) {
    fprintf(stderr, "[mods] HOOK ERROR: +%#llx is hooked twice\n", static_cast<unsigned long long>(offset));
    ++g_hook_errors;
    return;
  }
  if (g_hook_count >= static_cast<int>(kHookSlots / 2)) {
    fprintf(stderr, "[mods] HOOK ERROR: +%#llx: hook table full\n", static_cast<unsigned long long>(offset));
    ++g_hook_errors;
    return;
  }
  size_t i = HookIndex(at);
  while (g_hook_table[i].at) i = (i + 1) & (kHookSlots - 1);
  g_hook_table[i].fn = fn;
  g_hook_table[i].calls.store(0);
  g_hook_table[i].at = at;
  ++g_hook_count;
  arc_register_override(at, Dispatch);
}

// The F1 panel's live values first (2026-12-03), then the environment play.ps1 set from settings.ini.
const char* Setting(const char* name) { return arc::LiveSetting(name); }

float SettingFloat(const char* name, float fallback) {
  const char* v = arc::LiveSetting(name);
  return v ? static_cast<float>(atof(v)) : fallback;
}

bool SaveSetting(const char* key, const char* name, const char* value) { return arc::SaveSetting(key, name, value); }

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
void WatchFree(uint64_t addr, uint64_t tag) { arc::ShimWatchFree(addr, tag); }
void WatchFreeExact(uint64_t addr, uint64_t tag) { arc::ShimWatchFreeExact(addr, tag); }
void UnwatchFree(uint64_t addr) { arc::ShimUnwatchFree(addr); }
long FreedAt(uint64_t addr) { return arc::ShimFreedAt(addr); }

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

int HookCount() { return g_hook_count; }
int HookErrors() { return g_hook_errors + arc_overrides_dropped(); }

void ReportHooks(FILE* out) {
  int never = 0;
  for (const HookSlot& s : g_hook_table)
    if (s.at && s.calls.load() == 0) ++never;
  fprintf(out, "[mods] hooks: %d installed, %d never called in this run\n", HookCount(), never);
  for (const HookSlot& s : g_hook_table)
    if (s.at)
      fprintf(out, "[mods]   hook +%#llx called %ld times\n", static_cast<unsigned long long>(s.at - g_base),
              s.calls.load());
}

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

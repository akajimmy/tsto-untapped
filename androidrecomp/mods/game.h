// game.h -- the only thing a game mod may use to reach the game (local, 2026-12-02; BACKLOG "portable mod layer").
//
// The mods in this folder change The Simpsons: Tapped Out's own code (libscorpio.so 4.70.5): its store, camera,
// indicators, weather and save timers. They know the game by offsets into that library and nothing else, so the
// same source can run wherever that library runs:
//
//   * on the PC port, game_pc.cpp implements this with the recompiler (arc_call_original, arc_register_override,
//     guest calls through the host's frame loop);
//   * in an Android build, a game_android.cpp would implement it with a native hooking library (Dobby, ShadowHook)
//     loaded into the game's process, where a game address is a native address and a call is a function call.
//
// Rules for code in this folder: include game.h and the C++ standard library, nothing else. No windows.h, no
// arm64_context.h, no getenv, no fprintf. Window, input, audio and file plumbing stays in the host, which talks to
// the mods through mods.h.
//
// Game addresses and host addresses are the same numbers on both targets (the PC port maps the library and its
// heap into the host's own address space), so a pointer read from game memory can be dereferenced, and a host
// buffer can be handed to the game with Addr().

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

namespace game {

// ---- where the game is --------------------------------------------------------------------------------------------

// Load address of libscorpio.so. Every offset in CODE-MAP.md is relative to it.
uint64_t Base();
inline uint64_t At(uint64_t offset) { return Base() + offset; }

// A host object's address as the game sees it (a buffer passed as an argument).
inline uint64_t Addr(const void* p) { return reinterpret_cast<uint64_t>(p); }

// ---- memory ---------------------------------------------------------------------------------------------------------

// Whether n bytes from addr can be read without a fault.
bool Readable(uint64_t addr, size_t n);
// While one of these lives, 4 KB pages found readable are remembered and not asked about again (2026-12-10: laying a
// store page asks thousands of times, a third of its time). Only around one call into the game, never across frames:
// memory the game gives back in between would still pass.
struct ReadableOnce {
  ReadableOnce();
  ~ReadableOnce();
};

// A checked read: false (and *out untouched) when the bytes are not readable.
template <class T>
bool Read(uint64_t addr, T* out) {
  if (!addr || !Readable(addr, sizeof(T))) return false;
  std::memcpy(out, reinterpret_cast<const void*>(addr), sizeof(T));
  return true;
}
// A checked read with a fallback.
template <class T>
T Get(uint64_t addr, T fallback = T()) {
  T v = fallback;
  Read(addr, &v);
  return v;
}
// A pointer field (0 when unreadable).
inline uint64_t Ptr(uint64_t addr) { return Get<uint64_t>(addr); }
// An unchecked reference, for fields of an object already checked with Readable.
template <class T>
T& Ref(uint64_t addr) {
  return *reinterpret_cast<T*>(addr);
}

// ---- calling the game -----------------------------------------------------------------------------------------------

// Arguments in the AArch64 calling convention: x0..x7, x8 (where a function returning a large object writes it), and
// the first floating-point registers as a single (s) or a double (d).
struct Regs {
  uint64_t x[9] = {};
  float s[4] = {};
  double d[4] = {};
  uint8_t fp[4] = {};  // per register: 0 unused, 1 single, 2 double
  Regs() = default;
  Regs(std::initializer_list<uint64_t> xs) {
    int i = 0;
    for (uint64_t v : xs)
      if (i < 9) x[i++] = v;
  }
  Regs& X(int i, uint64_t v) { x[i] = v; return *this; }
  Regs& S(int i, float v) { s[i] = v; fp[i] = 1; return *this; }
  Regs& D(int i, double v) { d[i] = v; fp[i] = 2; return *this; }
};

struct Result {
  bool ok = false;  // false: the call faulted (from the frame loop the host has already reported it)
  uint64_t x0 = 0;
  float s0 = 0;
  double d0 = 0;
};

// Run the game's function at an offset (Call) or an absolute address (CallAt, e.g. a method read from a vtable).
// Works both inside a hook (on the hooked call's thread) and from Frame() (through the host's guest thread).
Result CallAt(uint64_t address, const Regs& regs);
inline Result Call(uint64_t offset, const Regs& regs = Regs()) { return CallAt(Base() + offset, regs); }
// The same, but when a mod has hooked the function its hook runs, as it would for a call made by the game. For
// source that stands in for a game routine and makes the calls that routine made. Inside a hook only.
Result CallHooked(uint64_t offset, const Regs& regs = Regs());
Result CallHookedAt(uint64_t address, const Regs& regs = Regs());  // the same for an absolute address (a method)
// CallHooked for a function with more than eight integer arguments: the ninth and later go on the stack, 8 bytes each
// from [sp]. Inside a hook only (ok is false otherwise). The callee's stack is put 0x100 bytes below the hooked call's
// own stack pointer, which nothing uses while host code runs.
Result CallHookedStack(uint64_t offset, const Regs& regs, std::initializer_list<uint64_t> stack);

// ---- hooks ----------------------------------------------------------------------------------------------------------

// One hooked call of a game function: its registers, and the game's own function to run with them.
class Hooked {
 public:
  Hooked(void* impl, uint64_t target) : impl_(impl), target_(target) {}
  uint64_t X(int i) const;
  void SetX(int i, uint64_t v);
  float S(int i) const;
  void SetS(int i, float v);
  double D(int i) const;
  // Absolute address of the hooked function.
  uint64_t Target() const { return target_; }
  // Run the game's function with the current registers; its results replace them (X(0), S(0), D(0)).
  void Original();

 private:
  void* impl_;
  uint64_t target_;
};

using HookFn = void (*)(Hooked&);

// Replace the game function at this offset with fn. One hook per address; on the PC port only functions reached
// through a pointer, or listed in tools\direct_hooks.txt, can be hooked.
void Hook(uint64_t offset, HookFn fn);

// ---- the player's settings, the log, time ---------------------------------------------------------------------------

// A setting by name (on the PC port an ARC_ environment variable, set from settings.ini or a profile); nullptr when
// not set.
const char* Setting(const char* name);
inline bool SettingOff(const char* name) {  // "0" turns a default-on mod off
  const char* v = Setting(name);
  return v && *v == '0';
}
inline bool SettingIs(const char* name, char c) {
  const char* v = Setting(name);
  return v && *v == c;
}
float SettingFloat(const char* name, float fallback);
long SettingLong(const char* name, long fallback);
// Keep a choice for next time: name (the setting, read back with Setting) takes value at once, and the player's
// settings file gets the line key = value. False when it could not be written (no settings file, as in tests).
bool SaveSetting(const char* key, const char* name, const char* value);

// One line (or part of one) in the game's log, printf-style.
void Log(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// The number of frames the game has drawn.
long FrameNumber();

// Free watch (the runtime's, shim.cpp): a free of an armed block is logged with its tag and the host call chain;
// FreedAt says at which frame an armed block was freed, or -1.
void WatchFree(uint64_t addr, uint64_t tag);
void WatchFreeExact(uint64_t addr, uint64_t tag);  // only this exact address, and the free is not logged
void UnwatchFree(uint64_t addr);                    // disarm a block that was not freed
long FreedAt(uint64_t addr);

// ---- files ----------------------------------------------------------------------------------------------------------

// Replace a small text file whole (written beside it first, then moved over it, so a crash never leaves half).
bool SaveTextFile(const std::string& path, const std::string& text);

}  // namespace game

#if defined(_WIN32)
#include <malloc.h>
#else
#include <malloc.h>
#endif

#include "shim.h"

#include "arm64_context.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <deque>
#include <string>
#include <mutex>
#include <unordered_map>
#include <map>
#include <vector>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if defined(ARC_HAVE_ZLIB)
#include <zlib.h>
#endif

namespace arc {
namespace {

// --- layer 1: Android-only entry points ------------------------------------
// liblog. The engine is chatty; routing this to stderr on the first run is how
// you find out what it is unhappy about.

int AndroidLogVPrint(int prio, const char* tag, const char* fmt, va_list ap) {
  fprintf(stderr, "[%d] %s: ", prio, tag ? tag : "?");
  int n = vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  return n;
}

int AndroidLogPrint(int prio, const char* tag, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = AndroidLogVPrint(prio, tag, fmt, ap);
  va_end(ap);
  return n;
}

int AndroidLogWrite(int prio, const char* tag, const char* text) {
  ShimNoteLogText(text);
  return fprintf(stderr, "[%d] %s: %s\n", prio, tag ? tag : "?",
                 text ? text : "");
}

// The failed condition and the tag come through the first two registers, which
// the thunk marshals correctly. The message after them is variadic and is not
// read: it would need the context, and an assertion that reports which check
// failed has already said the useful part.
[[noreturn]] void AndroidLogAssert(const char* cond, const char* tag,
                                   const char* fmt) {
  fprintf(stderr, "assertion failed: %s (%s) %s\n", cond ? cond : "?",
          tag ? tag : "?", fmt ? fmt : "");
  arc_trap(nullptr, "the guest failed an assertion");
  abort();
}

// Bionic's FORTIFY_SOURCE variants. Each takes the destination buffer's known
// size as an extra argument and traps on overflow. We are not trying to
// reproduce the diagnostics, only the semantics, so each forwards to the
// unchecked function -- which is exactly what Bionic does when the size is not
// known at compile time.
void* MemcpyChk(void* d, const void* s, size_t n, size_t) { return memcpy(d, s, n); }
void* MemmoveChk(void* d, const void* s, size_t n, size_t) { return memmove(d, s, n); }
char* StrcpyChk(char* d, const char* s, size_t) { return strcpy(d, s); }
char* StrcatChk(char* d, const char* s, size_t) { return strcat(d, s); }
size_t StrlenChk(const char* s, size_t) { return strlen(s); }
char* StrchrChk(const char* s, int c, size_t) {
  return const_cast<char*>(strchr(s, c));
}
int VsnprintfChk(char* d, size_t n, int, size_t, const char* fmt, va_list ap) {
  return vsnprintf(d, n, fmt, ap);
}

[[noreturn]] void Assert2(const char* file, int line, const char* func,
                          const char* msg) {
  fprintf(stderr, "%s:%d: %s: assertion failed: %s\n", file, line,
          func ? func : "?", msg ? msg : "");
  abort();
}

[[noreturn]] void StackChkFail() {
  fprintf(stderr, "stack protector: canary overwritten\n");
  abort();
}

// A data symbol, not a function -- the resolver hands back the address of real
// storage and the engine reads the canary out of it.
uintptr_t g_stack_chk_guard = 0;

int* Errno() { return &errno; }

// The engine registers destructors for its 1,527 static objects here. We never
// unload the image, so there is nothing to run them at, and recording them
// would be bookkeeping with no reader.
int CxaAtexit(void (*)(void*), void*, void*) { return 0; }
void CxaFinalize(void*) {}

// The guest ending the process is a result, not a crash. Left to resolve
// through the host C runtime, a title that decides initialisation has failed
// simply terminates us -- no message, no fault, nothing to distinguish it from
// a lifter bug. Intercepting it turns "the process died" into "the engine gave
// up, and here is the code it gave up with".
[[noreturn]] void GuestExit(int status) {
  char msg[64];
  snprintf(msg, sizeof(msg), "the guest called exit(%d)", status);
  arc_trap(nullptr, msg);
  abort();  // only reached if no recovery point is armed
}

[[noreturn]] void GuestAbort() {
  arc_trap(nullptr, "the guest called abort()");
  abort();
}

// Audio, declined politely.
//
// The APK ships OpenAL and the title imports thirty-two of its functions. The
// library is real ARM code and is not lifted, so a call into it is a branch
// the dispatcher cannot route -- reported as a miss and, when the render
// thread makes it, the end of the run.
//
// A host with no audio backend has a truthful answer available: there is no
// device. OpenAL is specified for exactly this -- alcOpenDevice returns null
// when it cannot open one, and a caller that handles null never asks for a
// context, a buffer or a source. So this is the device and context lifecycle
// and nothing else; the twenty-odd AL calls are unreachable behind a null
// device, and writing them before anything asks for them would be inventing
// behaviour rather than declining it.
void* AlcOpenDevice(const char*) { return nullptr; }
int AlcCloseDevice(void*) { return 1; }  // ALC_TRUE: nothing to fail
void* AlcCreateContext(void*, const int*) { return nullptr; }
int AlcMakeContextCurrent(void*) { return 1; }
void* AlcGetCurrentContext() { return nullptr; }
void* AlcGetContextsDevice(void*) { return nullptr; }
void AlcDestroyContext(void*) {}
void AlcProcessContext(void*) {}
void AlcSuspendContext(void*) {}
int AlcGetError(void*) { return 0; }  // ALC_NO_ERROR
// AL_NO_ERROR. A caller polls this after every call it makes and an invented
// error is worse than none: it turns "there is no sound" into "sound is
// broken", which a title is entitled to treat as fatal.
int AlGetError() { return 0; }
// Never null. A caller measures what this returns.
const char* AlGetString(int) { return ""; }
const char* AlcGetString(void*, int) { return ""; }

// And the rest of the title's audio surface, because it does not check.
//
// A null device is supposed to be the end of it, and the title asks for one,
// gets null, and then sets the distance model anyway -- so "unreachable
// behind a null device" was wrong about this engine. These are the thirty-two
// names it imports and no more: not a guess at OpenAL, an answer to the list.
//
// The queries are where care is needed. A setter that does nothing is
// invisible; a getter that leaves its output untouched hands back whatever
// was on the caller's stack, and a getter that answers "still playing"
// forever is a loading screen that never ends. So state reads as stopped and
// counts read as zero.
constexpr int kAlPosition = 0x1004;
constexpr int kAlDirection = 0x1005;
constexpr int kAlVelocity = 0x1006;
constexpr int kAlSourceState = 0x1010;
constexpr int kAlStopped = 0x1014;

int AlFloatCount(int param) {
  return (param == kAlPosition || param == kAlDirection ||
          param == kAlVelocity)
             ? 3
             : 1;
}

// Ids are handed out rather than zeroed: zero is "no object" in OpenAL, and a
// caller that is given it either retries or reports a failure.
unsigned AlNextName() {
  static std::atomic<unsigned> next{1};
  return next++;
}

void AlGenBuffers(int n, unsigned* out) {
  for (int i = 0; out && i < n; ++i) out[i] = AlNextName();
}
void AlGenSources(int n, unsigned* out) {
  for (int i = 0; out && i < n; ++i) out[i] = AlNextName();
}
void AlDeleteBuffers(int, const unsigned*) {}
void AlDeleteSources(int, const unsigned*) {}
void AlBufferData(unsigned, int, const void*, int, int) {}
void AlDistanceModel(int) {}
void AlListener3f(int, float, float, float) {}
void AlListenerf(int, float) {}
void AlListenerfv(int, const float*) {}
void AlGetListener3f(int, float* a, float* b, float* c) {
  if (a) *a = 0.0f;
  if (b) *b = 0.0f;
  if (c) *c = 0.0f;
}
void AlSource3f(unsigned, int, float, float, float) {}
void AlSourcef(unsigned, int, float) {}
void AlSourcei(unsigned, int, int) {}
void AlGetSourcef(unsigned, int, float* out) {
  if (out) *out = 0.0f;
}
void AlGetSourcefv(unsigned, int param, float* out) {
  for (int i = 0; out && i < AlFloatCount(param); ++i) out[i] = 0.0f;
}
void AlGetSourcei(unsigned, int param, int* out) {
  if (out) *out = param == kAlSourceState ? kAlStopped : 0;
}
void AlSourcePlay(unsigned) {}
void AlSourcePause(unsigned) {}
void AlSourceStop(unsigned) {}
void AlSourceRewind(unsigned) {}
void AlSourceQueueBuffers(unsigned, int, const unsigned*) {}
void AlSourceUnqueueBuffers(unsigned, int, unsigned*) {}

struct Entry {
  const char* name;
  void* fn;
};


// free, so that reuse can be delayed.
//
// A recompiled program is the same program, so a lifetime bug it has on the
// device it shipped on it has here too -- but "has" and "shows" are different
// things. The device's allocator hands a freed block back on its own schedule;
// this one hands it back immediately and to whoever asks next, which turns a
// dangling pointer that used to read stale-but-plausible fields into a read of
// somebody else's string. ARC_LEAK_FREE stops recycling entirely, which is not
// a fix and is not meant to be: if a fault goes away under it, the fault was a
// use-after-free, and that is worth knowing in one run rather than five.
//
// ponytail: leak-everything, because it answers the question. If a real
// quarantine is wanted -- hold N megabytes of freed blocks aside and release
// the oldest -- that is the upgrade, and it belongs here.
// Leaking everything is affordable for a boot and not for a session. Measured
// on one: about 875 MB a minute once the game is being played, 9 GB after ten
// minutes, at which point the machine is paging and every frame takes long
// enough that input looks dead. The lifetime bug it covers for is in the DLC
// mount walk, which is over before the first frame -- so the leak can be
// switched off once that is behind us, and ShimStopLeaking is how the host
// says so. Still not a fix; just one that does not have to be paid for as long
// as you play.
std::atomic<int> g_leak_state{-1};  // -1 undecided, 1 leaking, 0 recycling

// Heap accounting (local, 2026-11-30), ARC_MEM_STATS=1: live bytes through these shims, bytes the leak mode
// kept, and blocks from posix_memalign. Off, it costs one relaxed load per call.
std::atomic<int> g_mem_stats{-1};
std::atomic<long long> g_live_bytes{0}, g_leaked_bytes{0}, g_allocs{0}, g_frees{0};
bool MemStats() {
  int s = g_mem_stats.load(std::memory_order_relaxed);
  if (s < 0) {
    s = getenv("ARC_MEM_STATS") != nullptr ? 1 : 0;
    g_mem_stats.store(s, std::memory_order_relaxed);
  }
  return s == 1;
}
size_t BlockSize(void* p) {
#if defined(_WIN32)
  return p ? _msize(p) : 0;
#else
  return p ? malloc_usable_size(p) : 0;
#endif
}

// Free watch (local, 2026-11-30): "who frees this block?". The host arms addresses with a tag (ShimWatchFree,
// the tag is printed back, e.g. the block's vtable offset); a free of one prints the host call chain, whose
// arc_boot.exe frames tools\logsum.py LOG --stacks turns into the guest call chain, and records the frame so
// ShimFreedAt can tell the host that a pointer still held somewhere is stale. One relaxed load per free when
// nothing is armed.
std::atomic<int> g_free_watch_n{0};
std::mutex g_free_watch_mu;
std::map<uint64_t, uint64_t> g_free_watch;             // armed address -> tag (ordered: a free of a block
                                                       // just below an armed address counts, for allocator headers)
std::unordered_map<uint64_t, long> g_freed_watched;    // freed address -> frame
int g_free_watch_stacks = 0;                           // call chains printed (capped)
void WatchFree(uint64_t addr, uint64_t tag) {
  if (!addr) return;
  std::lock_guard<std::mutex> lock(g_free_watch_mu);
  g_free_watch[addr] = tag;
  g_freed_watched.erase(addr);
  g_free_watch_n.store(static_cast<int>(g_free_watch.size()));
}
// Exact and quiet (2026-12-10, the sprite guard): only a free of this very address counts (no allocator-header
// slack, which matched small neighbouring blocks), and nothing is printed; FreedAt still records it.
constexpr uint64_t kWatchExact = 1ull << 63, kWatchQuiet = 1ull << 62;
void WatchFreeExact(uint64_t addr, uint64_t tag) {
  WatchFree(addr, (tag & ~(kWatchExact | kWatchQuiet)) | kWatchExact | kWatchQuiet);
}
// Disarm (the block was not freed after all): keeps the watch list, which every free looks at, small.
void UnwatchFree(uint64_t addr) {
  std::lock_guard<std::mutex> lock(g_free_watch_mu);
  g_free_watch.erase(addr);
  g_free_watch_n.store(static_cast<int>(g_free_watch.size()));
}
long FreedAt(uint64_t addr) {
  std::lock_guard<std::mutex> lock(g_free_watch_mu);
  auto it = g_freed_watched.find(addr);
  return it == g_freed_watched.end() ? -1 : it->second;
}
static void CheckFreeWatch(void* p) {
  if (!g_free_watch_n.load(std::memory_order_relaxed)) return;
  const uint64_t a = reinterpret_cast<uint64_t>(p);
  uint64_t tag = 0;
  bool stack = false;
  {
    std::lock_guard<std::mutex> lock(g_free_watch_mu);
    auto it = g_free_watch.lower_bound(a);
    if (it == g_free_watch.end() || it->first - a > 0x40) return;
    if ((it->second & kWatchExact) && it->first != a) return;
    tag = it->second;
    if (tag & kWatchQuiet) {
      g_freed_watched[it->first] = ShimFrameNumber();
      g_free_watch.erase(it);
      g_free_watch_n.store(static_cast<int>(g_free_watch.size()));
      return;
    }
    if (it->first != a) fprintf(stderr, "[freewatch] (block freed through %#llx, +%#llx below it)\n",
                                static_cast<unsigned long long>(a), static_cast<unsigned long long>(it->first - a));
    g_freed_watched[it->first] = ShimFrameNumber();
    g_free_watch.erase(it);
    g_free_watch_n.store(static_cast<int>(g_free_watch.size()));
    stack = g_free_watch_stacks++ < 40;
  }
  fprintf(stderr, "[freewatch] free of watched block %#llx tag %#llx at frame %ld\n",
          static_cast<unsigned long long>(a), static_cast<unsigned long long>(tag), ShimFrameNumber());
#if defined(_WIN32)
  if (stack) {
    void* frames[48];
    const USHORT got = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    for (USHORT k = 0; k < got; ++k) {
      const uint64_t pc = reinterpret_cast<uint64_t>(frames[k]);
      if (pc >= exe && pc < exe + 0x10000000)
        fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
    }
  }
#endif
  fflush(stderr);
}

// Guarded allocations (local, 2026-11-30), for catching a heap overrun at the writing instruction:
// ARC_GUARD_FRAMES=A-B and ARC_GUARD_MAX=BYTES give every malloc/calloc/realloc of at most BYTES made during
// host frames A..B its own pages, placed so the block ends (16-byte rounded) right at a no-access page. A
// write past the end faults there and the fault report names the writer. Guarded blocks are never released
// (free and realloc leave them), so a stale pointer into one cannot hit something else either.
std::mutex g_guard_mu;
std::unordered_map<uint64_t, size_t> g_guarded;  // block -> requested size
std::atomic<int> g_guard_any{0};
bool GuardWanted(size_t n) {
  static long lo = -1, hi = -1;
  static size_t max = 0;
  static bool read = false;
  if (!read) {
    if (const char* f = getenv("ARC_GUARD_FRAMES")) {
      lo = strtol(f, nullptr, 10);
      const char* d = strchr(f, '-');
      hi = d ? strtol(d + 1, nullptr, 10) : lo;
    }
    if (const char* m = getenv("ARC_GUARD_MAX")) max = strtoull(m, nullptr, 0);
    read = true;
  }
  if (lo < 0 || n == 0 || n > max) return false;
  const long f = ShimFrameNumber();
  return f >= lo && f <= hi;
}
void* GuardAlloc(size_t n) {
#if defined(_WIN32)
  const size_t rounded = (n + 15) & ~static_cast<size_t>(15);
  const size_t pages = (rounded + 4095) / 4096;
  char* base = static_cast<char*>(VirtualAlloc(nullptr, (pages + 1) * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!base) return nullptr;
  DWORD old = 0;
  VirtualProtect(base + pages * 4096, 4096, PAGE_NOACCESS, &old);
  void* p = base + pages * 4096 - rounded;
  {
    std::lock_guard<std::mutex> lock(g_guard_mu);
    g_guarded[reinterpret_cast<uint64_t>(p)] = n;
    g_guard_any.store(1);
  }
  static std::atomic<int> told{0};
  if (told.fetch_add(1) < 400)
    fprintf(stderr, "[guard] %zu bytes at %p (frame %ld)\n", n, p, ShimFrameNumber());
  return p;
#else
  return malloc(n);
#endif
}
// The requested size of a guarded block, or 0 if p is not one.
size_t GuardedSize(void* p) {
  if (!g_guard_any.load(std::memory_order_relaxed)) return 0;
  std::lock_guard<std::mutex> lock(g_guard_mu);
  auto it = g_guarded.find(reinterpret_cast<uint64_t>(p));
  return it == g_guarded.end() ? 0 : it->second;
}

void ArcFree(void* p) {
  if (!p) return;
  CheckFreeWatch(p);
  if (GuardedSize(p)) return;
  int state = g_leak_state.load(std::memory_order_relaxed);
  if (state < 0) {
    state = getenv("ARC_LEAK_FREE") != nullptr ? 1 : 0;
    g_leak_state.store(state, std::memory_order_relaxed);
  }
  // A posix_memalign block (Windows _aligned_malloc) cannot go to free(); see ShimTakeAligned.
  if (ShimTakeAligned(p)) {
    if (state != 1) {
#if defined(_WIN32)
      _aligned_free(p);
#else
      free(p);
#endif
    }
    return;
  }
  const bool stats = MemStats();
  if (state == 1) {
    if (stats) g_leaked_bytes.fetch_add(static_cast<long long>(BlockSize(p)), std::memory_order_relaxed);
    return;
  }
  if (stats) {
    g_live_bytes.fetch_sub(static_cast<long long>(BlockSize(p)), std::memory_order_relaxed);
    g_frees.fetch_add(1, std::memory_order_relaxed);
  }
  free(p);
}

// malloc, so that what it hands back can be zeroed.
//
// Bionic grows its heap by mapping pages, and a fresh page is zero. A program
// that never shrinks -- a game loading its content -- therefore sees zeroed
// memory from most of its allocations, and shipped code can depend on that
// without anybody noticing, because on the device it is true. This heap hands
// back whatever the last owner left. ARC_ZERO_HEAP makes the two agree.
//
// ponytail: zeroes everything rather than working out who needs it. The cost
// is one memset per allocation; if that ever shows up in a profile, the answer
// is to find the type that depends on it, not to make this cleverer.
void* ArcMalloc(size_t n) {
  if (GuardWanted(n)) return GuardAlloc(n);
  static const bool zero = getenv("ARC_ZERO_HEAP") != nullptr;
  void* p = zero ? calloc(1, n) : malloc(n);
  if (p && MemStats()) {
    g_live_bytes.fetch_add(static_cast<long long>(BlockSize(p)), std::memory_order_relaxed);
    g_allocs.fetch_add(1, std::memory_order_relaxed);
  }
  return p;
}

void* ArcCalloc(size_t n, size_t m) {
  if (m && n <= SIZE_MAX / m && GuardWanted(n * m)) return GuardAlloc(n * m);  // VirtualAlloc pages are zero
  void* p = calloc(n, m);
  if (p && MemStats()) {
    g_live_bytes.fetch_add(static_cast<long long>(BlockSize(p)), std::memory_order_relaxed);
    g_allocs.fetch_add(1, std::memory_order_relaxed);
  }
  return p;
}

void* ArcRealloc(void* p, size_t n) {
  if (p) CheckFreeWatch(p);  // reported even if the block grows in place
  if (const size_t had = p ? GuardedSize(p) : 0) {
    void* q = n ? ArcMalloc(n) : nullptr;
    if (q) memcpy(q, p, had < n ? had : n);
    return q;  // the guarded block stays (see GuardAlloc)
  }
  if (GuardWanted(n)) {
    void* q = GuardAlloc(n);
    if (q && p) {
      const size_t had = BlockSize(p);
      memcpy(q, p, had < n ? had : n);
      ArcFree(p);
    }
    return q;
  }
  if (MemStats()) {
    const size_t had = BlockSize(p);
    void* q = realloc(p, n);
    if (q || n == 0)
      g_live_bytes.fetch_add(static_cast<long long>(BlockSize(q)) - static_cast<long long>(had),
                             std::memory_order_relaxed);
    return q;
  }
  static const bool zero = getenv("ARC_ZERO_HEAP") != nullptr;
  if (!zero) return realloc(p, n);
  // Only the part past the old contents is new, and only that part may be
  // zeroed: realloc's contract is that everything up to the old size survives.
#if defined(_WIN32)
  const size_t had = p ? _msize(p) : 0;
#else
  const size_t had = p ? malloc_usable_size(p) : 0;
#endif
  void* q = realloc(p, n);
  if (q && n > had) memset(static_cast<char*>(q) + had, 0, n - had);
  return q;
}

// A pure virtual call, answered instead of aborted.
//
// libc++ prints "Pure virtual function called!" and aborts, which is the right
// thing when the program is at fault. Here the program is a shipped binary and
// the fault is ours: an object it still has listed has had its derived
// destructor run, so its vptr is its abstract base's and slot after slot is
// this handler. The engine hits it while walking its consumable registry,
// calling getName() on 1525 entries to find one by name -- and eighteen of
// those entries are dead.
//
// Aborting there ends the boot. Answering with an empty string does not: the
// caller strcmp()s the name it got against the one it wants, does not match,
// and moves on to the next entry. The one it wants is still in the list.
//
// ponytail: an empty string is the right answer for the getName() this is
// actually hit from, and a plausible-but-wrong one for any other pure virtual
// -- a caller expecting a number gets a pointer-sized one. So it is off unless
// ARC_PURE_VIRTUAL=skip asks for it, and it says how many times it answered,
// because a boot that needed this a thousand times is not a boot that worked.
// The fix is to stop the engine destroying registered objects; this is what
// makes the rest of the boot reachable while that is still true.
const char* PureVirtual() {
  static std::atomic<long> answered{0};
  const long n = ++answered;
  if (n <= 8 || n % 1000 == 0) {
    // Which call site, because the answer is only right for one of them.
    // An empty string suits the getName() walk this was written for and is a
    // pointer-shaped lie to anything else -- and the run that ended three
    // calls after these appeared was tearing a town down, not walking the
    // consumable registry. Naming the caller is what tells those apart.
    fprintf(stderr,
            "[pure] a pure virtual was called on a dead object; answered with"
            " an empty string (%ld so far)\n",
            n);
    const size_t depth = arc_frame_count();
    for (size_t i = 0; i < depth && i < 4; ++i)
      fprintf(stderr, "[pure]     from %#llx\n",
              static_cast<unsigned long long>(arc_frame_at(i)));
  }
  return "";
}

// strrchr and atoi, given a name that is not there.
//
// FetchMTXItems builds a store request by taking each item's id and reading
// the number after its last dot: atoi(strrchr(id, '.') + 1), falling back to
// atoi(id) when there is no dot. One of this catalogue's items has no id at
// all, so both calls get a null pointer -- and Bionic's versions would fault
// on that too, which says the item is meant to have an id and ours does not.
//
// The store is not on the way into the town, so the honest options are to
// crash on the way past it or to let it produce a zero. These produce the
// zero: strrchr answers "no dot", which is a case the caller already handles,
// and atoi answers 0, which is what it answers for any string without digits.
//
// ponytail: two functions, not a null-safe libc. Off unless
// ARC_NULL_SAFE_STR is set, and each one says so the first time, because a
// null name is a missing catalogue and that is worth fixing rather than
// tolerating forever.
bool NullSafeStrings() {
  static const bool on = getenv("ARC_NULL_SAFE_STR") != nullptr;
  return on;
}

void SaidNull(const char* fn) {
  static std::mutex lock;
  static std::vector<const char*> said;
  std::lock_guard<std::mutex> held(lock);
  for (const char* p : said)
    if (strcmp(p, fn) == 0) return;
  said.push_back(fn);
  fprintf(stderr, "[str] %s was given a null pointer; answering as if the"
                  " string were empty\n", fn);
}

char* StrrchrSafe(const char* s, int c) {
  if (!s) {
    if (!NullSafeStrings()) return const_cast<char*>(strrchr(s, c));
    SaidNull("strrchr");
    return nullptr;
  }
  return const_cast<char*>(strrchr(s, c));
}

int AtoiSafe(const char* s) {
  if (!s) {
    if (!NullSafeStrings()) return atoi(s);
    SaidNull("atoi");
    return 0;
  }
  return atoi(s);
}

const Entry kExplicit[] = {
    {"strrchr", reinterpret_cast<void*>(&StrrchrSafe)},
    {"atoi", reinterpret_cast<void*>(&AtoiSafe)},
    {"free", reinterpret_cast<void*>(&ArcFree)},
    {"malloc", reinterpret_cast<void*>(&ArcMalloc)},
    {"realloc", reinterpret_cast<void*>(&ArcRealloc)},
    {"calloc", reinterpret_cast<void*>(&ArcCalloc)},
    {"alcOpenDevice", reinterpret_cast<void*>(&AlcOpenDevice)},
    {"alcCloseDevice", reinterpret_cast<void*>(&AlcCloseDevice)},
    {"alcCreateContext", reinterpret_cast<void*>(&AlcCreateContext)},
    {"alcMakeContextCurrent", reinterpret_cast<void*>(&AlcMakeContextCurrent)},
    {"alcGetCurrentContext", reinterpret_cast<void*>(&AlcGetCurrentContext)},
    {"alcGetContextsDevice", reinterpret_cast<void*>(&AlcGetContextsDevice)},
    {"alcDestroyContext", reinterpret_cast<void*>(&AlcDestroyContext)},
    {"alcProcessContext", reinterpret_cast<void*>(&AlcProcessContext)},
    {"alcSuspendContext", reinterpret_cast<void*>(&AlcSuspendContext)},
    {"alcGetError", reinterpret_cast<void*>(&AlcGetError)},
    {"alcGetString", reinterpret_cast<void*>(&AlcGetString)},
    {"alGetError", reinterpret_cast<void*>(&AlGetError)},
    {"alGetString", reinterpret_cast<void*>(&AlGetString)},
    {"alGenBuffers", reinterpret_cast<void*>(&AlGenBuffers)},
    {"alGenSources", reinterpret_cast<void*>(&AlGenSources)},
    {"alDeleteBuffers", reinterpret_cast<void*>(&AlDeleteBuffers)},
    {"alDeleteSources", reinterpret_cast<void*>(&AlDeleteSources)},
    {"alBufferData", reinterpret_cast<void*>(&AlBufferData)},
    {"alDistanceModel", reinterpret_cast<void*>(&AlDistanceModel)},
    {"alListener3f", reinterpret_cast<void*>(&AlListener3f)},
    {"alListenerf", reinterpret_cast<void*>(&AlListenerf)},
    {"alListenerfv", reinterpret_cast<void*>(&AlListenerfv)},
    {"alGetListener3f", reinterpret_cast<void*>(&AlGetListener3f)},
    {"alSource3f", reinterpret_cast<void*>(&AlSource3f)},
    {"alSourcef", reinterpret_cast<void*>(&AlSourcef)},
    {"alSourcei", reinterpret_cast<void*>(&AlSourcei)},
    {"alGetSourcef", reinterpret_cast<void*>(&AlGetSourcef)},
    {"alGetSourcefv", reinterpret_cast<void*>(&AlGetSourcefv)},
    {"alGetSourcei", reinterpret_cast<void*>(&AlGetSourcei)},
    {"alSourcePlay", reinterpret_cast<void*>(&AlSourcePlay)},
    {"alSourcePause", reinterpret_cast<void*>(&AlSourcePause)},
    {"alSourceStop", reinterpret_cast<void*>(&AlSourceStop)},
    {"alSourceRewind", reinterpret_cast<void*>(&AlSourceRewind)},
    {"alSourceQueueBuffers", reinterpret_cast<void*>(&AlSourceQueueBuffers)},
    {"alSourceUnqueueBuffers",
     reinterpret_cast<void*>(&AlSourceUnqueueBuffers)},

    {"__android_log_print", reinterpret_cast<void*>(&AndroidLogPrint)},
    {"__android_log_vprint", reinterpret_cast<void*>(&AndroidLogVPrint)},
    {"__android_log_write", reinterpret_cast<void*>(&AndroidLogWrite)},
    {"__android_log_assert", reinterpret_cast<void*>(&AndroidLogAssert)},
    {"__memcpy_chk", reinterpret_cast<void*>(&MemcpyChk)},
    {"__memmove_chk", reinterpret_cast<void*>(&MemmoveChk)},
    {"__strcpy_chk", reinterpret_cast<void*>(&StrcpyChk)},
    {"__strcat_chk", reinterpret_cast<void*>(&StrcatChk)},
    {"__strlen_chk", reinterpret_cast<void*>(&StrlenChk)},
    {"__strchr_chk", reinterpret_cast<void*>(&StrchrChk)},
    {"__vsnprintf_chk", reinterpret_cast<void*>(&VsnprintfChk)},
    {"__assert2", reinterpret_cast<void*>(&Assert2)},
    {"__stack_chk_fail", reinterpret_cast<void*>(&StackChkFail)},
    {"__stack_chk_guard", reinterpret_cast<void*>(&g_stack_chk_guard)},
    {"__errno", reinterpret_cast<void*>(&Errno)},
    {"__cxa_atexit", reinterpret_cast<void*>(&CxaAtexit)},
    {"__cxa_finalize", reinterpret_cast<void*>(&CxaFinalize)},
    {"exit", reinterpret_cast<void*>(&GuestExit)},
    {"_exit", reinterpret_cast<void*>(&GuestExit)},
    {"_Exit", reinterpret_cast<void*>(&GuestExit)},
    {"abort", reinterpret_cast<void*>(&GuestAbort)},

#if defined(ARC_HAVE_ZLIB)
    // Statically linked libraries bind by explicit address: they are inside
    // our own executable, so a by-name runtime lookup cannot see them. This is
    // the pattern OpenAL and the GL loader follow too. Bionic's zlib is stock
    // zlib, so every signature matches.
    {"zlibVersion", reinterpret_cast<void*>(&zlibVersion)},
    {"crc32", reinterpret_cast<void*>(&crc32)},
#endif
};

// --- layer 2: same function, different name on this host --------------------
// Every entry here must be ABI-identical, not merely similar. `mkdir` is the
// cautionary case: Bionic takes (path, mode), the Microsoft CRT's `_mkdir`
// takes (path). Aliasing those would compile, link, run, and corrupt the
// stack. Anything whose signature differs is deliberately left unresolved so
// it shows up in the work list and gets a real wrapper.
struct Alias {
  const char* from;
  const char* to;
};

const Alias kAliases[] = {
#if defined(_WIN32)
    {"strdup", "_strdup"},
    {"strcasecmp", "_stricmp"},
    {"strncasecmp", "_strnicmp"},
    {"fileno", "_fileno"},
    {"isatty", "_isatty"},
    {"unlink", "_unlink"},
    {"putenv", "_putenv"},
    {"fdopen", "_fdopen"},
    // off_t is 64-bit on Android, which is what _fseeki64 takes.
    {"fseeko", "_fseeki64"},
    {"ftello", "_ftelli64"},
    // long is 64-bit on Android and 32-bit here (local, 2026-12-01). The CRT's own long versions return 32 bits
    // in eax, so a negative result reached the guest zero-extended (strtol("-1") read as 4294967295 in x0) and
    // anything past 2^31 was clamped. These are the same functions at 64 bits.
    {"atol", "_atoi64"},
    {"strtol", "_strtoi64"},
    {"strtoul", "_strtoui64"},
    {"ftell", "_ftelli64"},
    {"fseek", "_fseeki64"},
    {"wcstol", "_wcstoi64"},
    {"wcstoul", "_wcstoui64"},
#endif
};

// --- layer 3: the host C runtime -------------------------------------------

void* HostLookup(const char* name) {
#if defined(_WIN32)
  // The UCRT is where the standard C library actually lives; the
  // api-ms-win-crt-* names are forwarders onto it.
  static HMODULE ucrt = GetModuleHandleA("ucrtbase.dll")
                            ? GetModuleHandleA("ucrtbase.dll")
                            : LoadLibraryA("ucrtbase.dll");
  return ucrt ? reinterpret_cast<void*>(GetProcAddress(ucrt, name)) : nullptr;
#else
  return dlsym(RTLD_DEFAULT, name);
#endif
}

}  // namespace

void ShimWatchFree(uint64_t addr, uint64_t tag) { WatchFree(addr, tag); }
void ShimWatchFreeExact(uint64_t addr, uint64_t tag) { WatchFreeExact(addr, tag); }
void ShimUnwatchFree(uint64_t addr) { UnwatchFree(addr); }
long ShimFreedAt(uint64_t addr) { return FreedAt(addr); }

// Names the host must answer even though a lifted dependency defines them.
//
// The resolver prefers lifted code for everything, and rightly: a guest's own
// implementation is the one the guest was built against. The exception is a
// function whose whole job is to end the process.
// Local, 2026-11-30: set when the game logs "Load Completed", so the host can end the leak relative to the
// load being finished rather than to a frame number (ARC_LEAK_AFTER_LOAD in arc_boot).
std::atomic<bool> g_load_completed{false};
void ShimNoteLoadCompleted() {
  if (!g_load_completed.exchange(true)) fprintf(stderr, "[shim] game reports Load Completed\n");
}
bool ShimLoadCompleted() { return g_load_completed.load(); }
// Local, 2026-11-30: how many times the game has logged "Server save Done!" (ScorpioC), so the host can wait
// for the save that pause() starts before it lets the process end.
// posix_memalign blocks (local, 2026-11-30). On Windows they come from _aligned_malloc, which free() cannot
// release -- and the guest frees them with free(). Kept in a set so ArcFree can send them to _aligned_free.
// The set is only locked once an aligned block exists.
std::mutex g_aligned_mu;
std::unordered_map<void*, size_t> g_aligned;
std::atomic<long> g_aligned_count{0};
std::atomic<long long> g_aligned_total{0};
void ShimNoteAligned(void* p, size_t size) {
  if (!p) return;
  std::lock_guard<std::mutex> held(g_aligned_mu);
  g_aligned[p] = size;
  g_aligned_count.store(static_cast<long>(g_aligned.size()));
  g_aligned_total.fetch_add(1);
}
bool ShimTakeAligned(void* p) {
  if (g_aligned_count.load(std::memory_order_relaxed) == 0) return false;
  std::lock_guard<std::mutex> held(g_aligned_mu);
  auto it = g_aligned.find(p);
  if (it == g_aligned.end()) return false;
  g_aligned.erase(it);
  g_aligned_count.store(static_cast<long>(g_aligned.size()));
  return true;
}
void ShimMemReport(FILE* out) {
  long long aligned_bytes = 0;
  {
    std::lock_guard<std::mutex> held(g_aligned_mu);
    for (const auto& kv : g_aligned) aligned_bytes += static_cast<long long>(kv.second);
  }
  fprintf(out, "[memstats] live %lld MB, kept by leak mode %lld MB, allocs %lld, frees %lld, aligned live %ld (%lld MB) of %lld made\n",
          g_live_bytes.load() >> 20, g_leaked_bytes.load() >> 20, g_allocs.load(), g_frees.load(),
          g_aligned_count.load(), aligned_bytes >> 20, g_aligned_total.load());
}

std::atomic<long> g_saves_done{0};
std::atomic<long> g_saves_started{0};
std::atomic<int64_t> g_last_save_done_ms{-1};  // ms since launch of the last "Server save Done!"; -1 none yet
std::atomic<long> g_button_seq{0};
std::atomic<int> g_button_id{0};
void ShimNoteLogText(const char* text) {
  if (!text) return;
#if defined(_WIN32)
  // ARC_STACK_ON=TEXT (local, 2026-12-01): when a game log line contains TEXT, print the call chain that logged
  // it (lifted functions are host functions, so the host stack is the guest call chain; tools\logsum.py LOG
  // --stacks names the frames). At most 8 times a run. Made to find who restarts the Project Springfield
  // town load ("SetNextState <LoadingState> from <MainState>").
  static const char* const stack_on = [] {
    const char* e = getenv("ARC_STACK_ON");
    return e && *e ? e : nullptr;
  }();
  static std::atomic<int> stacks_printed{0};
  if (stack_on && strstr(text, stack_on) && stacks_printed.fetch_add(1) < 8) {
    void* frames[62];
    const USHORT got = RtlCaptureStackBackTrace(0, 62, frames, nullptr);
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    fprintf(stderr, "[stack] call chain of the log line containing \"%s\":\n", stack_on);
    for (USHORT i = 0; i < got; ++i) {
      const uint64_t pc = reinterpret_cast<uint64_t>(frames[i]);
      if (pc >= exe && pc < exe + 0x10000000)
        fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
    }
  }
#endif
  if (strstr(text, "Server save Done")) {
    g_saves_done.fetch_add(1);
    g_last_save_done_ms.store(ShimMsSinceLaunch());
  }
  else if (strstr(text, "Server save on thread")) g_saves_started.fetch_add(1);
  else if (const char* b = strstr(text, "Button Selected: ButtonID:")) {
    g_button_id.store(atoi(b + 26));
    g_button_seq.fetch_add(1);
  }
}
long ShimLastButton(int* id) {
  *id = g_button_id.load();
  return g_button_seq.load();
}
long ShimSavesDone() { return g_saves_done.load(); }
long ShimSavesStarted() { return g_saves_started.load(); }
int64_t ShimLastSaveDoneMs() { return g_last_save_done_ms.load(); }

// Socket traffic (see shim.h, local 2026-12-01).
std::atomic<int64_t> g_net_sent{0}, g_net_recv{0}, g_net_last_ms{0};
int64_t ShimMsSinceLaunch() { return static_cast<int64_t>(ShimSecondsSinceLaunch() * 1000.0); }
void ShimNoteNetIo(bool sent, int64_t bytes) {
  if (bytes <= 0) return;
  (sent ? g_net_sent : g_net_recv).fetch_add(bytes);
  g_net_last_ms.store(ShimMsSinceLaunch());
}
int64_t ShimNetBytesSent() { return g_net_sent.load(); }
int64_t ShimNetBytesReceived() { return g_net_recv.load(); }
int64_t ShimNetLastIoMs() { return g_net_last_ms.load(); }
// Startup stages and frame numbers (local, 2026-11-30). The host reports each frame; the game's state changes
// are printed as "[stage] +12.3s frame 845  LoadingState > DLCTask", which is the console's view of the load.
std::atomic<long> g_frame_no{0};
const auto g_launch = std::chrono::steady_clock::now();
char g_stage[64] = "start";
std::mutex g_stage_mu;
void ShimNoteFrame(long frame) { g_frame_no.store(frame, std::memory_order_relaxed); }
long ShimFrameNumber() { return g_frame_no.load(std::memory_order_relaxed); }
double ShimSecondsSinceLaunch() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_launch).count();
}
std::atomic<int> g_screen_w{0}, g_screen_h{0};
std::atomic<long> g_screen_gen{0};
void ShimSetScreenSize(int w, int h) {
  g_screen_w.store(w);
  g_screen_h.store(h);
  g_screen_gen.fetch_add(1);
}
void ShimScreenSize(int* w, int* h, long* generation) {
  *w = g_screen_w.load();
  *h = g_screen_h.load();
  *generation = g_screen_gen.load();
}
// ARC_STAGE_CONSOLE=1 (local, 2026-11-30): the same progress lines also go to the console window the game was
// started from (CONOUT$), since stderr is redirected to the log. play-native.cmd sets it.
void ShimConsoleLine(const char* fmt, ...) {
  static FILE* const con = [] {
    const char* e = getenv("ARC_STAGE_CONSOLE");
    FILE* f = (e && *e && *e != '0') ? fopen("CONOUT$", "w") : (FILE*)nullptr;
    if (e && *e && *e != '0') fprintf(stderr, "[console] progress lines %s\n", f ? "on" : "unavailable (no console)");
    return f;
  }();
  if (!con) return;
  static std::mutex mu;
  std::lock_guard<std::mutex> held(mu);
  fprintf(con, "  %6.1fs  ", ShimSecondsSinceLaunch());
  va_list ap;
  va_start(ap, fmt);
  vfprintf(con, fmt, ap);
  va_end(ap);
  fputc('\n', con);
  fflush(con);
}
void ShimNoteStage(const char* to, const char* from) {
  std::lock_guard<std::mutex> held(g_stage_mu);
  snprintf(g_stage, sizeof g_stage, "%s", to ? to : "?");
  fprintf(stderr, "[stage] +%.1fs frame %ld  %s > %s\n", ShimSecondsSinceLaunch(), g_frame_no.load(),
          from && *from ? from : "?", g_stage);
  fflush(stderr);
  ShimConsoleLine("stage  %s > %s", from && *from ? from : "?", g_stage);
}
void ShimCurrentStage(char* out, size_t n) {
  std::lock_guard<std::mutex> held(g_stage_mu);
  snprintf(out, n, "%s", g_stage);
}
std::atomic<bool> g_tap_to_continue{false};
void ShimNoteTapToContinue() { g_tap_to_continue.store(true); }
// The game's keyboard request (local, 2026-12-01), from the JNI layer to the host's frame loop.
std::mutex g_keyboard_mu;
bool g_keyboard_requested = false;
std::string g_keyboard_initial;
void ShimNoteKeyboardRequest(const char* initial) {
  std::lock_guard<std::mutex> held(g_keyboard_mu);
  g_keyboard_requested = true;
  g_keyboard_initial = initial ? initial : "";
}
bool ShimTakeKeyboardRequest(std::string* initial) {
  std::lock_guard<std::mutex> held(g_keyboard_mu);
  if (!g_keyboard_requested) return false;
  g_keyboard_requested = false;
  if (initial) *initial = g_keyboard_initial;
  return true;
}
bool ShimTapToContinueSeen() { return g_tap_to_continue.load(); }
// The game's picker request (local, 2026-12-11), from the JNI layer to the host's frame loop.
std::mutex g_picker_mu;
bool g_picker_requested = false;
std::string g_picker_title;
std::vector<std::string> g_picker_choices;
int g_picker_chosen = 0;
void ShimNotePickerRequest(const std::string& title, const std::vector<std::string>& choices, int chosen) {
  std::lock_guard<std::mutex> held(g_picker_mu);
  g_picker_requested = true;
  g_picker_title = title;
  g_picker_choices = choices;
  g_picker_chosen = chosen;
}
bool ShimTakePickerRequest(std::string* title, std::vector<std::string>* choices, int* chosen) {
  std::lock_guard<std::mutex> held(g_picker_mu);
  if (!g_picker_requested) return false;
  g_picker_requested = false;
  *title = g_picker_title;
  *choices = g_picker_choices;
  *chosen = g_picker_chosen;
  return true;
}
// The storage permission request (local, 2026-12-13), from the JNI layer to the host's frame loop.
std::atomic<bool> g_storage_permission_requested{false};
void ShimNoteStoragePermissionRequest() { g_storage_permission_requested = true; }
bool ShimTakeStoragePermissionRequest() { return g_storage_permission_requested.exchange(false); }

// The portrait's Save (local, 2026-12-13), from the JNI layer to the host's frame loop.
std::mutex g_share_mu;
bool g_share_requested = false;
std::string g_share_path;
void ShimNoteShareImage(const char* guest_path) {
  std::lock_guard<std::mutex> held(g_share_mu);
  g_share_requested = true;
  g_share_path = guest_path ? guest_path : "";
}
bool ShimTakeShareImage(std::string* guest_path) {
  std::lock_guard<std::mutex> held(g_share_mu);
  if (!g_share_requested) return false;
  g_share_requested = false;
  *guest_path = g_share_path;
  return true;
}

// The town portrait's tiles (local, 2026-12-13; see shim.h). The game's own libpng (1.4.4) reads them back, so they are
// plain 8-bit RGBA PNGs: one IHDR, one zlib IDAT of filter-0 rows, top row first, and IEND.
bool ShimSaveFramePng(const char* guest_path) {
#if defined(ARC_HAVE_ZLIB)
  if (!guest_path) return false;
  std::vector<unsigned char> src;
  int vw = 0, vh = 0;
  if (!ShimGlReadFrame(&src, &vw, &vh)) return false;
  // The tile is the game's own screen size. With Smooth Edges the frame is drawn into a larger target of the port's
  // (ARC_RENDER_SCALE), so it is averaged down to the size the game knows; the stitch places tiles by that size (a
  // 2x target gave a picture of four zoomed-in corners, hidden run 2026-12-13).
  int w = vw, h = vh;
  long generation = 0;
  ShimScreenSize(&w, &h, &generation);
  if (w <= 0 || h <= 0 || w > vw || h > vh) w = vw, h = vh;
  std::vector<unsigned char> px;
  if (w == vw && h == vh) {
    px.swap(src);
  } else {
    px.resize(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
      const int y0 = static_cast<int>(static_cast<int64_t>(y) * vh / h);
      const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<int64_t>(y + 1) * vh / h));
      for (int x = 0; x < w; ++x) {
        const int x0 = static_cast<int>(static_cast<int64_t>(x) * vw / w);
        const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<int64_t>(x + 1) * vw / w));
        unsigned sum[4] = {0, 0, 0, 0};
        for (int sy = y0; sy < y1; ++sy)
          for (int sx = x0; sx < x1; ++sx)
            for (int ch = 0; ch < 4; ++ch) sum[ch] += src[(static_cast<size_t>(sy) * vw + sx) * 4 + ch];
        const unsigned n = static_cast<unsigned>((y1 - y0) * (x1 - x0));
        for (int ch = 0; ch < 4; ++ch)
          px[(static_cast<size_t>(y) * w + x) * 4 + ch] = static_cast<unsigned char>((sum[ch] + n / 2) / n);
      }
    }
  }
  // Rows top first (GL's origin is bottom left), each led by filter type 0, and alpha forced opaque: the frame's
  // alpha channel is whatever blending left in it.
  const size_t row = static_cast<size_t>(w) * 4;
  std::vector<unsigned char> raw((row + 1) * h);
  for (int y = 0; y < h; ++y) {
    unsigned char* out = &raw[(row + 1) * y];
    out[0] = 0;
    memcpy(out + 1, &px[row * (h - 1 - y)], row);
    for (size_t x = 4; x <= row; x += 4) out[x] = 0xff;
  }
  uLongf zlen = compressBound(static_cast<uLong>(raw.size()));
  std::vector<unsigned char> z(zlen);
  if (compress2(z.data(), &zlen, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return false;
  std::vector<unsigned char> file = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  auto put32 = [&file](uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) file.push_back(static_cast<unsigned char>(v >> s));
  };
  auto chunk = [&](const char* type, const unsigned char* data, size_t n) {
    put32(static_cast<uint32_t>(n));
    const size_t start = file.size();
    file.insert(file.end(), type, type + 4);
    if (n) file.insert(file.end(), data, data + n);
    put32(static_cast<uint32_t>(crc32(0, &file[start], static_cast<uInt>(file.size() - start))));
  };
  const unsigned char ihdr[13] = {static_cast<unsigned char>(w >> 24), static_cast<unsigned char>(w >> 16),
                                  static_cast<unsigned char>(w >> 8),  static_cast<unsigned char>(w),
                                  static_cast<unsigned char>(h >> 24), static_cast<unsigned char>(h >> 16),
                                  static_cast<unsigned char>(h >> 8),  static_cast<unsigned char>(h),
                                  8, 6, 0, 0, 0};  // 8 bits, RGBA, deflate, adaptive filtering, no interlace
  chunk("IHDR", ihdr, sizeof ihdr);
  chunk("IDAT", z.data(), zlen);
  chunk("IEND", nullptr, 0);
  FILE* f = ShimFopenGuest(guest_path, "wb");
  if (!f) return false;
  const bool ok = fwrite(file.data(), 1, file.size(), f) == file.size();
  return fclose(f) == 0 && ok;
#else
  (void)guest_path;
  return false;
#endif
}
// Cutscene video requests (local, 2026-12-02), from the JNI layer to the host's frame loop.
std::mutex g_video_mu;
bool g_video_requested = false, g_video_stop = false, g_video_stop_completed = false;
std::string g_video_path;
int g_video_flags = 0;
void ShimNoteVideoRequest(const char* path, int flags) {
  std::lock_guard<std::mutex> held(g_video_mu);
  g_video_requested = true;
  g_video_path = path ? path : "";
  g_video_flags = flags;
}
bool ShimTakeVideoRequest(std::string* path, int* flags) {
  std::lock_guard<std::mutex> held(g_video_mu);
  if (!g_video_requested) return false;
  g_video_requested = false;
  if (path) *path = g_video_path;
  if (flags) *flags = g_video_flags;
  return true;
}
void ShimNoteVideoStop(bool completed) {
  std::lock_guard<std::mutex> held(g_video_mu);
  g_video_stop = true;
  g_video_stop_completed = completed;
}
bool ShimTakeVideoStop(bool* completed) {
  std::lock_guard<std::mutex> held(g_video_mu);
  if (!g_video_stop) return false;
  g_video_stop = false;
  if (completed) *completed = g_video_stop_completed;
  return true;
}

void ShimStopLeaking() {
  // Blocks freed while leaking stay leaked: they may still be pointed at by
  // whatever the walk left dangling, and handing them back now is the exact
  // hazard the knob existed to avoid. Only frees from here on are honoured.
  if (g_leak_state.exchange(0, std::memory_order_relaxed) == 1)
    fprintf(stderr, "[shim] recycling freed memory from now on\n");
}

uint64_t ShimOverride(const char* name) {
  static const char* const how = getenv("ARC_PURE_VIRTUAL");
  if (how && strcmp(how, "skip") == 0 &&
      strcmp(name, "__cxa_pure_virtual") == 0)
    return reinterpret_cast<uint64_t>(&PureVirtual);
  return 0;
}

uint64_t ShimResolve(const char* name) {
  // First: anything taking a guest va_list. Several of these also exist as
  // plain forwarders elsewhere in the shim, and forwarding is the wrong answer
  // -- the argument layouts do not match.
  // Before all of them: the imports that take or return a float. Those
  // cannot go through the integer bridge the rest of these use, so they are
  // bound as context-taking natives and have to win over any plain forwarder
  // of the same name elsewhere in the shim.
  if (uint64_t a = ShimResolveAudio(name)) return a;
  if (uint64_t a = ShimResolveMath(name)) return a;
  if (uint64_t a = ShimResolveVarargs(name)) return a;
  if (uint64_t a = ShimResolvePthread(name)) return a;
  if (uint64_t a = ShimResolvePosix(name)) return a;
  if (uint64_t a = ShimResolveGL(name)) return a;
  if (uint64_t a = ShimResolveZlib(name)) return a;
  if (uint64_t a = ShimResolveAsset(name)) return a;
  if (uint64_t a = ShimResolveFile(name)) return a;
  if (uint64_t a = ShimResolveSys(name)) return a;

  for (const Entry& e : kExplicit)
    if (strcmp(e.name, name) == 0) return reinterpret_cast<uint64_t>(e.fn);

  for (const Alias& a : kAliases)
    if (strcmp(a.from, name) == 0)
      return reinterpret_cast<uint64_t>(HostLookup(a.to));

  return reinterpret_cast<uint64_t>(HostLookup(name));
}

size_t ShimExplicitCount() { return sizeof(kExplicit) / sizeof(kExplicit[0]); }

uint64_t ShimHandOut(uint64_t address, const char* name) {
  if (!address) return 0;
  // The dispatcher keeps the name pointer rather than a copy of the string,
  // and the caller's is the guest's own memory, so it is interned here. A
  // deque and not a vector: a vector reallocates, and a short string keeps its
  // characters inside the object itself, so every pointer handed out earlier
  // would be left dangling. GL entry point names are all short.
  static std::mutex lock;
  static std::deque<std::string> interned;
  const char* kept = "handed out at run time";
  if (name && *name) {
    std::lock_guard<std::mutex> held(lock);
    interned.emplace_back(name);
    kept = interned.back().c_str();
  }
  arc_register_native(address, kept);
  return address;
}

}  // namespace arc

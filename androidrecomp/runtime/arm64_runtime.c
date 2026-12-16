// Runtime support for lifted code that cannot be expressed inline.
//
// `arc_dispatch` is deliberately not here: it needs the address -> function
// table, which only the generated module knows, so the generated code defines
// it.

#include "arm64_context.h"

#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#define ARC_THREAD_LOCAL __declspec(thread)
#else
#define ARC_THREAD_LOCAL __thread
#endif

// One reservation per thread, which is what the architecture gives you.
static ARC_THREAD_LOCAL Arm64Reservation t_reservation;

uint64_t arc_load_exclusive(Arm64Ctx* c, uint64_t addr, int bytes) {
  (void)c;
  uint64_t v = 0;
  switch (bytes) {
    case 1: v = arc_ld8(addr); break;
    case 2: v = arc_ld16(addr); break;
    case 4: v = arc_ld32(addr); break;
    default: v = arc_ld64(addr); break;
  }
  t_reservation.address = addr;
  t_reservation.value = v;
  t_reservation.valid = 1;
  return v;
}

static int compare_exchange(uint64_t addr, uint64_t expected, uint64_t desired,
                            int bytes) {
#if defined(_MSC_VER)
  switch (bytes) {
    case 1:
      return _InterlockedCompareExchange8((char*)(uintptr_t)addr,
                                          (char)desired,
                                          (char)expected) == (char)expected;
    case 2:
      return _InterlockedCompareExchange16((short*)(uintptr_t)addr,
                                           (short)desired,
                                           (short)expected) == (short)expected;
    case 4:
      return _InterlockedCompareExchange((long*)(uintptr_t)addr, (long)desired,
                                         (long)expected) == (long)expected;
    default:
      return _InterlockedCompareExchange64((__int64*)(uintptr_t)addr,
                                           (__int64)desired,
                                           (__int64)expected) ==
             (__int64)expected;
  }
#else
  switch (bytes) {
    case 1:
      return __sync_bool_compare_and_swap((uint8_t*)(uintptr_t)addr,
                                          (uint8_t)expected, (uint8_t)desired);
    case 2:
      return __sync_bool_compare_and_swap((uint16_t*)(uintptr_t)addr,
                                          (uint16_t)expected,
                                          (uint16_t)desired);
    case 4:
      return __sync_bool_compare_and_swap((uint32_t*)(uintptr_t)addr,
                                          (uint32_t)expected,
                                          (uint32_t)desired);
    default:
      return __sync_bool_compare_and_swap((uint64_t*)(uintptr_t)addr, expected,
                                          desired);
  }
#endif
}

// Returns 0 on success, 1 on failure -- the same sense as the instruction's
// status register.
uint32_t arc_store_exclusive(Arm64Ctx* c, uint64_t addr, uint64_t value,
                             int bytes) {
  (void)c;
  if (!t_reservation.valid || t_reservation.address != addr) return 1;
  t_reservation.valid = 0;
  return compare_exchange(addr, t_reservation.value, value, bytes) ? 0 : 1;
}

// --- high half of a 128-bit product ----------------------------------------
// No portable C type holds this, so it is the compiler's intrinsic where one
// exists and long multiplication where it does not.
uint64_t arc_umulh(uint64_t a, uint64_t b) {
#if defined(_MSC_VER) && defined(_M_X64)
  return __umulh(a, b);
#elif defined(__SIZEOF_INT128__)
  return (uint64_t)(((unsigned __int128)a * b) >> 64);
#else
  uint64_t alo = a & 0xFFFFFFFFu, ahi = a >> 32;
  uint64_t blo = b & 0xFFFFFFFFu, bhi = b >> 32;
  uint64_t mid = ahi * blo + ((alo * blo) >> 32);
  return ahi * bhi + (mid >> 32) + ((alo * bhi + (mid & 0xFFFFFFFFu)) >> 32);
#endif
}

uint64_t arc_smulh(uint64_t a, uint64_t b) {
#if defined(_MSC_VER) && defined(_M_X64)
  return (uint64_t)__mulh((__int64)a, (__int64)b);
#elif defined(__SIZEOF_INT128__)
  return (uint64_t)((((__int128)(int64_t)a * (int64_t)b)) >> 64);
#else
  // Unsigned high, corrected for each operand's sign.
  uint64_t hi = arc_umulh(a, b);
  if ((int64_t)a < 0) hi -= b;
  if ((int64_t)b < 0) hi -= a;
  return hi;
#endif
}

// The thread pointer. Bionic points TPIDR_EL0 at a per-thread control block,
// and compiled code indexes off it and dereferences without checking -- so
// returning zero is not "no value", it is a null pointer with a small offset
// added, which faults at a low address that looks like a lifter bug.
//
// Nothing here reads meaningful values out of the block; the guest wants it for
// its own thread-local storage. It only has to be real, zeroed, writable memory
// of a plausible size.
#define ARC_TLS_BLOCK 16384
static ARC_THREAD_LOCAL uint64_t t_tpidr;

uint64_t arc_tpidr_read(void) {
  if (!t_tpidr) t_tpidr = (uint64_t)(uintptr_t)calloc(1, ARC_TLS_BLOCK);
  return t_tpidr;
}

void arc_tpidr_write(uint64_t v) { t_tpidr = v; }

uint64_t arc_cntvct_read(void) {
#if defined(_WIN32)
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  return (uint64_t)((now.QuadPart * 1000000000LL) / freq.QuadPart);
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static ARC_THREAD_LOCAL uint64_t t_fpcr;
uint64_t arc_fpcr_read(void) { return t_fpcr; }
void arc_fpcr_write(uint64_t v) { t_fpcr = v; }

// The guest's jmp_buf is its own memory and its own size; ours has to live
// somewhere we control, so the two are paired here rather than laid on top of
// one another. Sixteen is generous for nesting -- a decoder arms one and an
// unwinder maybe another -- and reusing the oldest is better than refusing,
// because a refused setjmp is a jump that lands nowhere later.
#define ARC_JMP_SLOTS 16
typedef struct {
  uint64_t guest;
  jmp_buf host;
  /* x19-x30 and the stack pointer: what the architecture says a jump puts
     back, and what the returned-to function's own frame check depends on. */
  uint64_t saved[12];
  uint64_t sp;
  int used;
} ArcJmpSlot;
static ARC_THREAD_LOCAL ArcJmpSlot t_jmps[ARC_JMP_SLOTS];
static ARC_THREAD_LOCAL int t_jmp_next;

static void arc_jmp_save(ArcJmpSlot* slot, const Arm64Ctx* c) {
  int r;
  for (r = 19; r <= 30; ++r) slot->saved[r - 19] = c->x[r];
  slot->sp = c->sp;
}

static void arc_jmp_restore(const ArcJmpSlot* slot, Arm64Ctx* c) {
  int r;
  for (r = 19; r <= 30; ++r) c->x[r] = slot->saved[r - 19];
  c->sp = slot->sp;
}

void* arc_jmpbuf_for(Arm64Ctx* c, uint64_t guest_buffer) {
  int i;
  for (i = 0; i < ARC_JMP_SLOTS; ++i)
    if (t_jmps[i].used && t_jmps[i].guest == guest_buffer) {
      arc_jmp_save(&t_jmps[i], c);
      return &t_jmps[i].host;
    }
  for (i = 0; i < ARC_JMP_SLOTS; ++i)
    if (!t_jmps[i].used) {
      t_jmps[i].used = 1;
      t_jmps[i].guest = guest_buffer;
      arc_jmp_save(&t_jmps[i], c);
      return &t_jmps[i].host;
    }
  i = t_jmp_next;
  t_jmp_next = (t_jmp_next + 1) % ARC_JMP_SLOTS;
  t_jmps[i].guest = guest_buffer;
  arc_jmp_save(&t_jmps[i], c);
  return &t_jmps[i].host;
}

void arc_longjmp(Arm64Ctx* c, uint64_t guest_buffer, int value) {
  int i;
  for (i = 0; i < ARC_JMP_SLOTS; ++i)
    if (t_jmps[i].used && t_jmps[i].guest == guest_buffer) {
      arc_jmp_restore(&t_jmps[i], c);
      longjmp(t_jmps[i].host, value ? value : 1);
    }
  // Nothing armed this on this thread. Saying so beats jumping somewhere
  // plausible: a longjmp to the wrong frame is a crash with no explanation
  // attached to it.
  {
    char msg[96];
    snprintf(msg, sizeof(msg),
             "longjmp(%d) to a buffer no setjmp on this thread armed", value);
    arc_trap(NULL, msg);
  }
}

static ARC_THREAD_LOCAL jmp_buf* t_recovery;
static ARC_THREAD_LOCAL char t_last_trap[256];

void arc_set_recovery(void* jmp_buffer) {
  t_recovery = (jmp_buf*)jmp_buffer;
}

const char* arc_last_trap(void) { return t_last_trap; }

void arc_trap(Arm64Ctx* c, const char* what) {
  (void)c;
  snprintf(t_last_trap, sizeof(t_last_trap), "%s", what ? what : "?");
  if (t_recovery) longjmp(*t_recovery, 1);
  fprintf(stderr, "guest trap: %s\n", t_last_trap);
  abort();
}

// --- native call bridge ----------------------------------------------------

typedef struct {
  uint64_t address;
  const char* name;
} NativeEntry;

// ponytail: a linear array. It holds a few hundred imports and is searched only
// on a dispatch miss, which is once per call *out* of the guest. Sort it and
// bisect if a profile ever says otherwise.
#define ARC_MAX_NATIVES 2048
static NativeEntry g_natives[ARC_MAX_NATIVES];
static size_t g_native_count;

typedef struct {
  uint64_t address;
  const char* name;
  ArcCtxFn fn;
} CtxNative;

// Large enough for a whole JNI table -- 233 environment entries plus the
// invocation interface -- with room for the variadic handlers beside it. It
// was 64, which is smaller than the JNI table alone, so every slot past the
// sixty-fourth was dropped. The guest then branched to a real stub address the
// dispatcher had no record of, and the report said the branch went nowhere
// rather than that the table was full.
#define ARC_MAX_CTX_NATIVES 512
static CtxNative g_ctx_natives[ARC_MAX_CTX_NATIVES];
static size_t g_ctx_native_count;

// Overflowing either table is a configuration mistake, and one that produces a
// symptom pointing anywhere but here. Say so, once, rather than dropping the
// registration in silence.
// Address -> table index, open addressing (local, 2026-11-30). The linear
// scans above were the whole cost of an import call: a town load makes ~28M
// strncmp calls from the XML parser, each one walking several hundred entries
// before reaching the plain-native table. Slots hold index + 1; 0 is empty.
// The entry is written before its slot, and a 16-bit store is atomic here, so
// a reader racing a late registration (ShimHandOut) sees nothing or the entry.
#define ARC_NATIVE_HASH 8192
static volatile int16_t g_native_slot[ARC_NATIVE_HASH];
static volatile int16_t g_ctx_slot[ARC_NATIVE_HASH];
static size_t arc_addr_hash(uint64_t a) {
  a ^= a >> 33;
  a *= 0xff51afd7ed558ccdULL;
  a ^= a >> 33;
  return (size_t)(a & (ARC_NATIVE_HASH - 1));
}

static void arc_full(const char* which, const char* name) {
  static int said[2];
  const int i = which[0] == 'c' ? 0 : 1;
  if (said[i]) return;
  said[i] = 1;
  fprintf(stderr,
          "arc: the %s table is full; %s and everything after it is "
          "unregistered, and calls to them will look like branches to "
          "nowhere\n",
          which, name ? name : "?");
}

void arc_register_ctx_native(uint64_t address, const char* name, ArcCtxFn fn) {
  if (!address) return;
  if (g_ctx_native_count >= ARC_MAX_CTX_NATIVES) {
    arc_full("context native", name);
    return;
  }
  for (size_t i = 0; i < g_ctx_native_count; ++i)
    if (g_ctx_natives[i].address == address) return;
  g_ctx_natives[g_ctx_native_count].address = address;
  g_ctx_natives[g_ctx_native_count].name = name;
  g_ctx_natives[g_ctx_native_count].fn = fn;
  {
    size_t h = arc_addr_hash(address);
    while (g_ctx_slot[h]) h = (h + 1) & (ARC_NATIVE_HASH - 1);
    g_ctx_slot[h] = (int16_t)(g_ctx_native_count + 1);
  }
  ++g_ctx_native_count;
}

static int arc_find_ctx(uint64_t address) {
  size_t h = arc_addr_hash(address);
  int16_t s;
  while ((s = g_ctx_slot[h]) != 0) {
    if (g_ctx_natives[s - 1].address == address) return s - 1;
    h = (h + 1) & (ARC_NATIVE_HASH - 1);
  }
  return -1;
}

static int arc_find_native(uint64_t address) {
  size_t h = arc_addr_hash(address);
  int16_t s;
  while ((s = g_native_slot[h]) != 0) {
    if (g_natives[s - 1].address == address) return s - 1;
    h = (h + 1) & (ARC_NATIVE_HASH - 1);
  }
  return -1;
}

/* Pure library calls (local, 2026-12-06, load step 8): string and memory functions that take at most four integer
   arguments, never block and never call back into the guest. An import call to one of these skips the per-thread
   call record (it is there to say which call a stuck thread is in, and these cannot be stuck) and is made with four
   arguments, not twelve read partly from the guest stack. The trail of names (arc_trace_note) is still written. */
static uint8_t g_native_pure[ARC_MAX_NATIVES];
static int arc_pure_name(const char* name) {
  static const char* const kPure[] = {
      "strncmp", "strcmp", "memcmp", "memmove", "memcpy", "memset", "strlen", "__strlen_chk", "strchr", "strrchr",
      "strstr", "__memcpy_chk", "__memmove_chk", "__memset_chk", "strcasecmp", "strncasecmp", "memchr", "bcmp", 0};
  const char* const* p;
  if (!name) return 0;
  for (p = kPure; *p; ++p)
    if (strcmp(name, *p) == 0) return 1;
  return 0;
}

void arc_register_native(uint64_t address, const char* name) {
  if (!address) return;
  if (g_native_count >= ARC_MAX_NATIVES) {
    arc_full("native", name);
    return;
  }
  for (size_t i = 0; i < g_native_count; ++i)
    if (g_natives[i].address == address) return;
  g_natives[g_native_count].address = address;
  g_natives[g_native_count].name = name;
  g_native_pure[g_native_count] = (uint8_t)arc_pure_name(name);
  {
    size_t h = arc_addr_hash(address);
    while (g_native_slot[h]) h = (h + 1) & (ARC_NATIVE_HASH - 1);
    g_native_slot[h] = (int16_t)(g_native_count + 1);
  }
  ++g_native_count;
}

// Twelve integer arguments in, one integer result out: eight from the
// registers AArch64 passes them in, and four more read from the guest stack,
// where that convention puts the rest.
//
// Eight was not enough, and the way it failed is worth keeping. glTexImage2D
// takes nine -- the ninth being the pixel data -- so the texture was uploaded
// from whatever the driver found in that argument slot. Nothing reported a
// missing argument; the call simply read an address nobody had passed.
//
// Handing a function more arguments than it declares is harmless here: the
// caller sets them up and the callee ignores them. So one thunk serves every
// arity up to twelve rather than needing one per signature.
//
// It still does NOT carry floating-point arguments, which live in v0-v7 and
// would need per-signature thunks to place correctly. Generate those from the
// import list when a title actually needs one.
typedef uint64_t (*ArcNative12)(uint64_t, uint64_t, uint64_t, uint64_t,
                                uint64_t, uint64_t, uint64_t, uint64_t,
                                uint64_t, uint64_t, uint64_t, uint64_t);

#define ARC_TRACE 64
static ARC_THREAD_LOCAL const char* t_trace[ARC_TRACE];
static ARC_THREAD_LOCAL size_t t_trace_next;
static ARC_THREAD_LOCAL size_t t_trace_seen;

void arc_trace_note(const char* what) {
  t_trace[t_trace_next] = what;
  t_trace_next = (t_trace_next + 1) % ARC_TRACE;
  ++t_trace_seen;
}

size_t arc_trace_count(void) {
  return t_trace_seen < ARC_TRACE ? t_trace_seen : ARC_TRACE;
}

const char* arc_trace_at(size_t back) {
  if (back >= arc_trace_count()) return 0;
  size_t i = (t_trace_next + ARC_TRACE - 1 - back) % ARC_TRACE;
  return t_trace[i];
}

void arc_trace_clear(void) {
  t_trace_next = 0;
  t_trace_seen = 0;
}

// Global rather than per-thread. A per-thread ring can only be read from the
// thread that filled it, which forces the reporting to happen inside the guest
// call itself -- exactly where it is least safe to do anything. Interleaving
// between threads costs some precision in the trail; being able to read it
// after the fact is worth more.
#if !defined(ARC_FRAME_RING)
#define ARC_FRAME_RING 256
#endif
uint64_t arc_frame_ring[ARC_FRAME_RING];
size_t arc_frame_total;
volatile int arc_frame_slow = 1;
#define t_frames arc_frame_ring
#define t_frame_seen arc_frame_total

/* Which thread a trace line came from. Both traces below are written by
   every guest thread at once, and interleaved they answer nothing: the
   question is always what one thread did in order, and a title does its
   networking on a worker while the renderer fills the log. A small number
   rather than the OS id because it has to be readable in a grep. */
static ARC_THREAD_LOCAL unsigned t_trace_id;
static unsigned g_trace_ids;

unsigned arc_trace_thread(void) {
  if (!t_trace_id) t_trace_id = ++g_trace_ids;
  return t_trace_id;
}

/* ARC_TRACE_GUEST prints every guest function entered, which for a title
   that has booted is millions of lines a second -- a firehose that costs far
   more than the thing it is watching, and buries the one call the question is
   about. ARC_TRACE_FN names that call instead: a comma-separated list of
   packed values in hex, and only those are printed. Same trace, with a
   filter, so a question about one function costs one function's worth of
   output. */
static int arc_traced_fn(uint64_t packed) {
  static const char* list;
  static int looked;
  const char* p;
  /* Parsed once into a small table (local, 2026-11-30). Re-parsing the text on every guest function entry made
     a traced town load run at 0.2 frames a second. */
  static unsigned long long table[64];
  static int count;
  int i;
  if (!looked) {
    list = getenv("ARC_TRACE_FN");
    if (list) {
      for (p = list; *p && count < 64;) {
        char* end;
        unsigned long long v = strtoull(p, &end, 16);
        if (end != p) table[count++] = v;
        p = (end != p) ? end : p + 1;
        while (*p && *p != ',') ++p;
        while (*p == ',') ++p;
      }
    }
    looked = 1;
  }
  if (!list) return 1;
  for (i = 0; i < count; ++i)
    if (table[i] == packed) return 1;
  return 0;
}

/* Local, 2026-11-30: the host can turn a full trace on for a window of its own
   choosing (one entry-point call), which ARC_TRACE_GUEST cannot do without
   tracing the whole boot. Read without a lock: a line or two either side of
   the window is fine. */
static volatile int g_trace_force;
void arc_trace_force(int on) {
  g_trace_force = on;
  arc_frame_slow = 1;  /* the next call looks again */
}

#if defined(ARC_FRAMES)
void arc_frame_note_slow(uint64_t packed) {
  /* The ring holds the last frames, which says where a fault happened and
     nothing about how a call that returned cleanly spent its time. A whole
     trace answers the other question: which branch a state machine took.
     Only runs while arc_frame_slow is set (arm64_context.h). */
  static int slow = -1;
  static int trace;
  if (slow < 0) {
    trace = getenv("ARC_TRACE_GUEST") != NULL || getenv("ARC_TRACE_FN") != NULL;
    slow = trace || getenv("ARC_FN_CENSUS") != NULL ||
           getenv("ARC_FN_CENSUS_FROM") != NULL;
  }
  if (!slow && !g_trace_force) {
    arc_frame_slow = 0;
    if (g_trace_force) arc_frame_slow = 1;  /* switched on in between */
    return;
  }
  /* errno is saved across this: the trace fires on every guest function
     entry, including the one between a call that set errno and the guest
     reading it, and fprintf may set errno itself. Without this a traced
     run is not a run of the same program -- which is the one thing a
     diagnostic must never be. */
  if (g_trace_force || (trace && arc_traced_fn(packed))) {
    const int saved = errno;
    fprintf(stderr, "[fn] t%u %llx\n", arc_trace_thread(),
            (unsigned long long)packed);
    errno = saved;
  }
  arc_census_note(packed);
}
#endif

/* How often each guest function runs.
 *
 * The ring says which functions ran most recently; it cannot say which ran
 * ten thousand times. That is the question when a layer draws far more
 * sprites than it should: the loop responsible is whichever function runs
 * once per sprite, and nothing else in this kit counts. ARC_FN_CENSUS turns
 * it on; arc_census_report prints the busiest and starts again.
 *
 * ponytail: a fixed open-addressed table with no growth and no eviction --
 * it counts a few thousand distinct functions and stops learning new ones
 * after that, which is enough to find a hot loop. Make it grow if a run ever
 * needs more than the report says it saw. */
#define ARC_CENSUS_SLOTS 8192
static uint64_t g_census_key[ARC_CENSUS_SLOTS];
static uint64_t g_census_hits[ARC_CENSUS_SLOTS];
static int g_census_on = -1;
static uint64_t g_census_lost;

/* Where to start counting from.
 *
 * A frame number is the wrong handle on work that happens once. The town's
 * sprites are built during loading, and a tally that starts when the process
 * does buries twenty thousand one-time calls under a million steady-state
 * ones. ARC_FN_CENSUS_FROM=<image offset> clears the tally the first time
 * that guest function runs, so the next report covers the build and not the
 * history before it. */
static uint64_t g_census_from;
static int g_census_started;
static int g_census_pending;

/* True once the marker has run and the tally has not been reported yet, so
   the caller can report at the first frame boundary after it -- which is the
   work the marker introduces, and nothing after. */
int arc_census_pending(void) { return g_census_pending; }

void arc_census_clear(void) {
  size_t i;
  for (i = 0; i < ARC_CENSUS_SLOTS; ++i) {
    g_census_key[i] = 0;
    g_census_hits[i] = 0;
  }
  g_census_lost = 0;
}

void arc_census_note(uint64_t packed) {
  size_t i;
  if (g_census_on < 0) {
    const char* from = getenv("ARC_FN_CENSUS_FROM");
    g_census_on = getenv("ARC_FN_CENSUS") != NULL || from != NULL;
    if (from) g_census_from = strtoull(from, NULL, 16);
  }
  if (!g_census_on) return;
  if (g_census_from && !g_census_started && packed == g_census_from) {
    g_census_started = 1;
    g_census_pending = 1;
    arc_census_clear();
    fprintf(stderr, "[fncensus] counting from %#llx\n",
            (unsigned long long)packed);
  }
  i = (size_t)((packed * 0x9E3779B97F4A7C15ull) >> 51) % ARC_CENSUS_SLOTS;
  for (;;) {
    if (g_census_key[i] == packed) { ++g_census_hits[i]; return; }
    if (g_census_key[i] == 0) {
      g_census_key[i] = packed;
      g_census_hits[i] = 1;
      return;
    }
    i = (i + 1) % ARC_CENSUS_SLOTS;
    if (g_census_key[i] == 0 && g_census_key[(i + 1) % ARC_CENSUS_SLOTS] == 0) {
      /* Wrapped far enough to call it full. */
      ++g_census_lost;
      return;
    }
  }
}

void arc_census_report(int top) {
  size_t i, k;
  if (g_census_on <= 0) return;
  g_census_pending = 0;
  fprintf(stderr, "[fncensus] busiest guest functions this frame:\n");
  for (k = 0; k < (size_t)top; ++k) {
    size_t best = ARC_CENSUS_SLOTS;
    uint64_t most = 0;
    for (i = 0; i < ARC_CENSUS_SLOTS; ++i)
      if (g_census_hits[i] > most) { most = g_census_hits[i]; best = i; }
    if (best == ARC_CENSUS_SLOTS) break;
    fprintf(stderr, "[fncensus]   %#llx  %llu\n",
            (unsigned long long)g_census_key[best],
            (unsigned long long)g_census_hits[best]);
    g_census_hits[best] = 0;
  }
  arc_census_clear();
}

size_t arc_frame_count(void) {
  return t_frame_seen < ARC_FRAME_RING ? t_frame_seen : ARC_FRAME_RING;
}

/* The ring saturates, so its count stops telling a busy frame from an idle
   one once it fills. This is how many calls actually happened. */
size_t arc_frame_seen(void) { return t_frame_seen; }

uint64_t arc_frame_at(size_t back) {
  if (back >= arc_frame_count()) return 0;
  return t_frames[(t_frame_seen % ARC_FRAME_RING + ARC_FRAME_RING - 1 - back) % ARC_FRAME_RING];
}

void arc_frame_clear(void) {
  t_frame_seen = 0;
}

static ArcDispatchFn g_dispatch;

void arc_set_dispatch(ArcDispatchFn fn) { g_dispatch = fn; }

static ArcFindFn g_find;
void arc_set_finder(ArcFindFn fn) { g_find = fn; }

static ArcExplainFn g_explain;

void arc_set_explain(ArcExplainFn fn) { g_explain = fn; }

/* One guest function, watched: its arguments going in and its result coming
   out, with the memory each pointer argument names.
 *
 * A statically linked library still reaches its own exported functions through
 * the PLT, and a lifted PLT stub is an indirect branch -- so every such call
 * arrives here, with the context in hand. That makes this the one place a
 * specific guest function can be observed without regenerating the program:
 * ARC_WATCH names it by address, and the dump is what a printf inside it would
 * have printed if the source were ours to edit. Answering "is this routine
 * computing the right thing" is otherwise a rebuild of 430 MB of C away.
 */
/* Named by image offset rather than by mapped address: the address moves
   every run, and the offset is what a disassembler and every other trace in
   this kit already speak. */
static uint64_t g_watch_base;

void arc_set_image_base(uint64_t base) { g_watch_base = base; }

static int arc_watched(uint64_t target) {
  static const char* list;
  static int looked;
  const char* p;
  if (!looked) {
    looked = 1;
    list = getenv("ARC_WATCH");
  }
  if (!list || target < g_watch_base) return 0;
  target -= g_watch_base;
  for (p = list; *p;) {
    char* end;
    unsigned long long v = strtoull(p, &end, 16);
    if (end != p && v == target) return 1;
    p = (end != p) ? end : p + 1;
    while (*p && *p != ',') ++p;
    while (*p == ',') ++p;
  }
  return 0;
}

static void arc_watch_bytes(const char* label, uint64_t p, int n) {
  int i;
#if defined(_WIN32)
  MEMORY_BASIC_INFORMATION mbi;
  if (!p || !VirtualQuery((void*)(uintptr_t)p, &mbi, sizeof mbi)) return;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return;
  if (p + (uint64_t)n >
      (uint64_t)(uintptr_t)mbi.BaseAddress + (uint64_t)mbi.RegionSize)
    return;
#else
  if (!p) return;
#endif
  fprintf(stderr, "  %s %#llx:", label, (unsigned long long)p);
  for (i = 0; i < n; ++i)
    fprintf(stderr, " %02x", ((const unsigned char*)(uintptr_t)p)[i]);
  fprintf(stderr, "  |");
  for (i = 0; i < n; ++i) {
    unsigned char b = ((const unsigned char*)(uintptr_t)p)[i];
    fputc(b >= 0x20 && b < 0x7f ? b : '.', stderr);
  }
  fprintf(stderr, "|\n");
}

/* x8 is dumped on the way out as well as in, from the value it had on entry.
   A C++ function returning anything larger than two words returns it through
   a buffer the caller passes in x8, so for a great deal of real code the
   result is not in x0 at all -- and x8 itself is caller-saved, so reading it
   afterwards reads whatever the callee left there. */
void arc_guest_backtrace(const Arm64Ctx* c);

static void arc_watch_report(const char* when, const Arm64Ctx* c,
                             uint64_t target, uint64_t sret) {
  int i;
  fprintf(stderr, "[watch] %s %#llx t%u  ", when, (unsigned long long)target,
          arc_trace_thread());
  for (i = 0; i < 6; ++i)
    fprintf(stderr, "x%d=%llx ", i, (unsigned long long)c->x[i]);
  fprintf(stderr, "x8=%llx\n", (unsigned long long)sret);
  for (i = 0; i < 4; ++i) arc_watch_bytes("arg", c->x[i], 64);
  arc_watch_bytes("x8 ", sret, 32);
  /* Who called it (local, 2026-11-30): x30 on the way in is the caller's
     return address, and the x29 frame records give the callers above it --
     the question a destructor watch exists to answer. Image offsets. */
  if (when[0] == 'c') arc_guest_backtrace(c);
}

void arc_guest_backtrace(const Arm64Ctx* c) {
  int i;
  {
    uint64_t fp = c->x[29];
    fprintf(stderr, "  from %#llx",
            (unsigned long long)(c->x[30] - g_watch_base));
    for (i = 0; i < 12 && fp; ++i) {
#if defined(_WIN32)
      MEMORY_BASIC_INFORMATION mbi;
      if (!VirtualQuery((void*)(uintptr_t)fp, &mbi, sizeof mbi) ||
          mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD))
        break;
#endif
      {
        const uint64_t* rec = (const uint64_t*)(uintptr_t)fp;
        const uint64_t lr = rec[1];
        if (lr < g_watch_base) break;
        fprintf(stderr, " < %#llx", (unsigned long long)(lr - g_watch_base));
        if (rec[0] <= fp) break;
        fp = rec[0];
      }
    }
    fprintf(stderr, "\n");
  }
}

/* Overrides (local, 2026-11-30): a host function that replaces a guest function whenever it is reached through
 * an indirect branch -- a virtual call, a function pointer. It can change the arguments in c and call the
 * original with arc_call_original. Direct calls between lifted functions are plain C calls and never come
 * here, so only functions the game calls through pointers can be overridden this way (re.py callers shows
 * whether a function has direct callers). A handful at most: the table is searched linearly, and only when
 * it is not empty. */
typedef void (*ArcOverrideFn)(Arm64Ctx* c, uint64_t target);
/* 96 until 2026-12-07: the store source took the count past it, the entries after it were dropped (the title
 * screen then stayed up, its own hooks among them) and only one line on stderr said so. Now 240 (the hash holds a
 * 1-based index in a byte), and arc_overrides_dropped() lets the start-up check stop on a full table. */
#define ARC_MAX_OVERRIDES 240
static uint64_t g_ovr_addr[ARC_MAX_OVERRIDES];
static ArcOverrideFn g_ovr_fn[ARC_MAX_OVERRIDES];
static volatile int g_ovr_n;
static int g_ovr_dropped;
int arc_overrides_dropped(void) { return g_ovr_dropped; }
/* Local, 2026-12-05: one bit per possible override address (65,536 bits on the address's bits 2 to 17). The
 * list had grown to several dozen entries and every indirect call compared its target with each of them:
 * 19 to 35 percent of a town load's long frames (docs\LOAD-ANALYSIS-2026-12-05.md). A call whose bit is clear
 * has no override and skips the list; a set bit only means the list is worth searching. Bits are set before
 * the entry counts, and never cleared. */
static volatile uint8_t g_ovr_filter[8192];
#define ARC_OVR_BIT(address) (g_ovr_filter[((address) >> 5) & 8191] & (1u << (((address) >> 2) & 7)))
/* Local, 2026-12-06: and a hash of the list (1-based indexes, open addressing), so a call to an overridden
 * function finds its entry in one probe instead of comparing with each entry in turn. With over fifty overrides
 * a function hooked for speed (called millions of times in a load) paid for the scan on every call. */
#define ARC_OVR_SLOTS 1024
static volatile uint8_t g_ovr_slot[ARC_OVR_SLOTS];
#define ARC_OVR_HASH(address) ((size_t)(((address) >> 2) ^ ((address) >> 11)) & (ARC_OVR_SLOTS - 1))

/* Counts the overrides registered: part of the key in arc_dispatch's table, so an answer kept before a new override
 * is not used after it. */
static volatile uint64_t g_ovr_epoch;

void arc_register_override(uint64_t address, ArcOverrideFn fn) {
  int i;
  size_t h;
  for (i = 0; i < g_ovr_n; ++i)
    if (g_ovr_addr[i] == address) { g_ovr_fn[i] = fn; return; }
  if (g_ovr_n >= ARC_MAX_OVERRIDES) { ++g_ovr_dropped; arc_full("override", "?"); return; }
  g_ovr_addr[g_ovr_n] = address;
  g_ovr_fn[g_ovr_n] = fn;
  for (h = ARC_OVR_HASH(address); g_ovr_slot[h]; h = (h + 1) & (ARC_OVR_SLOTS - 1)) {}
  g_ovr_slot[h] = (uint8_t)(g_ovr_n + 1);
  g_ovr_n = g_ovr_n + 1;
  g_ovr_filter[(address >> 5) & 8191] |= (uint8_t)(1u << ((address >> 2) & 7));
  ++g_ovr_epoch;
}

void arc_call_original(Arm64Ctx* c, uint64_t target) {
  if (g_dispatch)
    g_dispatch(c, target);
  else
    arc_dispatch_miss(c, target);
}

/* Local, 2026-12-16: a call through a pointer, the common case in one step. A virtual call used to ask whether the
 * target is watched, whether it has an override, and then go through g_dispatch to a second per-thread table in the
 * lifted program: 15 percent of a large town's frame. Now a per-thread table here holds lifted functions known to
 * have neither, and everything else goes the long way below. The key is the target's complement (so an empty slot
 * matches no address, 0 included) mixed with the override count. */
#define ARC_FAST_CALLS 8192
typedef struct { uint64_t key; Arc64Fn fn; } ArcFastCall;
static ARC_THREAD_LOCAL ArcFastCall t_fast_call[ARC_FAST_CALLS];
static int arc_fast_calls_on(void) {
  static int on = -1;
  if (on < 0) {
    const char* v = getenv("ARC_FAST_CALLS");
    on = !(v && *v == '0') && !getenv("ARC_WATCH");
  }
  return on;
}
static void arc_dispatch_long(Arm64Ctx* c, uint64_t target);
/* An import (strlen, free, a GL call) takes the same one step (2026-12-16): its slot holds arc_dispatch_miss. Every
 * import call used to miss this table and go through five lookups first. The slot's function is called with the target
 * as a second argument, which a lifted function does not look at. ARC_FAST_IMPORT_SLOT=0: as before. */
typedef void (*ArcSlotFn)(Arm64Ctx*, uint64_t);
static int arc_is_import(uint64_t target);
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void arc_dispatch_first(Arm64Ctx* c, uint64_t target, ArcFastCall* slot, uint64_t key) {
  if (g_find && arc_fast_calls_on()) {
    int overridden = 0;
    if (ARC_OVR_BIT(target)) {
      size_t h;
      uint8_t s;
      for (h = ARC_OVR_HASH(target); (s = g_ovr_slot[h]) != 0; h = (h + 1) & (ARC_OVR_SLOTS - 1))
        if (g_ovr_addr[s - 1] == target) { overridden = 1; break; }
    }
    if (!overridden) {
      const Arc64Fn fn = g_find(target);
      if (fn) {
        slot->fn = fn;
        slot->key = key;
        fn(c);
        return;
      }
      if (arc_is_import(target)) {
        slot->fn = (Arc64Fn)(uintptr_t)&arc_dispatch_miss;
        slot->key = key;
        arc_dispatch_miss(c, target);
        return;
      }
    }
  }
  arc_dispatch_long(c, target);
}

void arc_dispatch(Arm64Ctx* c, uint64_t target) {
  ArcFastCall* const slot = &t_fast_call[(target >> 2) & (ARC_FAST_CALLS - 1)];
  const uint64_t key = ~target ^ (g_ovr_epoch << 48);
  if (slot->key == key) {
    ((ArcSlotFn)(uintptr_t)slot->fn)(c, target);
    return;
  }
  arc_dispatch_first(c, target, slot, key);
}

static void arc_dispatch_long(Arm64Ctx* c, uint64_t target) {
  const int watch = arc_watched(target);
  const uint64_t sret = c->x[8];
  if (watch) arc_watch_report("call", c, target, sret);
  if (ARC_OVR_BIT(target)) {
    size_t h;
    uint8_t s;
    for (h = ARC_OVR_HASH(target); (s = g_ovr_slot[h]) != 0; h = (h + 1) & (ARC_OVR_SLOTS - 1))
      if (g_ovr_addr[s - 1] == target) {
        g_ovr_fn[s - 1](c, target);
        if (watch) arc_watch_report("back", c, target, sret);
        return;
      }
  }
  if (g_dispatch)
    g_dispatch(c, target);
  else
    arc_dispatch_miss(c, target);
  if (watch) arc_watch_report("back", c, target, sret);
}

// Big enough for an unwinder or a C++ initialiser, which is what these
// callbacks usually are, and small enough to allocate per call.
#define ARC_CALLBACK_STACK (4u << 20)
#define ARC_CALLBACK_HEADROOM 4096

// One stack per thread, kept and reused, because a comparator is called once
// per comparison and allocating megabytes each time would cost more than the
// sort. The busy flag is what keeps that safe: a callback is entitled to end
// up here again -- an unwinder's visitor can throw, an initialiser can sort --
// and the nested call takes a stack of its own rather than writing over the
// frames of the call it is nested inside.
static ARC_THREAD_LOCAL void* t_callback_stack;
static ARC_THREAD_LOCAL int t_callback_busy;

uint64_t arc_call_guest(uint64_t fn, const uint64_t* args, int n) {
  Arm64Ctx ctx;
  int i, reused = 0;
  void* stack;
  uint64_t result;

  if (!t_callback_busy) {
    if (!t_callback_stack) t_callback_stack = malloc(ARC_CALLBACK_STACK);
    stack = t_callback_stack;
    reused = 1;
  } else {
    stack = malloc(ARC_CALLBACK_STACK);
  }
  if (!stack) return 0;
  if (reused) t_callback_busy = 1;

  memset(&ctx, 0, sizeof(ctx));
  ctx.sp = (((uint64_t)(uintptr_t)stack + ARC_CALLBACK_STACK -
             ARC_CALLBACK_HEADROOM)) & ~(uint64_t)15;
  for (i = 0; i < n && i < 8; ++i) ctx.x[i] = args[i];
  arc_dispatch(&ctx, fn);
  result = ctx.x[0];

  if (reused)
    t_callback_busy = 0;
  else
    free(stack);
  return result;
}

const char* arc_native_near(uint64_t address, uint64_t* delta) {
  const char* best = NULL;
  uint64_t at = 0;
  size_t i;
  for (i = 0; i < g_native_count; ++i)
    if (g_natives[i].address <= address && g_natives[i].address >= at) {
      at = g_natives[i].address;
      best = g_natives[i].name;
    }
  for (i = 0; i < g_ctx_native_count; ++i)
    if (g_ctx_natives[i].address <= address && g_ctx_natives[i].address >= at) {
      at = g_ctx_natives[i].address;
      best = g_ctx_natives[i].name;
    }
  if (best && delta) *delta = address - at;
  return best;
}

/* What each guest thread is doing right now (local, 2026-11-30).
 *
 * A stall report used to say only that frames stopped. The question it has to
 * answer is which thread is stuck where: in guest code, or inside a host call
 * (a GL driver call, a lock, a sleep) -- and for how long. Every call out of
 * the guest marks its thread's record with the import's name and a tick, and
 * clears it on return; the record also keeps the thread's context, so a
 * report can walk that thread's guest frame chain. Two stores and a tick read
 * per call; GetTickCount64 reads shared memory, it is not a system call. */
#define ARC_MAX_THREADS 64
typedef struct {
  volatile uint32_t number;      /* the tN used by every trace */
  volatile uint32_t os_id;
  const char* volatile name;     /* import in progress, or NULL */
  volatile uint64_t since_ms;
  volatile uint64_t calls;
  Arm64Ctx* volatile ctx;
} ArcThreadNow;
static ArcThreadNow g_threads[ARC_MAX_THREADS];
static volatile long g_thread_slots;
static ARC_THREAD_LOCAL ArcThreadNow* t_now;

static uint64_t arc_now_ms(void) {
#if defined(_WIN32)
  return GetTickCount64();
#else
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
#endif
}

static ArcThreadNow* arc_thread_now(void) {
  if (!t_now) {
#if defined(_WIN32)
    const long slot = InterlockedIncrement(&g_thread_slots) - 1;
#else
    const long slot = __sync_fetch_and_add(&g_thread_slots, 1);
#endif
    static ArcThreadNow overflow;
    t_now = slot < ARC_MAX_THREADS ? &g_threads[slot] : &overflow;
    t_now->number = arc_trace_thread();
#if defined(_WIN32)
    t_now->os_id = GetCurrentThreadId();
#endif
  }
  return t_now;
}

/* Nesting-safe: an import can call back into the guest (a comparator, a
   thread start), which calls out again. The outer call's name comes back on
   return; its start time does not, which a report can live with. */
typedef struct { const char* name; Arm64Ctx* ctx; } ArcCallSaved;
static ArcCallSaved arc_call_begin(Arm64Ctx* c, const char* name) {
  ArcThreadNow* const t = arc_thread_now();
  ArcCallSaved saved = {t->name, t->ctx};
  t->ctx = c;
  t->since_ms = arc_now_ms();
  t->name = name;
  ++t->calls;
  return saved;
}

static void arc_call_end(ArcCallSaved saved) {
  t_now->ctx = saved.ctx ? saved.ctx : t_now->ctx;
  t_now->name = saved.name;
}

void arc_report_threads(FILE* out) {
  const uint64_t now = arc_now_ms();
  long n = g_thread_slots;
  long i;
  if (n > ARC_MAX_THREADS) n = ARC_MAX_THREADS;
  fprintf(out, "  guest threads (%ld that have called out):\n", n);
  for (i = 0; i < n; ++i) {
    const ArcThreadNow* t = &g_threads[i];
    const char* name = t->name;
    if (name)
      fprintf(out, "    t%-3u os %-6u in %-22s for %6.1f s  (%llu calls out)\n",
              t->number, t->os_id, name, (now - t->since_ms) / 1000.0,
              (unsigned long long)t->calls);
    else
      fprintf(out, "    t%-3u os %-6u in guest code, last call out %.1f s ago  (%llu calls out)\n",
              t->number, t->os_id, (now - t->since_ms) / 1000.0,
              (unsigned long long)t->calls);
  }
}

/* Milliseconds the thread has been in its current call out (or since its last one returned). */
uint64_t arc_thread_ms(size_t i) {
  return i < ARC_MAX_THREADS ? arc_now_ms() - g_threads[i].since_ms : 0;
}

size_t arc_thread_count(void) {
  return g_thread_slots < ARC_MAX_THREADS ? (size_t)g_thread_slots : ARC_MAX_THREADS;
}
Arm64Ctx* arc_thread_ctx(size_t i, unsigned* number, unsigned* os_id, const char** in_call) {
  if (i >= arc_thread_count()) return NULL;
  if (number) *number = g_threads[i].number;
  if (os_id) *os_id = g_threads[i].os_id;
  if (in_call) *in_call = g_threads[i].name;
  return g_threads[i].ctx;
}

/* Per-thread cache of resolved imports (local, 2026-12-06, load step 8): the target, then the plain-native index + 1
   (a context native is not cached; it takes the full path). With no call trace and no slow-call timing asked for, a
   pure call (g_native_pure) goes straight to the function. ARC_FAST_IMPORTS=0: the full path for every call. */
#define ARC_MISS_CACHE 1024
typedef struct {
  uint64_t target;
  int32_t native;       /* the pure plain-native's index + 1 */
  int32_t ctx, plain;   /* the context native's and the plain native's index, -1 for neither */
} ArcMissSlot;
static ARC_THREAD_LOCAL ArcMissSlot t_miss[ARC_MISS_CACHE];
typedef uint64_t (*ArcNative4)(uint64_t, uint64_t, uint64_t, uint64_t);

static int arc_fast_imports(void) {
  static int on = -1;
  if (on < 0) {
    const char* v = getenv("ARC_FAST_IMPORTS");
    on = !(v && *v == '0') && !getenv("ARC_TRACE_CALLS") && !getenv("ARC_SLOW_CALL_MS");
  }
  return on;
}

static int arc_is_import(uint64_t target) {
  static int on = -1;
  if (on < 0) {
    const char* v = getenv("ARC_FAST_IMPORT_SLOT");
    on = !(v && *v == '0');
  }
  return on && target && (arc_find_ctx(target) >= 0 || arc_find_native(target) >= 0);
}

void arc_dispatch_miss(Arm64Ctx* c, uint64_t target) {
  int is_ctx = -2, is_plain = -2;  /* not looked up yet */
  if (arc_fast_imports()) {
    ArcMissSlot* const s = &t_miss[(target >> 3) & (ARC_MISS_CACHE - 1)];
    if (s->target != target || !target) {
      const int k = arc_find_ctx(target);
      const int f = k >= 0 ? -1 : arc_find_native(target);
      s->target = target;
      s->native = f >= 0 && g_native_pure[f] ? f + 1 : 0;
      s->ctx = k;
      s->plain = f;
    }
    if (s->native) {
      const size_t i = (size_t)(s->native - 1);
      arc_trace_note(g_natives[i].name);
      c->x[0] = ((ArcNative4)(uintptr_t)target)(c->x[0], c->x[1], c->x[2], c->x[3]);
      return;
    }
    /* (neither: asked again below, in case it was registered since) */
    if (target && (s->ctx >= 0 || s->plain >= 0)) is_ctx = s->ctx, is_plain = s->plain;
  }
  // Context-taking natives first: they are a strict superset of what the
  // thunk can express, so a name registered both ways wants this one.
  {
    const int k = is_ctx != -2 ? is_ctx : arc_find_ctx(target);
    if (k >= 0) {
      arc_trace_note(g_ctx_natives[k].name);
      const ArcCallSaved saved = arc_call_begin(c, g_ctx_natives[k].name);
      g_ctx_natives[k].fn(c);
      arc_call_end(saved);
      return;
    }
  }
  {
    const int found = is_plain != -2 ? is_plain : arc_find_native(target);
    if (found < 0) goto nowhere;
    const size_t i = (size_t)found;
    arc_trace_note(g_natives[i].name);
    /* Optional argument trace. A name in the trail says the guest called
       memmove; the arguments say whether it asked for a sane length. Set
       ARC_TRACE_CALLS to a substring to see only the calls that matter. */
    {
      static const char* filter;
      static int checked;
      if (!checked) { filter = getenv("ARC_TRACE_CALLS"); checked = 1; }
      /* "*" matches everything: a shell cannot easily pass an empty value.
         Otherwise the filter is a comma-separated list of substrings, because
         a sequence is what answers most questions -- which call a socket got
         between connect and being closed is not visible one name at a time. */
      int matched = 0;
      if (filter && (!*filter || filter[0] == '*')) {
        matched = 1;
      } else if (filter) {
        const char* p = filter;
        while (*p && !matched) {
          const char* comma = strchr(p, ',');
          const size_t n = comma ? (size_t)(comma - p) : strlen(p);
          if (n) {
            char term[64];
            const size_t k = n < sizeof term - 1 ? n : sizeof term - 1;
            memcpy(term, p, k);
            term[k] = 0;
            if (strstr(g_natives[i].name, term)) matched = 1;
          }
          p = comma ? comma + 1 : p + n;
        }
      }
      if (matched)
        {
          const int saved_errno = errno;
          /* A pointer says nothing about which file was wanted. For the
             calls whose first argument is a path by contract, the name
             is the whole point of the trace. */
          static const char* const kPathFirst[] = {
              "fopen", "fopen64", "open", "open64", "stat", "stat64",
              "lstat", "access", "opendir", "unlink", "mkdir",
              /* Not a path, but the same argument: a name, and the whole
                 content of the event. Which host a title resolves is what
                 says where it thinks its server is. */
              "getaddrinfo", "gethostbyname", 0};
          int path_first = 0;
          for (const char* const* q = kPathFirst; *q; ++q)
            if (strcmp(g_natives[i].name, *q) == 0) { path_first = 1; break; }
          if (path_first && c->x[0])
            fprintf(stderr, "[call] t%u %-12s \"%.160s\"\n", arc_trace_thread(),
                    g_natives[i].name, (const char*)(uintptr_t)c->x[0]);
          else
            fprintf(stderr, "[call] t%u %-12s x0=%#llx x1=%#llx x2=%#llx\n",
                    arc_trace_thread(),
                    g_natives[i].name, (unsigned long long)c->x[0],
                    (unsigned long long)c->x[1],
                    (unsigned long long)c->x[2]);
          {
            /* ARC_TRACE_CALLS_BT (local, 2026-11-30): who in the guest made the call. */
            static int bt = -1;
            if (bt < 0) bt = getenv("ARC_TRACE_CALLS_BT") != NULL;
            if (bt) arc_guest_backtrace(c);
          }
          errno = saved_errno;
        }
    }
    ArcNative12 fn = (ArcNative12)(uintptr_t)target;
    /* Arguments past the eighth sit at the stack pointer, in order. A callee
       taking fewer simply never looks at them. */
    const uint64_t* rest = (const uint64_t*)(uintptr_t)c->sp;
    /* ARC_SLOW_CALL_MS=N (local, 2026-11-30): an import that blocks for N ms or more is logged with its name,
       duration, first arguments and the guest backtrace -- for finding what a load is waiting on. */
    static long slow_ms = -2;
    if (slow_ms == -2) {
      const char* s = getenv("ARC_SLOW_CALL_MS");
      slow_ms = s ? strtol(s, NULL, 10) : -1;
    }
#if defined(_WIN32)
    LARGE_INTEGER t0, t1, freq;
    if (slow_ms >= 0) QueryPerformanceCounter(&t0);
#endif
    const uint64_t a0 = c->x[0], a1 = c->x[1], a2 = c->x[2];
    const ArcCallSaved saved = arc_call_begin(c, g_natives[i].name);
    uint64_t r = fn(c->x[0], c->x[1], c->x[2], c->x[3],
                    c->x[4], c->x[5], c->x[6], c->x[7],
                    rest[0], rest[1], rest[2], rest[3]);
    arc_call_end(saved);
#if defined(_WIN32)
    if (slow_ms >= 0) {
      QueryPerformanceCounter(&t1);
      QueryPerformanceFrequency(&freq);
      const long ms = (long)((t1.QuadPart - t0.QuadPart) * 1000 / freq.QuadPart);
      if (ms >= slow_ms) {
        const int saved = errno;
        fprintf(stderr, "[slowcall] t%u %s took %ld ms (x0=%#llx x1=%#llx x2=%#llx) -> %#llx\n", arc_trace_thread(),
                g_natives[i].name, ms, (unsigned long long)a0, (unsigned long long)a1, (unsigned long long)a2,
                (unsigned long long)r);
        arc_guest_backtrace(c);
        errno = saved;
      }
    }
#endif
    c->x[0] = r;
    return;
  }
nowhere:
  {
    char msg[256];
    const char* what = g_explain ? g_explain(target) : NULL;
    snprintf(msg, sizeof(msg),
             "indirect branch to %#llx, neither lifted nor a known import%s%s",
             (unsigned long long)target, what ? " -- " : "",
             what ? what : "");
    arc_trap(c, msg);
  }
}

// The fallback for a host with no lifted program is above, in arc_dispatch
// itself: with nothing installed it goes straight to arc_dispatch_miss, which
// resolves the branch against the registered natives or traps loudly. That is
// the right behaviour for triage, loading, or bringing the shim up on an arm64
// machine, and it needs no compile-time flag to select it.

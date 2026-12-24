// arc_boot -- run a lifted program's static constructors, then an entry point.
//
// This is the first thing that executes real game code. The engine's 1,527
// static constructors run before anything else on Android, so they run first
// here too, and they are a good early test in their own right: they allocate,
// take locks, build tables and touch a large part of the shim without needing
// a window, a JNI environment or a server.
//
// Failures are recovered rather than fatal. A boot attempt that dies on the
// first bad constructor tells you one thing per run; one that keeps going
// tells you the shape of what is left.

#include <setjmp.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <unordered_map>
#include <functional>
#include <set>
#include <cmath>
#include <ctime>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#if defined(_WIN32)
#include <crtdbg.h>
#endif
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <tlhelp32.h>
#include <malloc.h>
#include <dbghelp.h>
#include <bcrypt.h>
#include <shlobj.h>
#endif

#include "arm64_context.h"
#include "elf_image.h"
#include "jni_env.h"
#include "lifted.h"
#include "settings_panel.h"
#include "gl_queue.h"
#include "shim.h"
#include "video.h"
#include "window.h"
#include "../mods/game_pc.h"
#include "../mods/mods.h"

namespace {

arc::ElfImage g_image;
std::vector<std::unique_ptr<arc::ElfImage>> g_deps;
// The subset of those the lifted program actually covers, which is the only
// subset whose symbols an import may be bound to.
std::vector<arc::ElfImage*> g_lifted_deps;

// Unresolved imports bind into a guard page, one slot each, so a fault inside
// it names the missing shim exactly. Turning an address back into a symbol is
// the difference between "231 constructors faulted" and "231 constructors
// called one function nobody wrote".
std::vector<std::pair<uint64_t, std::string>> g_unresolved;

// Every image we mapped, so a faulting address can be attributed to one of
// them rather than reported as a bare number.
struct Mapping {
  std::string name;
  uint64_t base;
  uint64_t span;
  const arc::ElfImage* image;
};
std::vector<Mapping> g_mappings;

// The generated program knows which images it covers, by name. Matching on the
// name rather than on load order means the host may map them in any sequence.
void AnnounceImage(const std::string& name, uint64_t base, uint64_t span,
                   const arc::ElfImage* image) {
  g_mappings.push_back({name, base, span, image});
  for (size_t i = 0; i < ARC_IMAGE_COUNT; ++i) {
    const char* known = arc_image_name(i);
    if (known && name == known) {
      arc_set_image(i, base, span);
      return;
    }
  }
}

std::string ExplainAddress(uint64_t addr) {
  for (const auto& u : g_unresolved)
    if (u.first == addr)
      return "unresolved import " + u.second;
  if (arc_jni_owns(addr)) return "past the end of a stand-in JNI handle";
  if (addr < 0x10000) return "near null";
  for (const Mapping& m : g_mappings) {
    if (addr >= m.base && addr < m.base + m.span) {
      char buf[160];
      snprintf(buf, sizeof(buf), "inside %s at +%#llx", m.name.c_str(),
               static_cast<unsigned long long>(addr - m.base));
      return buf;
    }
  }
  // Not in a guest image, so if it is executable it is ours. The dispatcher
  // knows every host function it was told about, and naming the one an address
  // sits inside is usually the whole answer.
  {
    uint64_t delta = 0;
    // Not `near`: MSVC still keeps that as a keyword from its segmented
    // memory days, and using it here is a syntax error with no hint as to why.
    if (const char* host_fn = arc_native_near(addr, &delta)) {
      if (delta < 0x1000) {
        char buf[192];
        snprintf(buf, sizeof(buf), "%#llx into the host's %s",
                 static_cast<unsigned long long>(delta), host_fn);
        return buf;
      }
    }
  }

  // Nothing we allocated deliberately. The operating system still knows what
  // is there, which distinguishes a wild pointer from a real region touched
  // the wrong way -- and that is the difference between hunting a lifter bug
  // and hunting a permissions bug.
#if defined(_WIN32)
  MEMORY_BASIC_INFORMATION mbi;
  if (VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) {
    const char* state = mbi.State == MEM_COMMIT   ? "committed"
                        : mbi.State == MEM_RESERVE ? "reserved, not committed"
                                                   : "unallocated";
    char buf[192];
    snprintf(buf, sizeof(buf),
             "%s, protection %#lx, region of %#llx bytes from %#llx", state,
             static_cast<unsigned long>(mbi.Protect),
             static_cast<unsigned long long>(mbi.RegionSize),
             static_cast<unsigned long long>(
                 reinterpret_cast<uintptr_t>(mbi.AllocationBase)));
    return buf;
  }
#endif
  return "not in any mapped image";
}

// Same answer, in the shape the runtime can take. A dispatch miss is reported
// from inside the library, which knows the branch went somewhere it does not
// recognise but not that the somewhere is an unresolved import.
const char* ExplainForRuntime(uint64_t addr) {
  static thread_local std::string text;
  text = ExplainAddress(addr);
  return text.empty() ? nullptr : text.c_str();
}

// Decode a packed frame back into the image it came from and the offset
// inside it, which is what a disassembler wants.
// A pointer chain, hex-dumped. "d58/358:32" reads the image at +0xd58, follows
// the 64-bit value there, adds 0x358, and prints 32 bytes -- which is how a
// field of an engine singleton is reached from the outside, with no debugger.
#if defined(_WIN32)
bool ReadableHere(const void* at, size_t n);
#endif

void ReportPeek(uint64_t image_base, const std::string& spec_in) {
  std::string spec = spec_in;
  const bool deref_each = !spec.empty() && spec.back() == '*';
  if (deref_each) spec.pop_back();
  const size_t colon = spec.find(':');
  const size_t len = colon == std::string::npos
                         ? 64
                         : strtoull(spec.c_str() + colon + 1, nullptr, 16);
  std::string chain = spec.substr(0, colon);
  uint64_t at = image_base;
  size_t pos = 0;
  bool first = true;
  while (pos <= chain.size()) {
    const size_t slash = chain.find('/', pos);
    const std::string step = chain.substr(pos, slash - pos);
    if (!first) {
      // Every hop reads a pointer the guest wrote, so a null or a wild value
      // is the answer rather than a reason to crash the host.
      uint64_t next = 0;
      memcpy(&next, reinterpret_cast<const void*>(at), sizeof next);
      if (!next) {
        printf("  peek %s: null at step %zu\n", spec.c_str(), pos);
        return;
      }
      at = next;
    }
    at += strtoull(step.c_str(), nullptr, 16);
    first = false;
    if (slash == std::string::npos) break;
    pos = slash + 1;
  }
  printf("  peek %s = %#llx\n", spec.c_str(),
         static_cast<unsigned long long>(at));
  const auto* p = reinterpret_cast<const unsigned char*>(at);
  // A trailing "*" says the range is an array of pointers, and prints what
  // each one points at rather than the pointer. That is the shape of a
  // std::vector of polymorphic objects, where the interesting word is each
  // element's vtable -- and picking the one element out of a thousand whose
  // vtable is not what its neighbours' are is otherwise a run per element.
  if (deref_each) {
    for (size_t i = 0; i + 8 <= len; i += 8) {
      uint64_t slot = 0;
      memcpy(&slot, p + i, sizeof slot);
      uint64_t word = 0;
      bool readable = false;
#if defined(_WIN32)
      readable = slot >= 0x10000 && ReadableHere(
                                        reinterpret_cast<const void*>(slot),
                                        sizeof word);
#else
      readable = slot >= 0x10000;
#endif
      if (readable) memcpy(&word, reinterpret_cast<const void*>(slot),
                           sizeof word);
      printf("    [%zu] %#llx -> %#llx\n", i / 8,
             static_cast<unsigned long long>(slot),
             static_cast<unsigned long long>(word));
    }
    return;
  }
  for (size_t i = 0; i < len; i += 16) {
    printf("    +%04zx ", i);
    for (size_t j = 0; j < 16 && i + j < len; ++j) printf("%02x ", p[i + j]);
    printf("\n");
  }
}

// The frame as the driver actually rasterised it, which is the only evidence
// that a port renders. Written as binary PPM: no encoder, no dependency, and
// every image tool reads it.
void SaveFrame(const char* path, int w, int h) {
  auto read = reinterpret_cast<void (*)(int, int, int, int, unsigned, unsigned,
                                        void*)>(arc::ShimResolveGL("glReadPixels"));
  if (!read) {
    fprintf(stderr, "no glReadPixels to capture with\n");
    return;
  }
  // With ARC_GL_TINT the guest clears to magenta; clearing to green from here
  // first separates "the guest's GL went nowhere" from "the readback did".
  if (getenv("ARC_GL_TINT")) {
    auto cc = reinterpret_cast<void (*)(float, float, float, float)>(
        arc::ShimResolveGL("glClearColor"));
    auto cl = reinterpret_cast<void (*)(unsigned)>(
        arc::ShimResolveGL("glClear"));
    if (cc && cl) {
      cc(0.0f, 0.6f, 0.2f, 1.0f);
      cl(0x4000 /* GL_COLOR_BUFFER_BIT */);
    }
  }
  std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
  // Rows packed with no padding: at the default alignment of 4 a width that is not a multiple of 4 (2126) pads
  // every row and the picture came out sheared and grey (run resize-twice, 2026-12-13). Put back afterwards.
  auto store = reinterpret_cast<void (*)(unsigned, int)>(arc::ShimResolveGL("glPixelStorei"));
  auto geti = reinterpret_cast<void (*)(unsigned, int*)>(arc::ShimResolveGL("glGetIntegerv"));
  int pack = 4;
  if (geti) geti(0x0D05 /* GL_PACK_ALIGNMENT */, &pack);
  if (store) store(0x0D05, 1);
  read(0, 0, w, h, 0x1907 /* GL_RGB */, 0x1401 /* GL_UNSIGNED_BYTE */,
       rgb.data());
  if (store) store(0x0D05, pack);
  FILE* f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "cannot write %s\n", path);
    return;
  }
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  // GL's origin is bottom-left and an image file's is top-left.
  for (int y = h - 1; y >= 0; --y)
    fwrite(rgb.data() + static_cast<size_t>(y) * w * 3, 1,
           static_cast<size_t>(w) * 3, f);
  fclose(f);
  printf("wrote %s (%dx%d)\n", path, w, h);
}

void ReportFrames() {
  const size_t n = arc_frame_count();
  if (!n) return;
  printf("  guest functions entered, most recent first:\n");
  // Sixteen is enough to see which call faulted and cheap enough to print
  // on every trap. The ring holds more, and a fault whose cause is a few
  // frames further back wants them: ARC_FRAME_TRAIL raises the cap.
  size_t cap = 16;
  if (const char* e = getenv("ARC_FRAME_TRAIL")) cap = strtoul(e, nullptr, 0);
  for (size_t i = 0; i < n && i < cap; ++i) {
    const uint64_t packed = arc_frame_at(i);
    const size_t image = static_cast<size_t>(packed >> 56);
    const uint64_t off = packed & 0x00FFFFFFFFFFFFFFull;
    const char* name = arc_image_name(image);
    // A shipped library keeps its .dynsym, so most of these have a name on
    // record -- which is the difference between a trail that has to be
    // disassembled line by line and one that can simply be read.
    std::string sym;
    uint64_t within = 0;
    for (const Mapping& m : g_mappings) {
      if (name && m.image && m.name == name) {
        sym = m.image->SymbolAt(m.base + off, &within);
        break;
      }
    }
    if (sym.empty()) {
      printf("    %-22s +%#llx\n", name ? name : "?",
             static_cast<unsigned long long>(off));
    } else {
      printf("    %-22s +%#llx  %s+%#llx\n", name ? name : "?",
             static_cast<unsigned long long>(off), sym.c_str(),
             static_cast<unsigned long long>(within));
    }
  }
}

// Whether eight bytes at this address can be read without faulting. The walk
// below follows a frame pointer the guest wrote, and faulting while reporting
// a fault loses the report that was the whole point.
bool GuestReadable(uint64_t at) {
#if defined(_WIN32)
  MEMORY_BASIC_INFORMATION mbi;
  if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi)) return false;
  if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return false;
  const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                         PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY;
  if (!(mbi.Protect & readable)) return false;
  return at + 8 <= reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize;
#else
  return at != 0;
#endif
}

// One guest code address, named the way the trail above names them.
void PrintGuestAddress(const char* lead, uint64_t addr) {
  for (const Mapping& m : g_mappings) {
    if (!m.image || addr < m.base || addr >= m.base + m.span) continue;
    uint64_t within = 0;
    const std::string sym = m.image->SymbolAt(addr, &within);
    printf("    %-4s %-22s +%#llx", lead, m.name.c_str(),
           static_cast<unsigned long long>(addr - m.base));
    if (!sym.empty())
      printf("  %s+%#llx", sym.c_str(),
             static_cast<unsigned long long>(within));
    printf("\n");
    return;
  }
  printf("    %-4s %#018llx\n", lead, static_cast<unsigned long long>(addr));
}

// The guest call stack, walked through the frame pointer.
//
// Lifted code keeps ARM64's frame chain: a non-leaf function opens with
// `stp x29, x30, [sp, #-N]!` and sets x29 to that pair, so x29 points at the
// caller's x29 followed by the return address. Following it gives who called
// whom, which the entry trail above cannot: that records entries in the order
// they happened and says nothing about which had already returned. A fault
// deep in a shared helper is a different bug depending on who reached it.
void ReportGuestStack(const Arm64Ctx* c) {
  printf("  guest call stack, innermost first:\n");
  if (c->x[30]) PrintGuestAddress("in", c->x[30]);
  uint64_t fp = c->x[29];
  for (int depth = 0; depth < 64; ++depth) {
    if (!fp || (fp & 15) || !GuestReadable(fp) || !GuestReadable(fp + 8)) break;
    uint64_t next = 0, ret = 0;
    memcpy(&next, reinterpret_cast<const void*>(fp), sizeof next);
    memcpy(&ret, reinterpret_cast<const void*>(fp + 8), sizeof ret);
    if (!ret) break;
    PrintGuestAddress("from", ret);
    // Stacks grow down, so a caller's frame is always at a higher address.
    // Anything else is a chain that has been overwritten, and following it
    // prints fiction.
    if (next <= fp) break;
    fp = next;
  }
}

// The guest register file at the moment of a fault.
//
// Lifted code keeps its registers in the context rather than in C locals, so
// unlike a host crash this state is simply there to be read. It is the
// difference between "faulted reading 0" and seeing which register held the
// null and what the ones around it were -- an object pointer that survived a
// null check, with a zero where its vtable should be, says something quite
// different from a null argument.
#if defined(_WIN32)
// One byte of each page is read under a fault guard, as the mods and the draw check do (2026-12-17). Asking Windows
// was 5 ms of every frame in some runs and 0.3 in others: note_menus below asks about every screen each frame, and the
// answer takes longer the larger the stretch of memory around the address is. ARC_READ_CHECK=query asks Windows.
bool ReadableHere(const void* at, size_t n) {
  static const bool ask = [] { const char* e = getenv("ARC_READ_CHECK"); return e && strcmp(e, "query") == 0; }();
  if (!ask) {
    const uint64_t first = reinterpret_cast<uint64_t>(at);
    return arc::TouchReadable(first, first + (n ? n - 1 : 0));
  }
  MEMORY_BASIC_INFORMATION info;
  if (!VirtualQuery(at, &info, sizeof info)) return false;
  if (info.State != MEM_COMMIT) return false;
  const DWORD ok = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                   PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                   PAGE_EXECUTE_WRITECOPY;
  if (!(info.Protect & ok) || (info.Protect & PAGE_GUARD)) return false;
  // And it has to be n bytes inside *this* region: the next one up may be
  // unmapped, and a dump is not worth a second fault.
  const auto start = reinterpret_cast<const char*>(info.BaseAddress);
  const auto here = reinterpret_cast<const char*>(at);
  return static_cast<size_t>(here - start) + n <= info.RegionSize;
}
#endif

// What the registers point at, for the ones that point at anything.
//
// A register dump names an address; the bytes there name the object. Engine
// objects carry their own identity -- a std::string with a pack's name, a
// four-byte tag, a vtable pointer that places the class -- and the field that
// actually held the bad value is usually a long way into the object, so this
// prints enough of it to reach one. Where a value here looks like a pointer to
// another object, ARC_DUMP_DEEP follows it one level: a field that is -1 says
// nothing on its own, and the object that owns it says everything.
void DumpBytes(const char* label, uint64_t at, size_t want) {
  char bytes[0x100];
  if (want > sizeof bytes) want = sizeof bytes;
#if defined(_WIN32)
  // Reading it is the whole risk, so ask first rather than fault inside the
  // fault report.
  while (want && !ReadableHere(reinterpret_cast<const void*>(at), want))
    want /= 2;
  if (!want) return;
#endif
  memcpy(bytes, reinterpret_cast<const void*>(at), want);
  for (size_t i = 0; i < want; i += 16) {
    printf("    %-8s +%03zx  ", i ? "" : label, i);
    for (size_t j = 0; j < 16; ++j)
      printf("%s", j < want - i ? "" : "   ");
    for (size_t j = 0; j < 16 && i + j < want; ++j)
      printf("%02x%s", static_cast<unsigned char>(bytes[i + j]),
             (j % 8) == 7 ? " " : "");
    printf(" |");
    for (size_t j = 0; j < 16 && i + j < want; ++j)
      putchar(bytes[i + j] >= 32 && bytes[i + j] < 127 ? bytes[i + j] : '.');
    printf("|\n");
  }
}

void ReportPointedAt(const Arm64Ctx* c) {
  // Deliberately narrow: the callee-saved registers plus the first two
  // arguments are where a `this` lives, and dumping all thirty-one buries it.
  static const int kInteresting[] = {0, 1, 19, 20, 21, 22};
  // How much of each object, and whether to follow the pointers inside it.
  // Default is small because most faults are answered by the first line.
  static const char* deep = getenv("ARC_DUMP_DEEP");
  const size_t span = deep ? strtoull(deep, nullptr, 0) : 32;
  bool any = false;
  for (int which : kInteresting) {
    const uint64_t at = c->x[which];
    if (at < 0x10000) continue;
    if (!any) {
      printf("  what they point at:\n");
      any = true;
    }
    char label[8];
    snprintf(label, sizeof label, "x%d", which);
    DumpBytes(label, at, span ? span : 32);
    // One level down, at an offset the reader names. A field holding -1 says
    // nothing about which object owns it; the object at the pointer beside it
    // usually says everything, and its name is often literally in there.
    static const char* follow = getenv("ARC_DUMP_FOLLOW");
    if (!follow) continue;
    for (const char* p = follow; *p;) {
      const uint64_t off = strtoull(p, nullptr, 16);
      const char* comma = strchr(p, ',');
      p = comma ? comma + 1 : p + strlen(p);
      uint64_t inner = 0;
#if defined(_WIN32)
      if (!ReadableHere(reinterpret_cast<const void*>(at + off), sizeof inner))
        continue;
#endif
      memcpy(&inner, reinterpret_cast<const void*>(at + off), sizeof inner);
      if (inner < 0x10000) continue;
      char deeper[24];
      snprintf(deeper, sizeof deeper, "x%d+%llx", which,
               static_cast<unsigned long long>(off));
      DumpBytes(deeper, inner, span ? span : 32);
    }
  }
}

void ReportRegisters(const Arm64Ctx* c) {
  // Only a program lifted with --pc-notes keeps this, and it is the one thing
  // that turns "somewhere in this function" into an instruction.
  if (c->pc) {
    std::string sym;
    uint64_t within = 0;
    for (const Mapping& m : g_mappings) {
      if (m.image && c->pc >= m.base && c->pc < m.base + m.span) {
        sym = m.image->SymbolAt(c->pc, &within);
        printf("  faulted at %s +%#llx%s%s", m.name.c_str(),
               static_cast<unsigned long long>(c->pc - m.base),
               sym.empty() ? "" : "  ", sym.c_str());
        if (!sym.empty())
          printf("+%#llx", static_cast<unsigned long long>(within));
        printf("\n");
        break;
      }
    }
  }
  printf("  guest registers:\n");
  for (int i = 0; i < 31; i += 4) {
    printf("   ");
    for (int j = i; j < i + 4 && j < 31; ++j)
      printf("  x%-2d=%016llx", j, static_cast<unsigned long long>(c->x[j]));
    printf("\n");
  }
  printf("     sp =%016llx\n", static_cast<unsigned long long>(c->sp));
  ReportPointedAt(c);
  ReportGuestStack(c);
}

void ReportTrail() {
  const size_t n = arc_trace_count();
  if (!n) return;
  printf("  last calls out of the guest, most recent first:\n   ");
  for (size_t i = 0; i < n && i < 12; ++i) {
    const char* what = arc_trace_at(i);
    printf(" %s", what ? what : "?");
  }
  printf("\n");
}

// A frame that never ends looks exactly like a slow one from outside. On
// Windows it looks like a window that stopped responding, which is all the
// user is ever told: the loop is inside the guest and never comes back to
// pump messages. The guest is blocked somewhere specific, and being blocked
// is the one state where reading its stack from another thread is safe --
// nothing is moving. ARC_STALL_SECONDS, 30 by default, 0 to switch it off.
std::atomic<long> g_frames_done{0};

// Overrides of guest functions reached through pointers (arm64_runtime.c, local 2026-11-30).
extern "C" {
typedef void (*ArcOverrideFn)(Arm64Ctx* c, uint64_t target);
void arc_register_override(uint64_t address, ArcOverrideFn fn);
int arc_lifted_function(uint64_t target);  // generated\dispatch.c
void arc_call_original(Arm64Ctx* c, uint64_t target);
}

// The town clip after a resize (local, 2026-11-30; CODE-MAP "Window size"). Every render state copies the
// default viewport when it is created (0x14445a8: globals 0x1b00a08..0x1b00a14) and uses that copy as its clip
// every frame (0x1444dc0). The town's states are made at town entry, so after a resize they still clip roads,
// ground and characters to the old size, while buildings, drawn through a state that follows, are not clipped.
// The clip reaches the renderer through BGOGLES2Renderer's scissor method (0x1461558, a virtual: vtable slot
// 0x1a55b38, no direct callers), which treats (0, 0, current size) as the whole screen. So a request for
// (0, 0, any size the window has had before) is passed on as (0, 0, current size): what those states meant.
// Every other rectangle is passed unchanged. ARC_SCISSOR_FIX=0 turns it off.
std::vector<std::pair<int, int>> g_old_screen_sizes;  // sizes the surface had before the current one
std::atomic<int> g_screen_w{0}, g_screen_h{0};

void NoteScreenSize(int w, int h) {
  const int ow = g_screen_w.load(), oh = g_screen_h.load();
  if (ow > 0 && oh > 0 && !(ow == w && oh == h)) {
    bool known = false;
    for (const auto& s : g_old_screen_sizes) known |= s.first == ow && s.second == oh;
    if (!known) g_old_screen_sizes.push_back({ow, oh});
  }
  g_screen_w.store(w);
  g_screen_h.store(h);
}

// ARC_TRACE_METHODS=VTABLE[,FRAME] (tool, local 2026-11-30): every virtual method of the class with this vtable
// (object vtable address, image offset) gets a pass-through override that logs "[trace] method N +ADDR at frame
// F" for calls from frame FRAME on (default 0), up to 400 lines. Used to see which of a screen's methods the game
// runs for an action (a tab switch in the store). Only calls through the vtable are seen.
std::map<uint64_t, int> g_trace_method;  // target -> method index
long g_trace_from = 0;
// ARC_SAMPLE_MS=N (tool, local 2026-12-05): a time profile of the frame thread. Every N ms a second thread stops
// the frame thread, reads where it is and walks its call chain, and writes one line to ARC_SAMPLE_OUT (default
// arc_samples.txt): the frame number, then the chain's addresses inside arc_boot.exe as offsets, innermost first.
// Lifted functions are host functions, so tools\sample_profile.py names them with arc_boot.map. Unlike the
// function census this measures time, not entries.
#if defined(_WIN32)
std::atomic<long> g_sample_frame{0};
extern HANDLE g_guest_thread;  // the worker that runs the game's calls; the frame loop only waits for it
void SamplerOnFrame(long frame) {
  g_sample_frame.store(frame, std::memory_order_relaxed);
  static bool started = false;
  if (started || !g_guest_thread) return;
  started = true;
  const char* ms_text = getenv("ARC_SAMPLE_MS");
  if (!ms_text) return;
  const DWORD every = static_cast<DWORD>(std::max(1L, strtol(ms_text, nullptr, 10)));
  HANDLE thread = g_guest_thread;
  // ARC_SAMPLE_MAIN=1 (2026-12-17): the main thread instead, for time between frames that is outside the game's call.
  if (getenv("ARC_SAMPLE_MAIN"))
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
  const char* out_name = getenv("ARC_SAMPLE_OUT");
  FILE* out = fopen(out_name ? out_name : "arc_samples.txt", "w");
  if (!thread || !out) {
    fprintf(stderr, "[sample] could not start (thread %p, file %p)\n", thread, static_cast<void*>(out));
    return;
  }
  fprintf(stderr, "[sample] the frame thread is sampled every %lu ms into %s\n", every, out_name ? out_name : "arc_samples.txt");
  std::thread([thread, out, every] {
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    long written = 0;
    for (;;) {
      Sleep(every);
      if (SuspendThread(thread) == static_cast<DWORD>(-1)) break;
      CONTEXT ctx;
      ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
      uint64_t pcs[64];
      int n = 0;
      if (GetThreadContext(thread, &ctx)) {
        while (n < 64 && ctx.Rip) {
          pcs[n++] = ctx.Rip;
          DWORD64 base = 0;
          PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
          if (!fn) {
            // A leaf: the return address is on top of the stack.
            if (IsBadReadPtr(reinterpret_cast<void*>(ctx.Rsp), 8)) break;
            ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp);
            ctx.Rsp += 8;
            continue;
          }
          void* handler_data = nullptr;
          DWORD64 establisher = 0;
          RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler_data, &establisher, nullptr);
        }
      }
      ResumeThread(thread);
      fprintf(out, "%ld", g_sample_frame.load(std::memory_order_relaxed));
      for (int i = 0; i < n; ++i) {
        if (pcs[i] >= exe && pcs[i] < exe + 0x10000000)
          fprintf(out, " %llx", static_cast<unsigned long long>(pcs[i] - exe));
        else if (i == 0)
          fprintf(out, " x");  // outside arc_boot.exe (the system, the GL driver)
      }
      fputc('\n', out);
      if (++written % 500 == 0) fflush(out);
    }
  }).detach();
}
#else
void SamplerOnFrame(long) {}
#endif

// ARC_WHO_CALLS=ADDR (tool, local 2026-12-01): an override on that guest function prints the host call chain of its
// first 3 calls (lifted functions are host functions; tools\logsum.py LOG --stacks names them), then runs it.
void WhoCallsOverride(Arm64Ctx* c, uint64_t target) {
  static int shown = 0;
  if (shown < 3) {
    ++shown;
    fprintf(stderr, "[whocalls] +%#llx at frame %ld, x0 %#llx\n",
            static_cast<unsigned long long>(target - c->image_base), arc::ShimFrameNumber(),
            static_cast<unsigned long long>(c->x[0]));
#if defined(_WIN32)
    void* frames[48];
    const USHORT got = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    for (USHORT i = 0; i < got; ++i) {
      const uint64_t pc = reinterpret_cast<uint64_t>(frames[i]);
      if (pc >= exe && pc < exe + 0x10000000)
        fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
    }
#endif
  }
  arc_call_original(c, target);
}

void TraceOverride(Arm64Ctx* c, uint64_t target) {
  static int lines = 0;
  const long f = arc::ShimFrameNumber();
  static const char* skip = getenv("ARC_TRACE_SKIP");  // method indices not to log, e.g. 8,40,46
  auto it = g_trace_method.find(target);
  bool skipped = false;
  if (skip && it != g_trace_method.end())
    for (const char* p = skip; *p;) {
      char* end = nullptr;
      const long v = strtol(p, &end, 10);
      if (end == p) break;
      if (v == it->second) { skipped = true; break; }
      p = *end ? end + 1 : end;
    }
  if (!skipped && f >= g_trace_from && lines < 400) {
    ++lines;
    fprintf(stderr, "[trace] method %d +%#llx at frame %ld, this %#llx\n", it == g_trace_method.end() ? -1 : it->second,
            static_cast<unsigned long long>(target - c->image_base), f, static_cast<unsigned long long>(c->x[0]));
    // ARC_TRACE_STACK=N: the host call chain for method N (tools\logsum.py LOG --stacks names the guest frames).
    static const long stack_for = getenv("ARC_TRACE_STACK") ? strtol(getenv("ARC_TRACE_STACK"), nullptr, 10) : -1;
    static int stacks = 0;
    if (it != g_trace_method.end() && it->second == stack_for && stacks < 4) {
      ++stacks;
      void* frames[48];
      const USHORT got = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
      const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
      for (USHORT k = 0; k < got; ++k) {
        const uint64_t pc = reinterpret_cast<uint64_t>(frames[k]);
        if (pc >= exe && pc < exe + 0x10000000)
          fprintf(stderr, "      host arc_boot.exe         +%#llx\n", static_cast<unsigned long long>(pc - exe));
      }
    }
  }
  arc_call_original(c, target);
}

// Set when the player answers YES in the game's own Quit Game dialog; ends the frame loop the same way closing
// the window does (pause, wait for any save in flight).
std::atomic<bool> g_quit_requested{false};

// The Quit Game dialog's YES callback (0x9dc3fc; NO is 0x9dc39c; built by 0x9dc24c and stored in PopupManager
// +0xc0 / +0xc8, called through a pointer by PopupManager's press routine 0xbc3518 -- CODE-MAP "UI input").
// It records the answer with 0x9dc5d0(app, 1) for Android's Java side, which closes the app on a phone. Here the
// override runs it as usual and then asks the host to close.
void QuitYesOverride(Arm64Ctx* c, uint64_t target) {
  arc_call_original(c, target);
  fprintf(stderr, "[quit] YES in the Quit Game dialog (0x9dc3fc): leaving\n");
  g_quit_requested = true;
}

// The same question asked from an error screen of the front end (2026-12-05). Back there (0x9db1a0 ->
// 0x12313b0 -> 0x9d2e80, the front end's ErrorState_Error) builds a second Quit Game dialog whose YES callback
// is 0x9d2a1c and NO is 0x9d2bb0. 0x9d2a1c looks its state up again and then jumps straight to 0x9dc3fc, a
// branch inside the generated code that the override above never sees (tools\check_hooks.py flagged it), so
// the answer was recorded and the window stayed. PopupManager calls 0x9d2a1c through a pointer, like the other.
void QuitYesOnErrorOverride(Arm64Ctx* c, uint64_t target) {
  arc_call_original(c, target);
  fprintf(stderr, "[quit] YES in the Quit Game dialog of an error screen (0x9d2a1c): leaving\n");
  g_quit_requested = true;
}

// The game's own HTTPS traffic, summarised (local, 2026-12-01; ARC_TLS_TRACE=1). The town download and the other
// Mayhem requests go through the game's lifted curl and OpenSSL, which Nimble's log never shows; the socket trace
// only sees ciphertext. SSL_write (0x151c20c) and SSL_read (0x151bc94) are reached through pointers, so overrides
// see every call. Printed: the request or status line (long id-like path segments shortened), each header's name,
// and its value only for harmless headers; for a response that is not 2xx, the start of a text body.
std::string RedactLongRuns(const std::string& s) {
  std::string out;
  size_t run = 0;
  for (size_t i = 0; i <= s.size(); ++i) {
    const char ch = i < s.size() ? s[i] : '\0';
    const bool idlike = isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == '%';
    if (idlike) { ++run; continue; }
    if (run) {
      const std::string w = s.substr(i - run, run);
      out += run > 20 ? "<" + std::to_string(run) + " chars>" : w;
      run = 0;
    }
    if (i < s.size()) out += ch;
  }
  return out;
}

// A short fingerprint of a secret, so two occurrences can be compared without printing it.
std::string Fingerprint(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char ch : s) { h ^= ch; h *= 16777619u; }
  char buf[16];
  snprintf(buf, sizeof buf, "#%08x", h);
  return buf;
}

// A small protobuf body, field by field: varints as numbers, length-delimited fields as their length and a
// fingerprint (or the text itself when it is short and printable). Stops at anything malformed.
std::string ProtobufSketch(const uint8_t* p, size_t n) {
  std::string out;
  size_t i = 0;
  auto varint = [&](uint64_t* v) {
    *v = 0;
    for (int shift = 0; i < n && shift < 64; shift += 7) {
      const uint8_t b = p[i++];
      *v |= static_cast<uint64_t>(b & 0x7f) << shift;
      if (!(b & 0x80)) return true;
    }
    return false;
  };
  while (i < n) {
    uint64_t key;
    if (!varint(&key)) { out += " (malformed)"; break; }
    const int field = static_cast<int>(key >> 3), type = static_cast<int>(key & 7);
    char head[24];
    snprintf(head, sizeof head, " f%d=", field);
    out += head;
    if (type == 0) {
      uint64_t v;
      if (!varint(&v)) { out += "(malformed)"; break; }
      out += std::to_string(v);
    } else if (type == 2) {
      uint64_t len;
      if (!varint(&len) || len > n - i) { out += "(malformed)"; break; }
      const std::string s(reinterpret_cast<const char*>(p + i), static_cast<size_t>(len));
      bool printable = true;
      for (unsigned char ch : s) if (ch < 32 || ch >= 127) printable = false;
      if (printable && len <= 12) out += "\"" + s + "\"";
      else out += "[" + std::to_string(len) + " bytes " + Fingerprint(s) + "]";
      i += static_cast<size_t>(len);
    } else if (type == 5 && i + 4 <= n) {
      out += "(32-bit)";
      i += 4;
    } else if (type == 1 && i + 8 <= n) {
      out += "(64-bit)";
      i += 8;
    } else {
      out += "(type " + std::to_string(type) + ", stop)";
      break;
    }
  }
  return out;
}

void TlsBody(const char* dir, const uint8_t* p, size_t n, bool xml) {
  if (!n || n > 1024) return;  // downloads (content packs) are not of interest
  if (xml || (p[0] == '<')) {
    std::string body(reinterpret_cast<const char*>(p), n < 400 ? n : 400);
    for (char& ch : body) if (!(ch >= 32 && ch < 127)) ch = '.';
    fprintf(stderr, "[tls] %s body (%zu bytes): %s\n", dir, n, RedactLongRuns(body).c_str());
  } else {
    fprintf(stderr, "[tls] %s body (%zu bytes):%s\n", dir, n, ProtobufSketch(p, n).c_str());
  }
}

void TlsSummary(const char* dir, const uint8_t* p, int64_t n) {
  static const char* const kMethods[] = {"GET ", "POST ", "PUT ", "DELETE ", "HEAD ", "HTTP/"};
  bool head = false;
  for (const char* m : kMethods)
    if (n >= static_cast<int64_t>(strlen(m)) && memcmp(p, m, strlen(m)) == 0) head = true;
  if (!head) {  // a body chunk on its own
    TlsBody(dir, p, static_cast<size_t>(n), false);
    return;
  }
  const std::string text(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
  const size_t end = text.find("\r\n\r\n");
  const std::string headers = text.substr(0, end == std::string::npos ? text.size() : end);
  static const char* const kShown[] = {"host", "content-type", "content-length", "content-encoding",
                                       "transfer-encoding", "connection", "server", "date", "accept",
                                       "user-agent", "location", "x-tsto-request-id", "retry-after",
                                       "mh_client_version", "client_version", "server_api_version",
                                       "mh_auth_method", "mh_client_datetime", "mh_client_flag", "platform",
                                       "os_version", "hw_model_id", "data_param_1"};
  std::string out = std::string("[tls] ") + dir + " ";
  size_t pos = 0;
  bool first = true;
  bool not_ok = false;
  bool xml = false;
  while (pos <= headers.size()) {
    size_t eol = headers.find("\r\n", pos);
    if (eol == std::string::npos) eol = headers.size();
    const std::string line = headers.substr(pos, eol - pos);
    if (first) {
      out += RedactLongRuns(line) + "\n";
      // Fingerprints of the path's long segments (ids, tokens), to match them against header values.
      std::string seg;
      for (size_t k = 0; k <= line.size(); ++k) {
        const char ch = k < line.size() ? line[k] : '/';
        if (ch == '/' || ch == ' ' || ch == '?' || ch == '&' || ch == '=') {
          if (seg.size() > 20) out += "        path part " + Fingerprint(seg) + " (" + std::to_string(seg.size()) + " chars)\n";
          seg.clear();
        } else {
          seg += ch;
        }
      }
      if (line.rfind("HTTP/", 0) == 0 && line.size() > 9 && line[9] != '2') not_ok = true;
      first = false;
    } else if (!line.empty()) {
      const size_t colon = line.find(':');
      std::string name = colon == std::string::npos ? line : line.substr(0, colon);
      std::string lower = name;
      for (char& ch : lower) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
      bool shown = false;
      for (const char* k : kShown) if (lower == k) shown = true;
      const std::string value = colon == std::string::npos ? "" : line.substr(colon + 1);
      std::string trimmed = value;
      while (!trimmed.empty() && trimmed[0] == ' ') trimmed.erase(0, 1);
      if (lower == "content-type" && trimmed.find("xml") != std::string::npos) xml = true;
      // Hidden values get a fingerprint, so equal values in different headers or requests can be matched.
      if (shown)
        out += "        " + name + ": " + trimmed + "\n";
      else
        out += "        " + name + ": " + Fingerprint(trimmed) + " (" + std::to_string(trimmed.size()) + " chars)\n";
    }
    pos = eol + 2;
  }
  fputs(out.c_str(), stderr);
  (void)not_ok;
  if (end != std::string::npos && end + 4 < text.size())
    TlsBody(dir, reinterpret_cast<const uint8_t*>(text.data()) + end + 4, text.size() - end - 4, xml);
}

void SslWriteOverride(Arm64Ctx* c, uint64_t target) {
  const uint64_t buf = c->x[1];
  const int64_t num = static_cast<int32_t>(c->x[2]);
  if (buf && num > 0 && ReadableHere(reinterpret_cast<const void*>(buf), static_cast<size_t>(num)))
    TlsSummary("send", reinterpret_cast<const uint8_t*>(buf), num);
  arc_call_original(c, target);
}

void SslReadOverride(Arm64Ctx* c, uint64_t target) {
  const uint64_t buf = c->x[1];
  arc_call_original(c, target);
  const int64_t rc = static_cast<int32_t>(c->x[0]);
  if (buf && rc > 0 && ReadableHere(reinterpret_cast<const void*>(buf), static_cast<size_t>(rc)))
    TlsSummary("recv", reinterpret_cast<const uint8_t*>(buf), rc);
}

// The script action traceframes=N: the frame at which the full guest trace goes off again, 0 when off.
static long trace_frames_until = 0;

// ARC_TRACE_OVR's logger (test tooling, 2026-12-02): arguments in, result out, at most 400 lines per run.
static const char* PrintableAt(uint64_t p) {
  if (!p || !ReadableHere(reinterpret_cast<const void*>(p), 2)) return nullptr;
  const char* s = reinterpret_cast<const char*>(p);
  int n = 0;
  while (n < 120 && ReadableHere(s + n, 1) && s[n] >= 0x20 && s[n] < 0x7f) ++n;
  return (n >= 2 && ReadableHere(s + n, 1) && s[n] == 0) ? s : nullptr;
}

void ArgTraceOverride(Arm64Ctx* c, uint64_t target) {
  static std::atomic<int> lines{0};
  const bool show = lines.fetch_add(1) < 400;
  const unsigned long long off = target - c->image_base;
  if (show)
    fprintf(stderr, "[trace] %#llx in x0 %#llx x1 %#llx x2 %#llx x3 %#llx x4 %#llx x5 %#llx x6 %#llx\n", off,
            (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
            (unsigned long long)c->x[3], (unsigned long long)c->x[4], (unsigned long long)c->x[5],
            (unsigned long long)c->x[6]);
  arc_call_original(c, target);
  if (show) {
    const char* s = PrintableAt(c->x[0]);
    fprintf(stderr, "[trace] %#llx out x0 %#llx%s%s\n", off, (unsigned long long)c->x[0], s ? " text " : "",
            s ? s : "");
  }
}

// pan=DXxDY test action (2026-12-02): a held WASD direction for hidden runs, until pan=0x0.
int g_script_pan_dx = 0, g_script_pan_dy = 0;
// hover=XxY test action (2026-12-16): where the mouse is, for hidden runs, until hover=-1x-1.
int g_script_hover_x = -1, g_script_hover_y = -1;

void ScissorOverride(Arm64Ctx* c, uint64_t target) {
  // this, x, y, w, h in x0..x4 (0x1461558: w compared with the renderer's +0x60, h with its +0x5c).
  const int x = static_cast<int>(c->x[1]), y = static_cast<int>(c->x[2]);
  const int w = static_cast<int>(c->x[3]), h = static_cast<int>(c->x[4]);
  const int cw = g_screen_w.load(), ch = g_screen_h.load();
  if (x == 0 && y == 0 && cw > 0 && !(w == cw && h == ch)) {
    for (const auto& s : g_old_screen_sizes)
      if (s.first == w && s.second == h) {
        c->x[3] = static_cast<uint64_t>(cw);
        c->x[4] = static_cast<uint64_t>(ch);
        static int said = 0;
        if (said < 3) {
          ++said;
          fprintf(stderr, "[window] scissor (0,0,%dx%d) from before a resize passed on as the current %dx%d\n", w,
                  h, cw, ch);
        }
        break;
      }
  }
  arc_call_original(c, target);
}

// Per-thread records kept by the runtime (arm64_runtime.c, local 2026-11-30). Declared here rather than in
// arm64_context.h, which every lifted unit includes: a change there rebuilds all 64 of them.
extern "C" {
void arc_report_threads(FILE* out);
size_t arc_thread_count(void);
uint64_t arc_thread_ms(size_t i);
Arm64Ctx* arc_thread_ctx(size_t i, unsigned* number, unsigned* os_id, const char** in_call);
}

#if defined(_WIN32)
// One live thread's host and guest stacks, copied while it is suspended (local, 2026-11-30). A guest thread
// stuck inside a host call -- a driver, a lock, a sleep -- has its answer in the host stack, by module and
// offset (x64 unwind data via RtlVirtualUnwind, no symbol files). The guest frame chain is copied in the same
// suspension, so a running thread is not read while it moves. Every guest read is checked first: nothing in a
// report may fault. Nothing that allocates or takes a lock runs while the thread is suspended -- it may hold
// the heap lock -- so printing waits until it is resumed. False if the thread has exited.
// The copying half of ReportThread, under a fault guard: a thread can change under the walk, and a report
// must never be the thing that crashes the game. Plain C types only, so SEH is allowed here.
void CopyStacks(HANDLE th, const Arm64Ctx* tc, uint64_t* host, int* nh_out, uint64_t* guest, int* ng_out) {
  int nh = 0, ng = 0;
  __try {
    CONTEXT ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(th, &ctx)) {
      for (; nh < 24 && ctx.Rip; ++nh) {
        host[nh] = ctx.Rip;
        DWORD64 image = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &image, nullptr);
        if (!fn) {  // a leaf function: the return address is at the stack pointer
          if (!ReadableHere(reinterpret_cast<const void*>(ctx.Rsp), 8)) { ++nh; break; }
          ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp);
          ctx.Rsp += 8;
        } else {
          void* handler_data = nullptr;
          DWORD64 frame = 0;
          RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx.Rip, fn, &ctx, &handler_data, &frame, nullptr);
        }
      }
    }
    if (tc && ReadableHere(tc, sizeof *tc)) {
      if (tc->x[30]) guest[ng++] = tc->x[30];
      uint64_t fp = tc->x[29];
      while (ng < 32 && fp && !(fp & 15) && ReadableHere(reinterpret_cast<const void*>(fp), 16)) {
        const uint64_t next = reinterpret_cast<const uint64_t*>(fp)[0];
        const uint64_t ret = reinterpret_cast<const uint64_t*>(fp)[1];
        if (!ret) break;
        guest[ng++] = ret;
        if (next <= fp) break;
        fp = next;
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  *nh_out = nh;
  *ng_out = ng;
}

bool ReportThread(unsigned number, unsigned os_id, const Arm64Ctx* tc, const char* in_call, uint64_t ms) {
  HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, os_id);
  if (!th) return false;
  DWORD code = 0;
  // A thread id is reused once its thread exits, by any process: the id of a guest thread that has gone can
  // name some other program's thread. Only ever suspend a thread of this process.
  if (GetProcessIdOfThread(th) != GetCurrentProcessId() || GetThreadId(th) == GetCurrentThreadId() ||
      !GetExitCodeThread(th, &code) || code != STILL_ACTIVE || SuspendThread(th) == static_cast<DWORD>(-1)) {
    CloseHandle(th);
    return false;
  }
  uint64_t host[24], guest[32];
  int nh = 0, ng = 0;
  CopyStacks(th, tc, host, &nh, guest, &ng);
  ResumeThread(th);
  CloseHandle(th);
  if (in_call)
    printf("  thread t%u (os %u) in %s for %.1f s\n", number, os_id, in_call, ms / 1000.0);
  else
    printf("  thread t%u (os %u) in guest code, last call out %.1f s ago\n", number, os_id, ms / 1000.0);
  for (int i = 0; i < nh; ++i) {
    HMODULE mod = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(host[i]), &mod))
      GetModuleFileNameA(mod, path, sizeof path);
    const char* base = strrchr(path, '\\');
    printf("      host %-20s +%#llx\n", base ? base + 1 : path,
           static_cast<unsigned long long>(host[i] - reinterpret_cast<uint64_t>(mod)));
  }
  for (int i = 0; i < ng; ++i) PrintGuestAddress(i ? "from" : "in", guest[i]);
  return true;
}
#endif

#if defined(_WIN32)
// Hardware data watchpoints on the guest thread (local, 2026-11-30): "which code reads or writes these bytes?"
// Lifted code touches guest memory at its real address, so the CPU's debug registers see every access. A
// vectored handler records the host instruction pointer of each access (unique locations, with a count and
// the first frame) and lets execution continue; the main loop prints new locations between frames, and
// tools\logsum.py names them (arc_boot.exe offsets -> lifted function -> guest address).
// ARC_HWWATCH=screen watches the display object's size fields; ARC_HWWATCH=0xADDR[:LEN][,0xADDR[:LEN]...]
// watches up to four addresses (LEN 1, 2, 4 or 8). ARC_HWWATCH_FRAME=N arms it at frame N (default 1).
HANDLE g_guest_thread = nullptr;
struct HwHit {
  volatile uint64_t rip;
  volatile long count;
  volatile long frame;
  volatile int slot;
  uint64_t stack[20];  // host call chain at the first hit: lifted frames = the guest call chain
  int depth;
};
HwHit g_hw_hits[512];
volatile long g_hw_used = 0;
long g_hw_printed = 0;

LONG CALLBACK HwWatchHandler(EXCEPTION_POINTERS* ep) {
  if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* cx = ep->ContextRecord;
  const DWORD64 which = cx->Dr6 & 0xF;
  if (!which) return EXCEPTION_CONTINUE_SEARCH;
  const uint64_t rip = cx->Rip;
  long used = g_hw_used;
  long i = 0;
  for (; i < used && i < 512; ++i)
    if (g_hw_hits[i].rip == rip) break;
  if (i == used && used < 512) {
    // Only the guest thread holds these registers, so only it ever appends: no race on the slot.
    g_hw_hits[i].rip = rip;
    g_hw_hits[i].frame = g_frames_done.load();
    g_hw_hits[i].slot = which & 1 ? 0 : which & 2 ? 1 : which & 4 ? 2 : 3;
    // The call chain, once per location: unwind a copy of the context (RtlVirtualUnwind allocates nothing).
    CONTEXT u = *cx;
    int d = 0;
    for (; d < 20 && u.Rip; ++d) {
      g_hw_hits[i].stack[d] = u.Rip;
      DWORD64 image = 0;
      PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(u.Rip, &image, nullptr);
      if (!fn) {
        if (!u.Rsp) break;
        u.Rip = *reinterpret_cast<DWORD64*>(u.Rsp);
        u.Rsp += 8;
      } else {
        void* hd = nullptr;
        DWORD64 fr = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, u.Rip, fn, &u, &hd, &fr, nullptr);
      }
    }
    g_hw_hits[i].depth = d;
    InterlockedIncrement(&g_hw_used);
  }
  if (i < 512) InterlockedIncrement(&g_hw_hits[i].count);
  cx->Dr6 = 0;
  return EXCEPTION_CONTINUE_EXECUTION;
}

// Arm up to four watches on the guest thread. Called from the main thread between guest calls, while the
// guest thread is waiting for work.
bool ArmHwWatch(const uint64_t* addr, const int* len, int n) {
  if (!g_guest_thread) return false;
  static bool handler = false;
  if (!handler) {
    AddVectoredExceptionHandler(1, HwWatchHandler);
    handler = true;
  }
  if (SuspendThread(g_guest_thread) == static_cast<DWORD>(-1)) return false;
  CONTEXT cx;
  memset(&cx, 0, sizeof cx);
  cx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
  bool ok = GetThreadContext(g_guest_thread, &cx) != 0;
  if (ok) {
    DWORD64 dr7 = 0;
    DWORD64* const regs[4] = {&cx.Dr0, &cx.Dr1, &cx.Dr2, &cx.Dr3};
    for (int i = 0; i < n && i < 4; ++i) {
      *regs[i] = addr[i];
      const DWORD64 lenbits = len[i] == 8 ? 2 : len[i] == 4 ? 3 : len[i] == 2 ? 1 : 0;
      dr7 |= 1ull << (i * 2);                 // local enable
      dr7 |= 3ull << (16 + i * 4);            // break on read or write
      dr7 |= lenbits << (18 + i * 4);
    }
    cx.Dr7 = dr7;
    ok = SetThreadContext(g_guest_thread, &cx) != 0;
  }
  ResumeThread(g_guest_thread);
  return ok;
}

// ARC_HWWATCH_ALL=1 (local, 2026-12-01): the same watches on every other thread of the process too, including
// ones created later (called every few frames; each thread is armed once). The game's network work runs on its
// own threads, which the guest-thread watch never sees. ARC_HWWATCH_WRITE=1 breaks on writes only.
uint64_t g_hw_all_addr[4];
int g_hw_all_len[4];
int g_hw_all_n = 0;
void ArmHwWatchOtherThreads() {
  if (!g_hw_all_n) return;
  static std::set<DWORD> armed;
  static const bool write_only = getenv("ARC_HWWATCH_WRITE") != nullptr;
  const DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
  const DWORD guest = g_guest_thread ? GetThreadId(g_guest_thread) : 0;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap == INVALID_HANDLE_VALUE) return;
  THREADENTRY32 te;
  te.dwSize = sizeof te;
  for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
    if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
    if (te.th32ThreadID == guest && !write_only) continue;  // already armed by ArmHwWatch
    if (armed.count(te.th32ThreadID)) continue;
    HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, te.th32ThreadID);
    if (!th) continue;
    if (SuspendThread(th) != static_cast<DWORD>(-1)) {
      CONTEXT cx;
      memset(&cx, 0, sizeof cx);
      cx.ContextFlags = CONTEXT_DEBUG_REGISTERS;
      if (GetThreadContext(th, &cx)) {
        DWORD64 dr7 = 0;
        DWORD64* const regs[4] = {&cx.Dr0, &cx.Dr1, &cx.Dr2, &cx.Dr3};
        for (int i = 0; i < g_hw_all_n && i < 4; ++i) {
          *regs[i] = g_hw_all_addr[i];
          const DWORD64 lenbits = g_hw_all_len[i] == 8 ? 2 : g_hw_all_len[i] == 4 ? 3 : g_hw_all_len[i] == 2 ? 1 : 0;
          dr7 |= 1ull << (i * 2);
          dr7 |= (write_only ? 1ull : 3ull) << (16 + i * 4);
          dr7 |= lenbits << (18 + i * 4);
        }
        cx.Dr7 = dr7;
        if (SetThreadContext(th, &cx)) armed.insert(te.th32ThreadID);
      }
      ResumeThread(th);
    }
    CloseHandle(th);
  }
  CloseHandle(snap);
}

// New watch locations since the last call, one line each, in the form logsum.py symbolizes.
void ReportHwWatch() {
  const long used = g_hw_used;
  for (; g_hw_printed < used && g_hw_printed < 512; ++g_hw_printed) {
    const HwHit& h = g_hw_hits[g_hw_printed];
    HMODULE mod = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(h.rip), &mod))
      GetModuleFileNameA(mod, path, sizeof path);
    const char* base = strrchr(path, '\\');
    fprintf(stderr, "[hwwatch] watch %d first at frame %ld\n      host %-20s +%#llx\n", h.slot, h.frame,
            base ? base + 1 : path, static_cast<unsigned long long>(h.rip - reinterpret_cast<uint64_t>(mod)));
    const uint64_t exe = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
    for (int d = 1; d < h.depth; ++d)
      if (h.stack[d] >= exe && h.stack[d] < exe + 0x10000000)  // arc_boot.exe frames only
        fprintf(stderr, "      host %-20s +%#llx\n", "arc_boot.exe", static_cast<unsigned long long>(h.stack[d] - exe));
  }
}

// Totals per location, for the end of a run.
void ReportHwWatchCounts() {
  const long used = g_hw_used;
  if (!used) return;
  fprintf(stderr, "[hwwatch] %ld locations; accesses per location:\n", used);
  for (long i = 0; i < used && i < 512; ++i)
    fprintf(stderr, "[hwwatch]   watch %d  %8ld x  first frame %ld  at +%#llx\n", g_hw_hits[i].slot,
            g_hw_hits[i].count, g_hw_hits[i].frame,
            static_cast<unsigned long long>(g_hw_hits[i].rip - reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr))));
}
#endif

#if defined(_WIN32)
// Who points into [lo, hi]? Walks the CRT heap (the guest's malloc) and prints every busy block holding a
// pointer in that range: the block, the pointer's offset in it, the block size and its first word as an image
// offset (a vtable names the class: tools\vtnames.py). For "which object owns this buffer". Test runs only:
// it takes the heap lock (see the ARC_HEAP_SUMMARY note about heap locks on the window thread).
// Offsets of qwords in [b, b+n) that lie in [lo, hi], up to max; -1 if reading the block faulted.
// (The reads are in a function of their own: clang guards only the calls in a __try block; see TouchPages, shim_gl.cpp.)
static __declspec(noinline) int ScanBlockReads(uint64_t b, size_t n, uint64_t lo, uint64_t hi, size_t* out, int max) {
  int got = 0;
  for (size_t k = 0; k + 8 <= n && got < max; k += 8) {
    const uint64_t v = *reinterpret_cast<const volatile uint64_t*>(b + k);
    if (v >= lo && v <= hi) out[got++] = k;
  }
  return got;
}
static int ScanBlock(uint64_t b, size_t n, uint64_t lo, uint64_t hi, size_t* out, int max) {
  __try {
    return ScanBlockReads(b, n, lo, hi, out, max);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

void ReportOwners(uint64_t lo, uint64_t hi, uint64_t image_base) {
  const HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
  if (!HeapLock(heap)) return;
  PROCESS_HEAP_ENTRY e{};
  int shown = 0;
  long blocks = 0, unreadable = 0;
  while (HeapWalk(heap, &e)) {
    if (!(e.wFlags & PROCESS_HEAP_ENTRY_BUSY)) continue;
    ++blocks;
    const uint64_t b = reinterpret_cast<uint64_t>(e.lpData);
    const size_t n = e.cbData & ~static_cast<size_t>(7);
    size_t offs[8];
    const int got = ScanBlock(b, n, lo, hi, offs, 8);
    if (got < 0) { ++unreadable; continue; }
    for (int j = 0; j < got; ++j) {
      const size_t k = offs[j];
      const uint64_t v = *reinterpret_cast<const uint64_t*>(b + k);
      const uint64_t first = *reinterpret_cast<const uint64_t*>(b);
      const bool in_image = first >= image_base && first < image_base + 0x2000000;
      fprintf(stderr, "[owner]   block %#llx (+%#zx of %#lx bytes) holds %#llx; first word %#llx%s\n",
              static_cast<unsigned long long>(b), k, static_cast<unsigned long>(e.cbData),
              static_cast<unsigned long long>(v),
              static_cast<unsigned long long>(in_image ? first - image_base : first), in_image ? " (image)" : "");
      if (++shown >= 24) break;
    }
    if (shown >= 24) break;
  }
  HeapUnlock(heap);
  // The image's data and bss (globals), 64 KB at a time.
  for (uint64_t at = image_base + 0x1a00000; at < image_base + 0x1c00000; at += 0x10000) {
    if (!ReadableHere(reinterpret_cast<const void*>(at), 0x10000)) continue;
    size_t offs[8];
    const int got = ScanBlock(at, 0x10000, lo, hi, offs, 8);
    for (int j = 0; j < got; ++j)
      fprintf(stderr, "[owner]   global +%#llx holds %#llx\n", static_cast<unsigned long long>(at + offs[j] - image_base),
              static_cast<unsigned long long>(*reinterpret_cast<const uint64_t*>(at + offs[j])));
  }
  fprintf(stderr, "[owner] %d pointers into %#llx..%#llx found in %ld blocks walked (%ld unreadable)\n", shown,
          static_cast<unsigned long long>(lo), static_cast<unsigned long long>(hi), blocks, unreadable);
}
#endif

#if defined(_WIN32)
// Every CRT-heap block whose first word is this vtable (an object of that class), up to max.
int FindObjects(uint64_t vtable, uint64_t* out, int max) {
  const HANDLE heap = reinterpret_cast<HANDLE>(_get_heap_handle());
  if (!HeapLock(heap)) return 0;
  PROCESS_HEAP_ENTRY e{};
  int got = 0;
  while (got < max && HeapWalk(heap, &e)) {
    if (!(e.wFlags & PROCESS_HEAP_ENTRY_BUSY) || e.cbData < 8) continue;
    size_t off[1];
    const uint64_t b = reinterpret_cast<uint64_t>(e.lpData);
    if (ScanBlock(b, 8, vtable, vtable, off, 1) == 1) out[got++] = b;
  }
  HeapUnlock(heap);
  return got;
}
#endif

// Every live guest thread: what it is in, its host stack and its guest frame chain. Threads that have exited
// are counted, not read -- their saved context is gone. Used by the stall watch and by ARC_DUMP_REQUEST.
void ReportAllThreads() {
  size_t gone = 0;
  for (size_t i = 0; i < arc_thread_count(); ++i) {
    unsigned number = 0, os_id = 0;
    const char* in_call = nullptr;
    const Arm64Ctx* tc = arc_thread_ctx(i, &number, &os_id, &in_call);
#if defined(_WIN32)
    if (!ReportThread(number, os_id, tc, in_call, arc_thread_ms(i))) ++gone;
#else
    (void)tc;
    printf("  thread t%u%s%s\n", number, in_call ? " in " : "", in_call ? in_call : "");
#endif
  }
  printf("  (%zu more guest threads have exited)\n", gone);
}

void StartStallWatch(const Arm64Ctx* c) {
  const char* s = getenv("ARC_STALL_SECONDS");
  const long limit = s ? strtol(s, nullptr, 10) : 30;
  if (limit <= 0) return;
  std::thread([c, limit] {
    long seen = -1, still = 0;
    bool said = false;
    // ARC_DUMP_REQUEST=path (local, 2026-11-30): when that file appears, report every thread to the log and
    // delete the file. Lets a running session be inspected from outside without touching its window.
    static const char* const dump_request = getenv("ARC_DUMP_REQUEST");
    for (;;) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
#if defined(_WIN32)
      const bool asked = dump_request && GetFileAttributesA(dump_request) != INVALID_FILE_ATTRIBUTES;
      if (asked) DeleteFileA(dump_request);
#else
      const bool asked = false;
#endif
      if (asked) {
        char stage[64];
        arc::ShimCurrentStage(stage, sizeof stage);
        printf("\n[dump] on request at +%.1fs, frame %ld, stage %s\n", arc::ShimSecondsSinceLaunch(),
               g_frames_done.load(), stage);
        ReportTrail();
        ReportAllThreads();
        printf("[dump] end\n");
        fflush(stdout);
      }
      const long now = g_frames_done.load();
      if (now != seen) { seen = now; still = 0; said = false; continue; }
      if (++still < limit || said) continue;
      said = true;
      printf("\nno frame completed in %ld seconds -- the guest is blocked\n",
             still);
      ReportFrames();
      ReportTrail();
      ReportRegisters(c);
      ReportAllThreads();
      fflush(stdout);
    }
  }).detach();
}

// The guest stack, and where in it the stack pointer starts.
//
// Not at the very top. On a real system a function is entered with a caller's
// frame above it, and code reads into that region -- arguments passed on the
// stack, a saved frame pointer chain. Starting at the top means every such
// read lands past the end of the allocation, which is a fault with no cause
// worth investigating. Leaving headroom above the pointer makes those reads
// land in memory that exists.
constexpr size_t kGuestStack = 64 * 1024 * 1024;
constexpr size_t kStackHeadroom = 16 * 1024 * 1024;

// Kept free of C++ objects: MSVC will not put structured exception handling in
// a frame that also needs unwinding.
int RunWithRecovery(Arm64Ctx* c, uint64_t target) {
  jmp_buf recovery;
  arc_set_recovery(&recovery);
  int rc = 0;
  if (setjmp(recovery) == 0) {
    arc_dispatch(c, target);
  } else {
    rc = 1;  // a guest trap, already described by arc_last_trap()
  }
  arc_set_recovery(nullptr);
  return rc;
}

#if defined(_WIN32)
// Which address the guest touched matters more than the fact that it faulted:
// a null tells you one thing, an address inside the guard page the loader binds
// unresolved imports to tells you exactly which shim is missing.
uint64_t g_fault_address;
const char* g_fault_kind = "";
bool g_fault_has_address;

// The record itself, for the exceptions that are none of the usual ones.
// Three sessions were lost to one reporting as "exception 0": no code anybody
// documents, no parameters, no resolvable program counter. A report that
// cannot name a fault should at least hand over what it was given.
unsigned long g_fault_flags;
unsigned long g_fault_params;
uint64_t g_fault_raised_at;
bool g_fault_had_context;

// And which code touched it. A guest address alone cannot say whether lifted
// code or a shim read it: both are compiled into this executable. The host
// program counter can, because this build has symbols -- so a fault can answer
// "inside AlGenBuffers" or "inside fn0_13e4410" instead of leaving a register
// dump to be read as tea leaves. That matters because a dumped guest context
// holds the *guest's* registers, which host code neither uses nor updates:
// read as the faulting state, it is a fiction.
uint64_t g_fault_pc;

std::string HostSymbol(uint64_t pc) {
  if (!pc) return std::string();
  static const bool ready =
      SymInitialize(GetCurrentProcess(), nullptr, TRUE) != 0;
  char buf[sizeof(SYMBOL_INFO) + MAX_SYM_NAME] = {};
  auto* info = reinterpret_cast<SYMBOL_INFO*>(buf);
  info->SizeOfStruct = sizeof(SYMBOL_INFO);
  info->MaxNameLen = MAX_SYM_NAME;
  DWORD64 delta = 0;
  char out[MAX_PATH + MAX_SYM_NAME];
  // The nearest symbol is reported *after* the module offset, never instead of
  // it. A Release build has no PDB, so SymFromAddr can only see what the image
  // exports -- and an executable exports almost nothing, so it answers with
  // whichever CRT internal happens to be nearest and a delta of any size. That
  // is not a location; the offset into the module is, and arc_boot.map turns
  // it into a name.
  HMODULE mod = nullptr;
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCSTR>(pc), &mod) &&
      mod) {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(mod, path, sizeof path);
    char nearby[MAX_SYM_NAME + 32] = {};
    if (ready && SymFromAddr(GetCurrentProcess(), pc, &delta, info))
      snprintf(nearby, sizeof nearby, " (nearest export %s+%#llx)", info->Name,
               static_cast<unsigned long long>(delta));
    const char* leaf = strrchr(path, '\\');
    snprintf(out, sizeof out, "%s+%#llx%s", leaf ? leaf + 1 : path,
             static_cast<unsigned long long>(pc -
                                             reinterpret_cast<uint64_t>(mod)),
             nearby);
    return out;
  }
  return std::string();
}

// The host stack at the fault, which is a different question from the guest's.
// A fault inside the C runtime says nothing about who called it, and the guest
// call stack cannot say either -- the call left the guest. RtlVirtualUnwind
// needs no symbols, only the unwind tables every x64 image carries, so this
// works in a Release build with no PDB.
uint64_t g_host_frames[24];
unsigned g_host_frame_count;

void CaptureHostStack(const CONTEXT* at) {
  g_host_frame_count = 0;
  if (!at) return;
  CONTEXT c = *at;
  for (unsigned i = 0; i < 24 && c.Rip; ++i) {
    g_host_frames[g_host_frame_count++] = c.Rip;
    DWORD64 image = 0;
    RUNTIME_FUNCTION* fn = RtlLookupFunctionEntry(c.Rip, &image, nullptr);
    if (!fn) {
      // A leaf with no unwind entry: the return address is at the top of the
      // stack, and one step by hand keeps the walk going.
      uint64_t ret = 0;
      if (!c.Rsp) break;
      memcpy(&ret, reinterpret_cast<void*>(c.Rsp), sizeof ret);
      if (!ret) break;
      c.Rip = ret;
      c.Rsp += 8;
      continue;
    }
    void* handler_data = nullptr;
    DWORD64 establisher = 0;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Rip, fn, &c, &handler_data,
                     &establisher, nullptr);
  }
}

int FaultFilter(EXCEPTION_POINTERS* ep, unsigned long* code) {
  *code = ep->ExceptionRecord->ExceptionCode;
  g_fault_address = 0;
  g_fault_kind = "";
  // Only an access violation reports one. Assuming otherwise is how a C++
  // throw came out as a null dereference in the log.
  g_fault_has_address = false;
  g_fault_flags = ep->ExceptionRecord->ExceptionFlags;
  g_fault_params = ep->ExceptionRecord->NumberParameters;
  g_fault_raised_at =
      reinterpret_cast<uint64_t>(ep->ExceptionRecord->ExceptionAddress);
  g_fault_had_context = ep->ContextRecord != nullptr;
  g_fault_pc = ep->ContextRecord ? ep->ContextRecord->Rip : 0;
  CaptureHostStack(ep->ContextRecord);
  if (ep->ExceptionRecord->NumberParameters >= 2) {
    g_fault_address = ep->ExceptionRecord->ExceptionInformation[1];
    g_fault_has_address = true;
    switch (ep->ExceptionRecord->ExceptionInformation[0]) {
      case 0: g_fault_kind = "read"; break;
      case 1: g_fault_kind = "write"; break;
      case 8: g_fault_kind = "execute"; break;
      default: break;
    }
  }
  return EXCEPTION_EXECUTE_HANDLER;
}
#else
uint64_t g_fault_address;
const char* g_fault_kind = "";
bool g_fault_has_address;
unsigned long g_fault_flags;
unsigned long g_fault_params;
uint64_t g_fault_raised_at;
bool g_fault_had_context;
uint64_t g_fault_pc;
std::string HostSymbol(uint64_t) { return std::string(); }
uint64_t g_host_frames[24];
unsigned g_host_frame_count;
#endif

void ReportHostStack() {
  if (!g_host_frame_count) return;
  printf("  host stack at the fault, innermost first:\n");
  for (unsigned i = 0; i < g_host_frame_count; ++i) {
    const std::string where = HostSymbol(g_host_frames[i]);
    printf("    %s\n", where.empty() ? "(unknown)" : where.c_str());
  }
}

#if defined(_WIN32)
// Wait for the guest thread without letting the window go dead.
//
// The guest runs on a thread of its own and the main thread -- the one that
// created the window -- waits here for it. A frame that takes seconds, which
// loading does, is a frame in which nobody answers Windows, and after a few
// seconds of that the window is declared not responding: it greys out, stops
// redrawing, and the title looks hung at exactly the moment it is working
// hardest. Only the thread that created a window may pump its messages, so
// this wait is the one place it can be done.
//
// Just the Win32 queue. SDL's window procedure turns those messages into SDL
// events, and the frame loop's own PumpEvents collects them next frame, so
// nothing about input ordering changes.
void WaitForGuestThread(HANDLE th) {
  bool quitting = false;
  for (;;) {
    if (quitting) {
      // Stop pumping once a quit is pending, or re-posting it below would
      // wake this wait forever. Still wait for the thread: returning while
      // the guest is mid-call means reading its result before it wrote one.
      WaitForSingleObject(th, INFINITE);
      return;
    }
    const DWORD r =
        MsgWaitForMultipleObjects(1, &th, FALSE, INFINITE, QS_ALLINPUT);
    if (r != WAIT_OBJECT_0 + 1) return;  // the thread ended, or the wait failed
    MSG msg;
    while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
      // WM_QUIT belongs to whoever owns the loop; dispatching it here would
      // drop the close request on the floor.
      if (msg.message == WM_QUIT) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        quitting = true;
        break;
      }
      TranslateMessage(&msg);
      DispatchMessage(&msg);
    }
  }
}
#endif

int CallGuarded(Arm64Ctx* c, uint64_t target, unsigned long* code) {
#if defined(_WIN32)
  g_fault_address = 0;
  __try {
    return RunWithRecovery(c, target);
  } __except (FaultFilter(GetExceptionInformation(), code)) {
    return 2;  // a fault in lifted code or in something it called
  }
#else
  (void)code;
  return RunWithRecovery(c, target);
#endif
}

// Lifted functions call one another as ordinary C functions, so the guest's
// call depth is the *host* stack's depth. A default thread stack is a megabyte
// or so, which real engine code exhausts quickly -- and a stack overflow is the
// one fault structured exception handling cannot reliably be asked to survive,
// because the guard page it needs is what just went. Giving the thread room is
// cheaper than diagnosing it repeatedly.
struct EntryCall {
  Arm64Ctx* ctx;
  uint64_t target;
  int rc;
  unsigned long code;
  char trap[256];
  arc::Window* window;
};

// The GL context stays on the guest thread (2026-12-16). It used to be handed over four times a frame: to the guest
// thread for the game's frame and back to the main thread to present it. A phone draws and presents on one thread, and
// each hand-over makes the driver finish its queue first. Now the frame is presented on the guest thread as well; only
// a playing cutscene is still drawn on the main thread, where its decoder was made. ARC_GL_HANDOVER=1 is the old way.
bool g_gl_on_guest = false;
long long g_pump_us = 0, g_calls = 0, g_calls_us = 0;  // the same for window events and for calls into the game
std::atomic<long long> g_swap_us{0};  // time in the buffer swap since the last [frame] line

#if defined(_WIN32)
DWORD WINAPI RunEntry(void* p) {
  EntryCall* e = static_cast<EntryCall*>(p);
  // The context has to be current on the thread that issues the GL calls, and
  // that is this one. Without it the engine's calls have no context to act on,
  // which fails quietly rather than loudly: glGetString(GL_EXTENSIONS) answers
  // null and the engine takes strlen of it.
  if (e->window && !arc::GlQueueOn() && !e->window->IsCurrent()) {
    std::string err;
    if (!e->window->MakeCurrent(&err))
      printf("  could not make the GL context current: %s\n", err.c_str());
  }
  e->rc = CallGuarded(e->ctx, e->target, &e->code);
  if (e->rc == 1) snprintf(e->trap, sizeof(e->trap), "%s", arc_last_trap());
  if (e->rc != 0) {
    // Both records are per-thread, so they have to be read here rather than
    // after the join.
    ReportTrail();
  }
  // Hand the context back before this thread ends, or the next step cannot
  // take it: a context left current on a thread that no longer exists is not
  // available to claim elsewhere.
  if (e->window && !g_gl_on_guest) e->window->ReleaseCurrent();
  return 0;
}
#endif

const char* FaultName(unsigned long code) {
#if defined(_WIN32)
  switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned access";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    // A guest C++ throw that found no handler arrives as this, and it is not
    // a memory fault at all -- it means the unwinder walked off the end of
    // the handler chain, which for lifted code is its own kind of bug.
    case 0xE06D7363: return "C++ exception with no handler";
    default: break;
  }
  // Answering "exception" and dropping the number is how a run ends with
  // nothing to look up: a throw and a trap read identically and want
  // completely different investigations.
  static char unknown[48];
  snprintf(unknown, sizeof unknown, "exception %#lx", code);
  return unknown;
#else
  (void)code;
  return "signal";
#endif
}

// What the fault was and where, as one phrase.
//
// Assembled here because all four report sites had assembled it themselves,
// and all four printed "on  of 0" for anything that was not an access
// violation -- no kind, no address, and a null one invented for the reader.
// That sent one diagnosis chasing a null dereference that had never happened.
std::string FaultWhat(unsigned long code) {
  std::string out = FaultName(code);
  if (!g_fault_has_address) {
    // Nothing to say about where, so say what the record itself held. An
    // exception nobody documents is still described by its own fields, and
    // guessing from a name we made up has cost three sessions.
    char raw[160];
    snprintf(raw, sizeof raw,
             " (flags %#lx, %lu parameters, raised at %#llx, %s)",
             g_fault_flags, g_fault_params,
             static_cast<unsigned long long>(g_fault_raised_at),
             g_fault_had_context ? "with a context" : "with no context");
    out += raw;
    return out;
  }
  if (*g_fault_kind) {
    out += " on ";
    out += g_fault_kind;
  }
  char at[48];
  snprintf(at, sizeof at, " of %#llx",
           static_cast<unsigned long long>(g_fault_address));
  out += at;
  const std::string what = ExplainAddress(g_fault_address);
  if (!what.empty()) {
    out += " -- ";
    out += what;
  }
  return out;
}

// Exit after a fault (local, 2026-12-04; a function of its own 2026-12-18 so that a fault on the GL thread leaves the
// same way). It used to skip everything and return 0, so a crash looked like a normal close to play.ps1 and the
// launcher. The game's state is suspect after a fault, so no save is forced and no further frame is run (a save made
// from damaged state would replace the good town on the server). What is done: a save the game had already started on
// its worker thread gets time to finish (ARC_EXIT_SAVE_WAIT seconds, default 20), the log says how old the last
// finished server save is, and the process returns 2, which the launcher reports.
[[noreturn]] void ExitAfterFault() {
  arc::ShimAudioMute();
  const long started = arc::ShimSavesStarted();
  const int64_t last = arc::ShimLastSaveDoneMs();
  if (!arc::ShimLoadCompleted())
    fprintf(stderr, "[boot] exit after a fault: the town had not loaded; nothing to save\n");
  else if (last < 0)
    fprintf(stderr, "[boot] exit after a fault: no server save finished in this session; no save forced\n");
  else
    fprintf(stderr,
            "[boot] exit after a fault: last finished server save %.0f s before the exit (progress since then "
            "is not on the server); no save forced\n",
            (arc::ShimMsSinceLaunch() - last) / 1000.0);
  if (arc::ShimSavesDone() < started) {
    const char* w = getenv("ARC_EXIT_SAVE_WAIT");
    const long wait_s = w ? strtol(w, nullptr, 10) : 20;
    const auto t0 = std::chrono::steady_clock::now();
    while (arc::ShimSavesDone() < started &&
           std::chrono::steady_clock::now() - t0 < std::chrono::seconds(wait_s))
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    fprintf(stderr, "[boot] exit after a fault: a save already in flight %s\n",
            arc::ShimSavesDone() < started ? "did NOT finish" : "finished");
  }
  fflush(stdout);
  fflush(stderr);
  // Leave without the C runtime's shutdown: the game's threads are still running, and one faulted while
  // main's return was tearing the process down (run rg-fault-exit, 2026-12-04; its report cut into the log).
  _exit(2);
}

#if defined(_WIN32)
// A fault on the GL thread (2026-12-18; gl_queue.h GlQueueOnFault): the same report as for a call into the game, as far
// as it applies, and the same exit. The other threads are left as they are; the exit does not need them.
unsigned long g_gl_fault_code = 0;
int GlFaultFilter(void* ep) { return FaultFilter(static_cast<EXCEPTION_POINTERS*>(ep), &g_gl_fault_code); }
void GlFaultThen() {
  const std::string where = HostSymbol(g_fault_pc);
  printf("\nthe graphics thread faulted%s%s\n", where.empty() ? "" : " in ", where.c_str());
  ReportHostStack();
  printf("\n%s\n", FaultWhat(g_gl_fault_code).c_str());
  fflush(stdout);
  ExitAfterFault();
}
#endif

}  // namespace

#if defined(_WIN32)
// Bionic returns an error from a bad argument; the UCRT calls __fastfail, and
// __fastfail is not an exception -- no handler sees it, the process is gone,
// and the log ends mid-line with nothing to say which call did it. A guest is
// exactly the caller that passes arguments the UCRT rejects, so the report has
// to come from here.
void OnInvalidParameter(const wchar_t* expr, const wchar_t* fn,
                        const wchar_t* file, unsigned, uintptr_t) {
  printf("  C library rejected an argument: %ls in %ls\n",
         expr && *expr ? expr : L"(no expression)",
         fn && *fn ? fn : L"(unnamed function)");
  (void)file;
}
#endif

#if defined(_WIN32)
// SHA-256 of a file as lower-case hex, empty when it cannot be read (version pin, local 2026-12-04).
static std::string FileSha256(const std::string& path) {
  std::string hex;
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return hex;
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE h = nullptr;
  unsigned char digest[32];
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
      BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
    std::vector<unsigned char> buf(1 << 20);
    bool ok = true;
    for (size_t n; ok && (n = fread(buf.data(), 1, buf.size(), f)) > 0;)
      ok = BCryptHashData(h, buf.data(), static_cast<ULONG>(n), 0) == 0;
    if (ok && !ferror(f) && BCryptFinishHash(h, digest, sizeof(digest), 0) == 0) {
      char two[3];
      for (unsigned char b : digest) {
        snprintf(two, sizeof(two), "%02x", b);
        hex += two;
      }
    }
  }
  if (h) BCryptDestroyHash(h);
  if (alg) BCryptCloseAlgorithmProvider(alg, 0);
  fclose(f);
  return hex;
}
#endif

// A host override at a fixed address (start-up self-check, local 2026-12-04): refused and counted when the address
// is not a function start in the generated code, where it would never run.
static int g_host_override_errors = 0;
static void HostOverride(uint64_t image_base, uint64_t offset, ArcOverrideFn fn) {
  if (!arc_lifted_function(image_base + offset)) {
    fprintf(stderr, "[boot] OVERRIDE ERROR: +%#llx is not the start of a function in the generated code\n",
            static_cast<unsigned long long>(offset));
    ++g_host_override_errors;
    return;
  }
  arc_register_override(image_base + offset, fn);
}

int main(int argc, char** argv) {
  // Unbuffered: this program runs code that can abort the process, and
  // block-buffered output redirected to a file dies with it -- which turns a
  // diagnosable crash into an empty log.
  setvbuf(stdout, nullptr, _IONBF, 0);
  setvbuf(stderr, nullptr, _IONBF, 0);
#if defined(_WIN32)
  _set_invalid_parameter_handler(&OnInvalidParameter);
#endif

  const char* lib = nullptr;
  // An engine's startup is a sequence, not a call. cocos2d-x builds its
  // Application in the first JNI method Android invokes and only then accepts
  // the one that initialises the renderer, so a host that calls the second
  // without the first finds a null singleton. Each --entry adds a step; an
  // --args after one belongs to it.
  // A step, and when to take it. Android does not make every lifecycle call
  // before the first frame: an engine can queue what it is told and act on it
  // at the top of a frame, so a call issued before the loop and the same call
  // issued between frames are not the same call. at_frame says which -- 0 for
  // the setup that runs before anything is drawn, N to issue it at the top of
  // frame N instead.
  struct EntryStep {
    std::string name;
    std::string args;
    long at_frame = 0;
  };
  std::vector<EntryStep> entries;
  long ctor_limit = 0;
  bool want_window = false;
  const char* gl_version = nullptr;
  const char* asset_root = nullptr;
  // Every question about why an engine short-circuited is a question about one
  // field of one object, and the object is on the heap behind a global. A
  // chain says how to get there: an image offset, then a deref per "/".
  std::vector<std::string> peeks;
  bool loop = false;
  long frame_limit = 0;
  const char* shot = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (strncmp(argv[i], "--entry=", 8) == 0)
      entries.push_back({argv[i] + 8, std::string(), 0});
    else if (strncmp(argv[i], "--args=", 7) == 0) {
      if (entries.empty()) {
        fprintf(stderr, "--args must follow an --entry\n");
        return 2;
      }
      entries.back().args = argv[i] + 7;
    }
    else if (strncmp(argv[i], "--entry-at=", 11) == 0) {
      if (entries.empty()) {
        fprintf(stderr, "--entry-at must follow an --entry\n");
        return 2;
      }
      const char* when = argv[i] + 11;
      if (strncmp(when, "frame:", 6) != 0) {
        fprintf(stderr, "--entry-at takes frame:N\n");
        return 2;
      }
      entries.back().at_frame = strtol(when + 6, nullptr, 10);
      if (entries.back().at_frame < 1) {
        fprintf(stderr, "--entry-at=frame:N wants N >= 1\n");
        return 2;
      }
    }
    else if (strcmp(argv[i], "--window") == 0)
      want_window = true;
    else if (strncmp(argv[i], "--gl=", 5) == 0)
      gl_version = argv[i] + 5;
    else if (strncmp(argv[i], "--assets=", 9) == 0)
      asset_root = argv[i] + 9;
    else if (strcmp(argv[i], "--loop") == 0)
      loop = true;
    else if (strncmp(argv[i], "--frames=", 9) == 0)
      frame_limit = strtol(argv[i] + 9, nullptr, 10);
    else if (strncmp(argv[i], "--shot=", 7) == 0)
      shot = argv[i] + 7;
    else if (strncmp(argv[i], "--peek=", 7) == 0)
      peeks.emplace_back(argv[i] + 7);
    else if (strncmp(argv[i], "--constructors=", 15) == 0)
      ctor_limit = strtol(argv[i] + 15, nullptr, 10);
    else
      lib = argv[i];
  }
  if (!lib) {
    fprintf(stderr,
            "usage: %s [--window] [--gl=MAJOR.MINOR] [--assets=DIR]"
            " [--constructors=N] [--peek=OFF[/OFF...][:LEN]]"
            " [--loop] [--frames=N] [--shot=FILE.ppm]"
            " [--entry=SYMBOL] [--args=N,N,...] [--entry-at=frame:N]"
            " <library.so>\n",
            argv[0]);
    return 2;
  }

  // Before the engine is loaded, not after. GL imports bind by asking the
  // driver for each name and that needs a current context, so an engine loaded
  // first has its GL slots left unbound -- and an unbound slot is not a missing
  // function, it is a branch into nothing. Same order Android uses, where Java
  // holds a surface before it calls in.
  arc::Window window;
  if (want_window) {
    int gl_major = 0, gl_minor = 0;
    if (gl_version) sscanf(gl_version, "%d.%d", &gl_major, &gl_minor);
    std::string window_err;
    // ARC_WINDOW=WxH (local, 2026-11-30): the window size, 1280x720 by default. Tapped Out at the ipad3 tier
    // lays its interface out for a bigger screen; at 1280x720 menus come out ~1.5x and run off the edges.
    // The same size has to reach the engine too: OGLESInit/OGLESResize and ARC_FIELD_width/height.
    int win_w = 1280, win_h = 720;
    if (const char* ws = getenv("ARC_WINDOW")) sscanf(ws, "%dx%d", &win_w, &win_h);
    if (!window.Open("androidrecomp", win_w, win_h, &window_err, gl_major,
                     gl_minor)) {
      fprintf(stderr, "window failed: %s\n", window_err.c_str());
      return 1;
    }
    printf("window     %dx%d, %s\n", window.width(), window.height(),
           window.Describe().c_str());
  }

  // Resolved against the directory we were started in, and before anything
  // changes that: the assets block below moves us, and a relative library path
  // stops meaning what it meant the moment it does.
  std::error_code lib_ec;
  const std::filesystem::path path = std::filesystem::absolute(lib, lib_ec);
  const std::filesystem::path dir = path.parent_path();
  std::string err;

  // The engine reads its own files through the asset manager, so it needs a
  // directory to read them from. An extracted APK puts the library under
  // lib/<abi>/ and the assets beside that pair, so the default is derived from
  // where the library was found and only has to be given when the layout is
  // not the usual one.
  {
    std::filesystem::path assets =
        asset_root ? std::filesystem::path(asset_root)
                   : dir.parent_path().parent_path() / "assets";
    std::error_code ec;
    if (std::filesystem::is_directory(assets, ec)) {
      // Absolute, and with forward slashes. The guest is Android code: it
      // splits paths on '/' and has no notion of a working directory of ours,
      // so a relative Windows path arrives as one long filename containing no
      // separators at all -- which is not a wrong directory but no directory.
      const std::string root =
          std::filesystem::absolute(assets, ec).generic_string();
      arc::ShimSetAssetRoot(root.c_str());
      // And run from there. The engine opens some of its files by bare name,
      // with no directory at all -- on Android it is launched with its own
      // bundle underfoot and never has to say so. A relative open is not a
      // path we can correct after the fact, because by the time it arrives
      // there is nothing left to say which directory was meant.
      std::filesystem::current_path(assets, ec);
      printf("assets     %s\n", root.c_str());
    } else if (asset_root) {
      fprintf(stderr, "no such assets directory: %s\n",
              assets.string().c_str());
      return 1;
    }
  }

  // Where an imported name is looked for, in order of preference.
  //
  // A dependency the APK ships wins over the shim -- it is the
  // implementation the title was built against. But only if the lifted
  // program covers it: an image that is mapped and *not* lifted is ARM code
  // the dispatcher has nothing to route a branch to, so binding an import
  // there is binding it to a dead end. The miss is reported on whichever
  // thread makes the call, and when that is the render thread it ends the
  // run -- which is how one unlifted audio library stopped a boot eight
  // seconds in, forty-four frames after the window opened.
  //
  // So: lifted dependencies, then the shim, then an unlifted dependency as a
  // last resort, because a branch that traps somewhere nameable is still
  // better than an unresolved import.
  auto resolve = [](const char* name) -> uint64_t {
    // Before anything, the short list of names the host has to win.
    if (uint64_t a = arc::ShimOverride(name)) return a;
    for (const auto& d : g_lifted_deps)
      if (uint64_t a = d->Lookup(name)) return a;
    if (uint64_t a = arc::ShimResolve(name)) return a;
    for (const auto& d : g_deps)
      if (uint64_t a = d->Lookup(name)) return a;
    return 0;
  };

  for (const std::string& need : arc::ElfImage::ReadNeeded(path.string())) {
    const std::filesystem::path p = dir / need;
    if (!std::filesystem::exists(p)) continue;
    auto img = std::make_unique<arc::ElfImage>();
    if (img->Load(p.string(), resolve, &err)) {
      arc::ShimRegisterImage(img.get());
      AnnounceImage(need, reinterpret_cast<uint64_t>(img->base()),
                    img->span(), img.get());
      bool lifted = false;
      for (size_t k = 0; k < ARC_IMAGE_COUNT; ++k) {
        const char* known = arc_image_name(k);
        if (known && need == known) { lifted = true; break; }
      }
      if (lifted) g_lifted_deps.push_back(img.get());
      g_deps.push_back(std::move(img));
    }
  }
  if (!g_image.Load(path.string(), resolve, &err)) {
    fprintf(stderr, "load failed: %s\n", err.c_str());
    return 1;
  }
  arc::ShimRegisterImage(&g_image);
#if defined(_WIN32)
  // The version pin (local, 2026-12-04): the generated code, the mods and the host's overrides are all for one build
  // of the library. A different file used to load and run with every hook on the wrong function. Exit code 3;
  // ARC_ANY_LIBRARY=1 runs it anyway (for bringing up a new game version).
  {
    const std::string sha = FileSha256(path.string());
    const char* known = sha.empty() ? nullptr : mods::KnownLibrary(sha.c_str());
    fprintf(stderr, "[boot] library %s sha256 %s: %s\n", path.string().c_str(), sha.empty() ? "(unreadable)" : sha.c_str(),
            known ? known : "NOT a library this build was made for");
    if (!known) {
      if (!getenv("ARC_ANY_LIBRARY")) {
        fprintf(stderr, "[boot] VERSION PIN: this is not the game library this build was made for; its hooks and "
                        "addresses would be wrong. Not starting. (ARC_ANY_LIBRARY=1 starts anyway.)\n");
        return 3;
      }
      fprintf(stderr, "[boot] VERSION PIN: unknown library accepted because ARC_ANY_LIBRARY is set\n");
    }
  }
#endif
  AnnounceImage(path.filename().string(),
                reinterpret_cast<uint64_t>(g_image.base()), g_image.span(),
                &g_image);

  // ARC_CONTENT_URL (local, 2026-12-01; server profiles): where the game downloads its content (DLC) from. The
  // library carries that address as one fixed-length string, its port zero-padded so it can be rewritten in
  // place -- "https://cdn.projectspringfield.com:" + zeros + "443/static/" in the Project Springfield build. The
  // local setup used to patch it in the file (work\lib\...\libscorpio.so, "http://127.0.0.1:" ... "9000/
  // gameassets/"); now the file stays as shipped and the profile's address is written into the loaded copy here.
  // The string is found by its shape (scheme://host: then at least ten zeros, then a port and a path ending in
  // '/'), not by an offset. The new address gets the same zero padding; it must fit in the same length.
  if (const char* want = getenv("ARC_CONTENT_URL"); want && *want) {
    uint8_t* const img = static_cast<uint8_t*>(g_image.base());
    const size_t span = static_cast<size_t>(g_image.span());
    int found = 0;
    for (size_t i = 0; i + 16 < span && found < 4; ++i) {
      if ((i & 0xfff) == 0 && !ReadableHere(img + i, 0x1000)) {  // gaps between segments are not mapped
        i += 0xfff;
        continue;
      }
      if (img[i] != ':') continue;
      if ((i & 0xfff) > 0xff0 && !ReadableHere(img + i, 16)) continue;  // near the end of a mapped page
      if (memcmp(img + i, "://", 3) != 0) continue;
      size_t s = i;  // back to the scheme's start
      while (s > 0 && isalpha(img[s - 1])) --s;
      if (i - s < 4 || i - s > 5) continue;  // http / https
      size_t p = i + 3;
      while (p < span && img[p] && img[p] != ':' && img[p] != '/') ++p;
      if (p >= span || img[p] != ':') continue;
      size_t z = p + 1, zeros = 0;
      while (z < span && img[z] == '0') { ++z; ++zeros; }
      if (zeros < 10) continue;
      size_t e = z;
      while (e < span && img[e]) ++e;
      if (e - s > 200 || img[e - 1] != '/') continue;
      const std::string old(reinterpret_cast<const char*>(img + s), e - s);
      // The new address as scheme://host: + zeros + port + path, padded to the old length.
      const std::string w(want);
      const size_t sch = w.find("://");
      const size_t hp = sch == std::string::npos ? std::string::npos : w.find_first_of(":/", sch + 3);
      std::string host_part, port = "80", path = "/";
      if (hp != std::string::npos) {
        host_part = w.substr(0, hp + (w[hp] == ':' ? 1 : 0));
        if (w[hp] != ':') host_part += ':';
        const size_t slash = w.find('/', hp + (w[hp] == ':' ? 1 : 0));
        if (w[hp] == ':') port = w.substr(hp + 1, slash == std::string::npos ? std::string::npos : slash - hp - 1);
        else if (w.compare(0, 5, "https") == 0) port = "443";
        path = slash == std::string::npos ? "/" : w.substr(slash);
        if (path.back() != '/') path += '/';
      }
      const long pad = static_cast<long>(old.size()) - static_cast<long>(host_part.size() + port.size() + path.size());
      if (host_part.empty() || pad < 1) {
        fprintf(stderr, "[net] ARC_CONTENT_URL %s does not fit the library's content address (%zu characters): "
                "left as %s\n", want, old.size(), old.c_str());
        found = 99;
        break;
      }
      const std::string neu = host_part + std::string(static_cast<size_t>(pad), '0') + port + path;
      DWORD prot = 0;
      VirtualProtect(img + s, neu.size(), PAGE_READWRITE, &prot);
      memcpy(img + s, neu.data(), neu.size());
      VirtualProtect(img + s, neu.size(), prot, &prot);
      fprintf(stderr, "[net] content address %s -> %s (library offset %#zx)\n", old.c_str(), neu.c_str(), s);
      ++found;
      i = e;
    }
    if (!found) fprintf(stderr, "[net] ARC_CONTENT_URL set, but no content address of the expected shape was found\n");
  }

  // Every import the shim satisfied is a host address the guest will reach by
  // branching through its GOT. The dispatcher has to be able to tell those
  // from lifted functions.
  auto in_guest_image = [](uint64_t addr) {
    for (const Mapping& m : g_mappings)
      if (addr >= m.base && addr < m.base + m.span) return true;
    return false;
  };

  size_t natives = 0, guest_side = 0;
  auto register_imports = [&](const arc::ElfImage& img) {
    for (const arc::Import& i : img.imports()) {
      if (!i.resolved) {
        g_unresolved.emplace_back(i.bound_to, i.name);
        continue;
      }
      // Satisfied by another guest image rather than by the shim: that address
      // is ARM code. Calling it as a host function would execute the wrong
      // architecture. It belongs to the dispatcher, which will trap until that
      // image is lifted too.
      if (in_guest_image(i.bound_to)) {
        ++guest_side;
        continue;
      }
      arc_register_native(i.bound_to, i.name.c_str());
      ++natives;
      // ARC_LIST_IMPORTS=1 (local, 2026-12-01): each host-bound import and the module that answers it, so the
      // ones that reach the Windows C runtime directly (and keep its semantics, e.g. rand's 32767) can be listed.
      static const bool list = getenv("ARC_LIST_IMPORTS") && *getenv("ARC_LIST_IMPORTS") == '1';
      if (list) {
        char mod[MAX_PATH] = "?";
        HMODULE h = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(i.bound_to), &h))
          GetModuleFileNameA(h, mod, sizeof(mod));
        const char* base = strrchr(mod, '\\');
        fprintf(stderr, "[import] %s %s\n", i.name.c_str(), base ? base + 1 : mod);
      }
    }
  };
  for (const auto& d : g_deps) register_imports(*d);
  register_imports(g_image);

  // The JNI table is reached the same way an import is -- the guest loads a
  // slot out of it and branches -- so its entries have to be known to the
  // bridge as well.
  arc_set_explain(&ExplainForRuntime);
  arc_jni_register();
  arc::ShimRegisterVarargs();
  arc::ShimRegisterGL();

  printf("image      %s at %p\n", path.filename().string().c_str(),
         static_cast<void*>(g_image.base()));
  printf("imports    %zu host functions, %zu satisfied by unlifted guest "
         "images, %zu unresolved\n", natives, guest_side, g_unresolved.size());
  // Named, not just counted. Every one is a branch the guest can take into
  // nothing, so the list is the work queue -- and reading it beforehand is
  // cheaper than meeting them one run at a time.
  if (!g_unresolved.empty()) {
    std::vector<std::string> names;
    for (const auto& u : g_unresolved) names.push_back(u.second);
    std::sort(names.begin(), names.end());
    printf("           still needed:");
    for (size_t i = 0; i < names.size(); ++i)
      printf("%s%s", i && i % 6 == 0 ? "\n                        " : " ",
             names[i].c_str());
    printf("\n");
  }
  printf("\nmapped images\n");
  for (const Mapping& m : g_mappings) {
    bool lifted = false;
    for (size_t i = 0; i < ARC_IMAGE_COUNT; ++i) {
      const char* known = arc_image_name(i);
      if (known && m.name == known) { lifted = true; break; }
    }
    printf("  %-22s %#018llx .. %#018llx  %s\n", m.name.c_str(),
           static_cast<unsigned long long>(m.base),
           static_cast<unsigned long long>(m.base + m.span),
           lifted ? "lifted" : "not lifted");
  }

  std::vector<uint8_t> stack(kGuestStack);
  const uint64_t stack_top =
      (reinterpret_cast<uint64_t>(stack.data()) + kGuestStack -
       kStackHeadroom) & ~15ULL;
  Arm64Ctx ctx;
  memset(&ctx, 0, sizeof(ctx));
  ctx.image_base = reinterpret_cast<uint64_t>(g_image.base());
  arc_set_image_base(ctx.image_base);
  ctx.sp = stack_top;

  // What the Java runtime does once a library is loaded: hand it the VM. A
  // library caches that pointer and reaches every later thread's environment
  // through it, so skipping the call leaves a null behind that surfaces much
  // later, inside whatever first tries to call back into Java.
  //
  // Every image that exports it, not just the engine: a dependency gets its
  // own call when Java loads it by name, and libNimble's cached VM is read by
  // an engine constructor -- so a host that only calls the engine's faults in
  // a constructor, three images deep, on a null nobody can trace back here.
  auto call_on_load = [&](const arc::ElfImage& img, const char* who) {
    const uint64_t on_load = img.Lookup("JNI_OnLoad");
    if (!on_load) return;
    ctx.sp = stack_top;
    memset(ctx.x, 0, sizeof(ctx.x));
    ctx.x[0] = arc_jni_vm();
    arc_frame_clear();
    unsigned long code = 0;
    const int rc = CallGuarded(&ctx, on_load, &code);
    if (rc == 0) {
      printf("\n%s JNI_OnLoad returned JNI version %#llx\n", who,
             static_cast<unsigned long long>(ctx.x[0] & 0xFFFFFFFFu));
    } else if (rc == 1) {
      printf("\n%s JNI_OnLoad: %s\n", who, arc_last_trap());
      ReportFrames();
    } else {
      printf("\n%s JNI_OnLoad: %s\n", who, FaultWhat(code).c_str());
      ReportFrames();
      ReportRegisters(&ctx);
    }
  };

  // One guest call on a thread of its own, which is where the big stack and
  // the GL context live. Arguments go in ctx.x before the call; the result
  // comes back the same way.
#if defined(_WIN32)
  struct Worker {
    HANDLE go = nullptr, done = nullptr, thread = nullptr;
    EntryCall* call = nullptr;
    const std::function<void()>* job = nullptr;  // host work to do on the guest thread instead of a call
  };
  static Worker w;
#endif
  auto call_guest = [&](uint64_t addr, EntryCall* call) {
    call->ctx = &ctx;
    call->target = addr;
    call->window = want_window ? &window : nullptr;
    // Given up here so the guest's thread can take it: a context is current on
    // one thread at a time, and claiming it elsewhere while this one still
    // holds it fails.
    if (want_window) window.ReleaseCurrent();
    arc::GlTakeBack();
    // Per call, not per run. An entry point that returns without faulting
    // still answers a question worth asking -- how much guest code it ran --
    // and a count near zero means it did nothing at all.
    arc_frame_clear();
#if defined(_WIN32)
    // One long-lived guest thread (local, 2026-11-30). This used to be a new thread per call -- every frame,
    // every touch -- each making the GL context current and exiting. The NVIDIA driver kept memory for every
    // thread that ever held the context: a 1 GB pool inside nvoglv64.dll grew ~100 MB a minute (~800 threads
    // a minute at 13 fps). A phone runs all of this on one GL thread; so does this now.
    // ARC_THREAD_PER_CALL=1 goes back to a thread per call.
    static const bool per_call = getenv("ARC_THREAD_PER_CALL") != nullptr;
    if (!per_call && !w.thread) {
      g_gl_on_guest = want_window && !getenv("ARC_GL_HANDOVER");
      // Since 2026-12-17 on a third thread, which only makes the graphics calls (runtime\gl_queue.cpp; ARC_GL_THREAD=0:
      // on the guest thread). This thread must handle window messages while it waits for either.
      arc::GlQueueWaitWith([](void* e) { WaitForGuestThread(e); });
      arc::GlQueueOnFault(&GlFaultFilter, &GlFaultThen);
      if (g_gl_on_guest)
        arc::GlQueueStart([&window] {
          std::string err;
          if (!window.MakeCurrent(&err)) fprintf(stderr, "[glq] no GL context: %s\n", err.c_str());
        });
      w.go = CreateEventA(nullptr, FALSE, FALSE, nullptr);
      w.done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
      w.thread = CreateThread(
          nullptr, 512u << 20,
          [](void* p) -> DWORD {
            Worker* wk = static_cast<Worker*>(p);
            for (;;) {
              WaitForSingleObject(wk->go, INFINITE);
              if (wk->job) (*wk->job)();
              else RunEntry(wk->call);
              SetEvent(wk->done);
            }
          },
          &w, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
      g_guest_thread = w.thread;  // for ARC_HWWATCH
    }
    if (!per_call && w.thread) {
      w.call = call;
      const auto t0 = std::chrono::steady_clock::now();
      SetEvent(w.go);
      WaitForGuestThread(w.done);
      ++g_calls;
      g_calls_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    } else {
      // 512 MB reserved. It is address space, not memory: only the pages the
      // guest actually touches are ever committed.
      HANDLE th = CreateThread(nullptr, 512u << 20, RunEntry, call, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
      if (th) {
        WaitForGuestThread(th);
        CloseHandle(th);
      } else {
        call->rc = CallGuarded(&ctx, addr, &call->code);
      }
    }
#else
    call->rc = CallGuarded(&ctx, addr, &call->code);
#endif
  };
  // Host work that needs the GL context, done where the context is.
  auto on_guest_thread = [&](const std::function<void()>& job) {
#if defined(_WIN32)
    w.job = &job;
    SetEvent(w.go);
    WaitForGuestThread(w.done);
    w.job = nullptr;
#else
    job();
#endif
  };

  // Before the engine's constructors, in load order: on Android each library
  // gets this when Java loads it by name, and a dependency is loaded first.
  for (const Mapping& m : g_mappings)
    if (m.image != &g_image) call_on_load(*m.image, m.name.c_str());

  const std::vector<uint64_t>& ctors = g_image.init_array();
  const size_t total = ctor_limit > 0 && static_cast<size_t>(ctor_limit) < ctors.size()
                           ? static_cast<size_t>(ctor_limit)
                           : ctors.size();
  printf("\nrunning %zu of %zu static constructors\n", total, ctors.size());

  size_t ok = 0, trapped = 0, faulted = 0;
  std::vector<std::string> first_failures;
  std::vector<std::pair<uint64_t, size_t>> fault_sites;
  std::vector<std::pair<std::string, size_t>> trap_sites;
  for (size_t i = 0; i < total; ++i) {
    // Each constructor starts from a clean frame; a previous failure must not
    // leave the stack pointer somewhere strange.
    ctx.sp = stack_top;
    arc_frame_clear();
    unsigned long code = 0;
    const int rc = CallGuarded(&ctx, ctors[i], &code);
    if (rc == 0) {
      ++ok;
      continue;
    }
    if (rc == 1) {
      ++trapped;
      const std::string what = arc_last_trap();
      bool seen = false;
      for (auto& t : trap_sites)
        if (t.first == what) { ++t.second; seen = true; break; }
      if (!seen) trap_sites.emplace_back(what, 1);
    } else {
      ++faulted;
      bool seen = false;
      for (auto& f : fault_sites)
        if (f.first == g_fault_address) { ++f.second; seen = true; break; }
      if (!seen) fault_sites.emplace_back(g_fault_address, 1);
    }
    if (first_failures.size() < 12) {
      char buf[320];
      if (rc == 1) {
        snprintf(buf, sizeof(buf), "  ctor %zu at %#llx: %s", i,
                 static_cast<unsigned long long>(ctors[i] - ctx.image_base),
                 arc_last_trap());
      } else {
        snprintf(buf, sizeof(buf), "  ctor %zu at %#llx: %s", i,
                 static_cast<unsigned long long>(ctors[i] - ctx.image_base),
                 FaultWhat(code).c_str());
      }
      first_failures.push_back(buf);
      if (first_failures.size() == 1) {
        printf("%s\n", buf);
        ReportFrames();
        if (rc == 2) ReportRegisters(&ctx);
      }
    }
  }

  printf("  %zu ran, %zu trapped, %zu faulted\n", ok, trapped, faulted);
  if (!trap_sites.empty()) {
    printf("\ndistinct traps (%zu)\n", trap_sites.size());
    std::sort(trap_sites.begin(), trap_sites.end(),
              [](const std::pair<std::string, size_t>& a,
                 const std::pair<std::string, size_t>& b) {
                return a.second > b.second;
              });
    for (size_t i = 0; i < trap_sites.size() && i < 12; ++i) {
      // A trap message carries the address it could not resolve; saying which
      // image that lands in turns "one unlifted target" into a place to look.
      const std::string& msg = trap_sites[i].first;
      std::string where;
      const size_t at = msg.find("0x");
      if (at != std::string::npos)
        where = ExplainAddress(strtoull(msg.c_str() + at, nullptr, 16));
      printf("  %6zu x %s%s%s\n", trap_sites[i].second, msg.c_str(),
             where.empty() ? "" : "\n             -- ", where.c_str());
    }
  }
  if (!fault_sites.empty()) {
    printf("\ndistinct fault addresses (%zu)\n", fault_sites.size());
    std::sort(fault_sites.begin(), fault_sites.end(),
              [](const std::pair<uint64_t, size_t>& a,
                 const std::pair<uint64_t, size_t>& b) {
                return a.second > b.second;
              });
    for (size_t i = 0; i < fault_sites.size() && i < 10; ++i)
      printf("  %6zu x %#018llx  %s\n", fault_sites[i].second,
             static_cast<unsigned long long>(fault_sites[i].first),
             ExplainAddress(fault_sites[i].first).c_str());
  }
  if (!first_failures.empty()) {
    printf("\nfirst failures\n");
    for (const std::string& f : first_failures) printf("%s\n", f.c_str());
  }

  call_on_load(g_image, path.filename().string().c_str());

  // One step, taken. A lambda rather than a loop body because the same call
  // has to be issuable from two places now: before anything is drawn, and at
  // the top of a frame. False means the symbol is not there, which is a
  // mistake in the command line rather than something the guest did.
  auto run_entry = [&](const EntryStep& step) -> bool {
    const char* entry = step.name.c_str();
    const char* entry_args = step.args.empty() ? nullptr
                                               : step.args.c_str();
    // A window restored to fullscreen or another size (ARC_WINDOW_STATE, 2026-12-01) is already its real size
    // when the game starts. OGLESInit / OGLESResize at start-up get that size instead of the script's 1920x1080,
    // so the game lays everything out for it from the first frame -- as Android starts at the device's size.
    // Before this, the game started at 1920x1080 and was resized at frame 0 with the loading screen up, which
    // left its donut where 1920x1080 put it (Nick, 2026-12-02). ARC_START_AT_WINDOW_SIZE=0 turns it off.
    std::string sized_args;
    {
      static const bool start_at_window = [] {
        const char* e = getenv("ARC_START_AT_WINDOW_SIZE");
        return !(e && *e == '0');
      }();
      const size_t n = step.name.size();
      const bool surface_call = (n > 10 && step.name.compare(n - 10, 10, "_OGLESInit") == 0) ||
                                (n > 12 && step.name.compare(n - 12, 12, "_OGLESResize") == 0);
      int aw = 0, ah = 0;
      if (start_at_window && surface_call && want_window && entry_args &&
          sscanf(entry_args, "%d,%d", &aw, &ah) == 2 && window.width() > 0 && window.height() > 0 &&
          (window.width() != aw || window.height() != ah)) {
        sized_args = std::to_string(window.width()) + "," + std::to_string(window.height());
        fprintf(stderr, "[window] %s at the window's size %s instead of %d,%d\n", entry, sized_args.c_str(), aw, ah);
        entry_args = sized_args.c_str();
      }
    }
    // A raw offset as well as a name. Plenty of the engine is internal
    // and stripped, and an unexported function is often exactly the one
    // worth calling to find out what it gates.
    const uint64_t addr =
        (entry[0] == '0' && (entry[1] == 'x' || entry[1] == 'X'))
            ? ctx.image_base + strtoull(entry + 2, nullptr, 16)
            : g_image.Lookup(entry);
    if (!addr) {
      fprintf(stderr, "\nno symbol named %s\n", entry);
      return false;
    }
    printf("\ncalling %s at %#llx\n", entry,
           static_cast<unsigned long long>(addr - ctx.image_base));
    ctx.sp = stack_top;
    // A JNI entry point takes the environment first and the object that owns
    // the method second. Neither has anything behind it here, but both have to
    // be non-null: the engine dereferences the environment immediately.
    memset(ctx.x, 0, sizeof(ctx.x));
    ctx.x[0] = arc_jni_env();
    ctx.x[1] = arc_jni_object();  // the object the method was called on
    // The method's own declared arguments follow those two. Passing nothing is
    // not the same as passing nothing meaningful: an entry point given a zero
    // width and height sets up a zero-sized surface and fails somewhere much
    // later, which reads as a porting bug rather than as a missing argument.
    if (entry_args) {
      int slot = 2;
      for (const char* p = entry_args; *p && slot < 8;) {
        // `obj` stands for a Java object the host has no real counterpart for
        // -- a Context, an AssetManager. The engine passes these straight back
        // through JNI rather than reading them, so a stand-in handle is enough,
        // and a plain number here would be a pointer it eventually follows.
        if (strncmp(p, "obj", 3) == 0) {
          ctx.x[slot++] = arc_jni_object();
          p += 3;
          if (*p == ',') ++p;
          continue;
        }
        // `self:TEXT` names the object the method is called *on*, rather
        // than an argument after it. Most JNI entry points ignore their
        // object, but a bridge whose Java half kept one object per component
        // does not: its native side asks Java which component this is, and
        // the only honest answer is the one the caller had in mind. Written
        // as an argument because that is where a command line can say it; it
        // replaces x1 rather than taking a slot.
        if (strncmp(p, "self:", 5) == 0) {
          const char* comma = strchr(p + 5, ',');
          const std::string text(p + 5, comma ? comma - (p + 5)
                                              : strlen(p + 5));
          ctx.x[1] = arc_jni_string(text.c_str());
          p = comma ? comma + 1 : p + strlen(p);
          continue;
        }
        // `str:TEXT` for a Java String argument. The engine reads these
        // through GetStringUTFChars, so a number in the slot is a pointer it
        // follows into nothing.
        if (strncmp(p, "str:", 4) == 0) {
          const char* comma = strchr(p + 4, ',');
          const std::string text(p + 4, comma ? comma - (p + 4)
                                              : strlen(p + 4));
          ctx.x[slot++] = arc_jni_string(text.c_str());
          p = comma ? comma + 1 : p + strlen(p);
          continue;
        }
        // `strfile:PATH` (local, 2026-12-01): a Java String argument whose text is the contents of a file (to the
        // end of the argument list; the path may contain commas). Made for ScorpioJNI.init, which on Android gets
        // the app's manifest meta-data as "key=value" lines (ScorpioJNI.start in the APK's Java), not a path.
        if (strncmp(p, "strfile:", 8) == 0) {
          std::string text;
          if (FILE* f = fopen(p + 8, "rb")) {
            char buf[4096];
            size_t got;
            while ((got = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, got);
            fclose(f);
            printf("  string argument from %s (%zu bytes)\n", p + 8, text.size());
          } else {
            printf("  string argument file %s could not be read; passing an empty string\n", p + 8);
          }
          ctx.x[slot++] = arc_jni_string(text.c_str());
          p += strlen(p);
          continue;
        }
        char* end = nullptr;
        const long long v = strtoll(p, &end, 0);
        if (end == p) break;
        ctx.x[slot++] = static_cast<uint64_t>(v);
        p = (*end == ',') ? end + 1 : end;
      }
      printf("  with %d argument(s) after the environment and object\n",
             slot - 2);
    }
    EntryCall call{};
    call_guest(addr, &call);
    const int rc = call.rc;
    const unsigned long code = call.code;
    printf("  JNI:\n");
    arc_jni_report();
    if (rc == 0) {
      printf("  returned, x0 = %#llx after %zu guest calls\n",
             static_cast<unsigned long long>(ctx.x[0]),
             arc_frame_seen());
      if (getenv("ARC_TRACE_FRAMES")) ReportFrames();
      for (const std::string& spec : peeks) ReportPeek(ctx.image_base, spec);
    }
    else if (rc == 1) {
      // A trap says what went wrong but not where. It is the same question a
      // fault raises, and was already answered there.
      printf("  %s\n", call.trap);
      ReportFrames();
      ReportRegisters(&ctx);
    } else {
      const std::string where = HostSymbol(g_fault_pc);
      if (!where.empty()) printf("  faulted in %s\n", where.c_str());
      ReportHostStack();
      printf("  %s\n", FaultWhat(code).c_str());
      ReportFrames();
      ReportRegisters(&ctx);
    }
    return true;
  };

  for (const EntryStep& step : entries)
    if (step.at_frame == 0 && !run_entry(step)) return 1;

  // The black title screen (local, 2026-12-01). LifecycleOnResume ("Application Did Become Active", 0x12c9fa0)
  // sets App + 0x348, and while that byte is set the render function (0x13c9158, at 0x13c964c) clears the whole
  // screen to black after everything is drawn. The game clears the byte again in RebuildTextureTask (method 7,
  // 0x12d4074) once the textures are rebuilt. On a phone the activity resumes before the GL thread runs the
  // loading tasks, so the rebuild comes second and the title shows. In the port ScorpioJNI_init runs the first
  // loading tasks itself, so the rebuild has already happened when LifecycleResume is called, and the screen stays
  // black until the town's own load rebuilds textures again. This puts back the state a phone has at that point.
  // Only the startup order is corrected: a later resume still blanks until the game's rebuild, as it should.
  // ARC_KEEP_RESUME_BLANK=1 leaves the byte as the startup calls left it.
  if (g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_LifecycleResume") && !getenv("ARC_KEEP_RESUME_BLANK")) {
    ctx.sp = stack_top;
    memset(ctx.x, 0, sizeof(ctx.x));
    EntryCall c{};
    call_guest(ctx.image_base + 0x13c8e84 /* App_Get */, &c);
    const uint64_t app = c.rc == 0 ? ctx.x[0] : 0;
    if (app && ReadableHere(reinterpret_cast<const void*>(app + 0x348), 1)) {
      auto* blank = reinterpret_cast<volatile uint8_t*>(app + 0x348);
      fprintf(stderr, "[boot] resume blank flag (App+0x348) was %d after startup; cleared\n", *blank);
      *blank = 0;
    }
  }

  // The part Java does on Android: a thread that renders, presents, and hands
  // touches back in. Everything above this is setup that runs once; a title is
  // only actually running once something calls it again every frame.
  if (loop) {
    const char* kBridge = "Java_com_bight_android_jni_BGCoreJNIBridge_";
    const uint64_t render = g_image.Lookup(
        (std::string(kBridge) + "OGLESRender").c_str());
    const uint64_t resize = g_image.Lookup(
        (std::string(kBridge) + "OGLESResize").c_str());
    // ARC_RESIZE_REINIT=1 (local, 2026-11-30, experiment): on a resize, call OGLESInit(w, h) before
    // OGLESResize, as Android does when the GL surface is recreated. OGLESInit (0x145f9d4) builds a new display
    // object and hands it to every subsystem (0x14444c8); OGLESResize alone only stores the size.
    const uint64_t reinit = g_image.Lookup((std::string(kBridge) + "OGLESInit").c_str());
    static const bool resize_reinit = [] {
      const char* e = getenv("ARC_RESIZE_REINIT");
      return e && *e && *e != '0';
    }();
    const uint64_t pressed = g_image.Lookup(
        (std::string(kBridge) + "pointerPressed").c_str());
    const uint64_t moved = g_image.Lookup(
        (std::string(kBridge) + "pointerMoved").c_str());
    const uint64_t released = g_image.Lookup(
        (std::string(kBridge) + "pointerReleased").c_str());
    // Keys, for the test script's back / key= actions (local, 2026-11-30): Android's key events, e.g. 4 = Back.
    const uint64_t key_pressed = g_image.Lookup((std::string(kBridge) + "keyPressed").c_str());
    const uint64_t key_released = g_image.Lookup((std::string(kBridge) + "keyReleased").c_str());
    if (!render) {
      fprintf(stderr, "no OGLESRender to loop on\n");
      return 1;
    }
    printf("\nrunning. close the window to stop (Escape is the Back key: closes menus, asks to quit in town).\n");
    // Arguments after the environment and the object, in the order the Java
    // declarations give them.
    // Set when a call into the guest faulted or trapped (as opposed to a script step that failed): the exit
    // then makes no further guest calls and the process returns 2 (local, 2026-12-04).
    bool faulted = false;
    auto call = [&](uint64_t fn, std::initializer_list<uint64_t> args) {
      if (!fn) return true;
      ctx.sp = stack_top;
      memset(ctx.x, 0, sizeof(ctx.x));
      ctx.x[0] = arc_jni_env();
      ctx.x[1] = arc_jni_object();
      int slot = 2;
      for (uint64_t a : args) ctx.x[slot++] = a;
      EntryCall c{};
      call_guest(fn, &c);
      if (c.rc == 0) return true;
      faulted = true;
      // A frame that faults will fault again next frame on the same state, so
      // stopping is the only outcome that reports rather than repeats.
      if (c.rc == 1) printf("\n%s\n", c.trap);
      else
        {
          const std::string where = HostSymbol(g_fault_pc);
          if (!where.empty())
            printf("\nfaulted in %s\n", where.c_str());
          ReportHostStack();
        }
        printf("\n%s\n", FaultWhat(c.code).c_str());
      ReportFrames();
      ReportRegisters(&ctx);
      // Everything the engine asked the JNI bridge for and could not be
      // answered, including during the frames -- the report otherwise only
      // prints per entry point, which is the part of a run where nothing
      // interesting happens.
      printf("  JNI:\n");
      arc_jni_report();
      // The frame loop is where a title actually spends its time, and a --peek
      // that only runs between entry points cannot see any of it. On a fault
      // it is exactly the state you want: whatever the engine was holding when
      // it came apart.
      for (const std::string& spec : peeks) ReportPeek(ctx.image_base, spec);
      return false;
    };
    bool alive = true;
    long frames = 0;
    // A step is taken once. The frame counter only advances when the present
    // succeeds, so keying purely off it would repeat a step every time the GL
    // context could not be taken.
    std::vector<char> issued(entries.size(), 0);
    std::string pending_shot;  // set by an ARC_WINDOW_SCRIPT shot= step, saved after that frame is drawn
    NoteScreenSize(window.width(), window.height());
    // The game mods (androidrecomp\mods, 2026-12-02): game.h is all they see of the game, mods.h is what this host
    // calls. Their calls into the game from the frame loop go through this loop's guarded guest call.
    game::pc::Bind(ctx.image_base, &ReadableHere,
                   [&](uint64_t addr, const game::Regs& regs, game::Result* out) -> bool {
                     ctx.sp = stack_top;
                     memset(ctx.x, 0, sizeof(ctx.x));
                     game::pc::FillRegs(&ctx, regs);
                     EntryCall c{};
                     call_guest(addr, &c);
                     game::pc::TakeResult(&ctx, out);
                     if (c.rc != 0) {
                       fprintf(stderr, "[mods] game call +%#llx failed: rc %d, code %#lx, %s\n",
                               static_cast<unsigned long long>(addr - ctx.image_base), c.rc, c.code,
                               c.trap[0] ? c.trap : "(no trap text)");
                       ReportFrames();
                       ReportRegisters(&ctx);
                     }
                     return c.rc == 0;
                   });
#if defined(_WIN32)
    arc::ShimCheckReadGuard();
#endif
    mods::Install();
    auto hooks_checked = [&]() {
      const int bad = game::pc::HookErrors() + g_host_override_errors;
      fprintf(stderr, "[boot] self-check: %d mod hooks installed, %d hook or override errors\n", game::pc::HookCount(), bad);
      return bad == 0;
    };
    {
      const char* e = getenv("ARC_SCISSOR_FIX");
      if (!(e && *e == '0')) HostOverride(ctx.image_base, 0x1461558, ScissorOverride);
      HostOverride(ctx.image_base, 0x9dc3fc, QuitYesOverride);
      HostOverride(ctx.image_base, 0x9d2a1c, QuitYesOnErrorOverride);
      // Stop here rather than run with a hook that cannot fire (exit code 3).
      if (!hooks_checked() && !getenv("ARC_ANY_LIBRARY")) {
        fprintf(stderr, "[boot] SELF-CHECK FAILED: not starting. (ARC_ANY_LIBRARY=1 starts anyway.)\n");
        return 3;
      }
      if (const char* t = getenv("ARC_TLS_TRACE"); t && *t && *t != '0') {
        HostOverride(ctx.image_base, 0x151c20c, SslWriteOverride);
        HostOverride(ctx.image_base, 0x151bc94, SslReadOverride);
      }
      // ARC_TRACE_OVR=OFFSET,... (test tooling, 2026-12-02): log each call of these guest functions (x0 to x6 in,
      // x0 out, and the text x0 points to when it is readable) through an override. ARC_WATCH misses repeat
      // virtual calls (the per-thread dispatch cache goes past arc_dispatch); an override sees them. Registered
      // after the mods, so an address a mod hooks is replaced for that run: trace only free addresses.
      if (const char* t = getenv("ARC_TRACE_OVR"); t && *t) {
        for (const char* p = t; *p;) {
          char* end = nullptr;
          const unsigned long long off = strtoull(p, &end, 16);
          if (end == p) { ++p; continue; }
          arc_register_override(ctx.image_base + off, ArgTraceOverride);
          fprintf(stderr, "[trace] override on %#llx\n", off);
          p = end;
          while (*p == ',') ++p;
        }
      }
      if (const char* wc = getenv("ARC_WHO_CALLS"))
        arc_register_override(ctx.image_base + strtoull(wc, nullptr, 16), WhoCallsOverride);
      if (const char* tm = getenv("ARC_TRACE_METHODS")) {
        // Several vtables may be given, joined with '+' (local, 2026-12-01): a class's secondary vtables (its
        // interfaces) are where event and touch callbacks arrive.
        std::vector<uint64_t> vts;
        const char* p = tm;
        char* end = nullptr;
        for (;;) {
          vts.push_back(strtoull(p, &end, 16));
          if (end && *end == '+') { p = end + 1; continue; }
          break;
        }
        if (end && *end == ',') g_trace_from = strtol(end + 1, nullptr, 10);
        int n = 0;
        for (const uint64_t vt : vts)
        for (int i = 0; i < 80; ++i) {
          uint64_t fn = 0;
          if (!ReadableHere(reinterpret_cast<const void*>(ctx.image_base + vt + i * 8), 8)) break;
          memcpy(&fn, reinterpret_cast<const void*>(ctx.image_base + vt + i * 8), 8);
          if (fn < ctx.image_base || fn >= ctx.image_base + 0x1a00000) break;  // past the methods
          if (g_trace_method.count(fn)) continue;
          // ARC_TRACE_SKIP=N,N (local, 2026-12-01): method numbers not to trace -- one shared by many classes
          // (GameState_PlaceLand's method 23, a base no-op) fills the 400-line budget in a few frames.
          if (const char* sk = getenv("ARC_TRACE_SKIP"); sk && vt == vts[0]) {
            bool skip = false;
            for (const char* p = sk; *p;) {
              char* e2 = nullptr;
              const long v = strtol(p, &e2, 10);
              if (e2 == p) break;
              if (v == i) skip = true;
              p = *e2 ? e2 + 1 : e2;
            }
            if (skip) continue;
          }
          g_trace_method[fn] = i;
          arc_register_override(fn, TraceOverride);
          ++n;
        }
        fprintf(stderr, "[trace] %d methods of vtable +%#llx traced from frame %ld\n", n,
                static_cast<unsigned long long>(vts[0]), g_trace_from);
      }
    }
    StartStallWatch(&ctx);
    const auto pump_events = [&] {
      const auto t0 = std::chrono::steady_clock::now();
      const bool open = window.PumpEvents();
      g_pump_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
      return open;
    };
    while (alive && pump_events()) {
      // A changed HUD size (the F1 panel, mods\hud.cpp) lays the HUD out again the way a resize does.
      const bool resized = window.TakeResized(), hud_sizes = mods::HudSizesChanged();
      if (hud_sizes) fprintf(stderr, "[window] frame %ld: the HUD sizes changed\n", frames);
      if (resized || hud_sizes) {
        const auto t0 = std::chrono::steady_clock::now();
        if (resized) fprintf(stderr, "[window] +%.1fs frame %ld OGLESResize %dx%d\n", arc::ShimSecondsSinceLaunch(), frames,
                window.width(), window.height());
        arc::ShimSetScreenSize(window.width(), window.height());
        const int old_w = g_screen_w.load(), old_h = g_screen_h.load();  // for the open-menu realignment below
        NoteScreenSize(window.width(), window.height());
        if (resized && resize_reinit && reinit) {
          fprintf(stderr, "[window] OGLESInit %dx%d first (ARC_RESIZE_REINIT)\n", window.width(), window.height());
          alive = call(reinit, {static_cast<uint64_t>(window.width()), static_cast<uint64_t>(window.height())});
        }
        if (alive && resized) alive = call(resize, {static_cast<uint64_t>(window.width()),
                              static_cast<uint64_t>(window.height())});
        if (resized) fprintf(stderr, "[window] OGLESResize returned after %lld ms%s\n",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now() - t0)
                                           .count()),
                alive ? "" : " (guest failed)");
        // Relayout the HUD the game's own way (local, 2026-11-30; findings in CODE-MAP "UI menus"). The
        // renderer's resize already hands every menu the new size, but a menu that is showing only re-reads it
        // when it is shown again. With only the HUD up, the HUD handler's own pair re-lays it out: HideHUD
        // (0x12552c4), then its re-show (method 20, vtable +0xa0) -- what the game does around a popup. With any
        // other menu open, nothing is touched: the game re-shows the HUD, laid out for the new size, when that
        // menu closes. The manager is the global at 0x1ae0128; its menus sit at +0x80 + id*8; a menu keeps its
        // provider at +0x28 and its "showing" flag at +0xa5. On by default since run seam1 (three resizes,
        // HUD at the new edges each time); ARC_RESIZE_RELAYOUT=0 turns it off.
        static const bool relayout = [] {
          const char* e = getenv("ARC_RESIZE_RELAYOUT");
          return !(e && *e == '0');
        }();
        if (alive && relayout) {
          auto guest = [&](uint64_t off, std::initializer_list<uint64_t> args) -> bool {
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            int i = 0;
            for (uint64_t a : args) ctx.x[i++] = a;
            EntryCall c{};
            call_guest(ctx.image_base + off, &c);
            if (c.rc != 0) {
              fprintf(stderr, "[window] guest call %#llx failed: rc %d, code %#lx, %s\n",
                      static_cast<unsigned long long>(off), c.rc, c.code, c.trap[0] ? c.trap : "(no trap text)");
              fflush(stderr);
              ReportFrames();
              ReportRegisters(&ctx);
              fflush(stdout);
            }
            return c.rc == 0;
          };
          uint64_t mgr = 0;
          memcpy(&mgr, reinterpret_cast<const void*>(ctx.image_base + 0x1ae0128), 8);
          struct Shown { uint64_t menu, provider; int id; };
          std::vector<Shown> shown;
          for (int id = 0; mgr && id <= 0x9a; ++id) {
            uint64_t menu = 0;
            memcpy(&menu, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            if (!menu || !*reinterpret_cast<const uint8_t*>(menu + 0xa5)) continue;
            shown.push_back({menu, *reinterpret_cast<const uint64_t*>(menu + 0x28),
                             *reinterpret_cast<const int*>(menu + 0x80)});
            fprintf(stderr, "[window] showing: menu %d %#llx provider %#llx\n", id,
                    static_cast<unsigned long long>(menu),
                    static_cast<unsigned long long>(*reinterpret_cast<const uint64_t*>(menu + 0x28)));
          }
          // The HUD family (ids 2, 3, 24, 25, 71, 75) is not re-shown menu by menu: the game re-shows it through
          // its HUD handler (class HUDHandler, method 20 at vtable +0xa0 = 0x1252644), which checks each of those
          // menus' showing flag and shows the hidden ones with their own data -- menu 75 needs its currency data
          // built first, and a bare ShowMenu crashed it. That is the routine the game runs when a popup closes.
          // The handler is the provider the HUD menu (id 2) was shown with, kept at its +0x28.
          auto hud_family = [](int id) { return id == 2 || id == 3 || id == 24 || id == 25 || id == 71 || id == 75; };
          uint64_t handler = 0;
          bool any_hud = false;
          int other = -1;
          // ARC_RELAYOUT_IGNORE=id,id (test runs): menus not counted as "another menu is open".
          static const std::vector<int> ignore_ids = [] {
            std::vector<int> out;
            for (const char* p = getenv("ARC_RELAYOUT_IGNORE"); p && *p;) {
              char* end = nullptr;
              const long v = strtol(p, &end, 10);
              if (end == p) break;
              out.push_back(static_cast<int>(v));
              p = *end ? end + 1 : end;
            }
            return out;
          }();
          // The building panel (menu 19, eMenu_Status: a building's name, job and timer, shown while a building is
          // selected) sits beside the HUD instead of hiding it, so the game never re-lays the HUD out when it closes
          // (Nick, 2026-12-01: maximize or F11 with it up left the panel without its middle, the task list empty
          // and the HUD off the edges until the next resize). The game shows it as ShowMenu(manager, 19, provider,
          // 0, 0, 0) (GameState_BuildingSelected 0x801f30) and keeps the building's data in the menu itself
          // (0xc28c50: +0x4c0, +0x4c8), so it is hidden here, the HUD re-laid out, and it is shown again the same
          // way with the provider it had: built afresh at the new size. ARC_PANEL_RESHOW=0 goes back to deferring.
          static const bool panel_reshow = [] {
            const char* e = getenv("ARC_PANEL_RESHOW");
            return !(e && *e == '0');
          }();
          uint64_t panel_provider = 0;
          bool panel_open = false;
          for (const Shown& s : shown) {
            if (s.id == 2) handler = s.provider;
            if (hud_family(s.id)) any_hud = true;
            else if (panel_reshow && s.id == 19) {
              panel_open = true;
              panel_provider = s.provider;
            } else if (std::find(ignore_ids.begin(), ignore_ids.end(), s.id) == ignore_ids.end()) other = s.id;
          }
          // Run rz4: hiding and re-showing menu 19 from here crashed the next frame -- the state keeps a list of the
          // panel's rows (+0x228 / +0x230) that the hide freed. The game has its own refresh for this: when the
          // state's byte +0x2d5 is set, its update (method 7, 0x805a04) closes any popup (0xbc31a0) and calls the
          // panel builder 0x801f30(state, mode +0x2b4), which hides menu 19, rebuilds the rows and shows it again.
          // So the byte is set here and the game rebuilds the panel at the new size on the next frame.
          bool panel_hidden = false;
          if (other < 0 && panel_open) {  // (the census hides the HUD)
            panel_hidden = mods::RequestBuildingPanelRefresh();  // mods\town.cpp
            fprintf(stderr, "[window] building panel (menu 19): %s\n",
                    panel_hidden ? "refresh requested from its state" : "state not found, left as is");
          }
          // With any other menu up (a popup, the store, a dialog) nothing is touched: the HUD handler keeps the
          // HUD hidden while it is open and re-shows it, freshly laid out, when it closes (run pp1). Hiding and
          // re-showing a popup from here left it invisible and the game stuck behind it (run rl5).
          if (other >= 0) {
            fprintf(stderr, "[window] relayout deferred: menu %d is open; the game re-lays out the HUD when it "
                            "closes\n", other);
            any_hud = false;
          }
          // The task list (menu 3, CustomHUDSidebar, vtable 0x1a09ac8) counts the rows that fit only once: its
          // size method (method 7, 0xc22718) works out (menu height - three main-HUD elements) / tile height - 1
          // into +0x110 and skips that whenever +0x110 is not 0. A phone's screen never changes height; here the
          // count from a 1440-high screen was kept at 1080, the list (anchored bottom left, built upwards) ran
          // to the top of the screen and covered the idle-citizens button (Nick 2026-12-13: fullscreen, F11,
          // window to the 1080p monitor, F11; run resize-twice: the list 881 px high at all three sizes). So
          // the count is cleared and the game counts again when it lays the list out: now, in the re-show
          // below, or when the popup that hides the HUD closes. Not while the list stays up with no re-layout.
          // ARC_SIDEBAR_RECOUNT=0 turns it off.
          static const bool sidebar_recount = [] {
            const char* e = getenv("ARC_SIDEBAR_RECOUNT");
            return !(e && *e == '0');
          }();
          uint64_t recounted_sidebar = 0;  // the list whose count was cleared for the re-show below
          int rows_before = 0;
          if (alive && sidebar_recount && mgr) {
            uint64_t sidebar = 0, vt = 0;
            memcpy(&sidebar, reinterpret_cast<const void*>(mgr + 0x80 + 3 * 8), 8);
            if (sidebar && ReadableHere(reinterpret_cast<const void*>(sidebar), 0x118))
              memcpy(&vt, reinterpret_cast<const void*>(sidebar), 8);
            if (vt == ctx.image_base + 0x1a09ac8) {
              const bool showing = *reinterpret_cast<const uint8_t*>(sidebar + 0xa5) != 0;
              const bool relaid_now = any_hud && handler;
              int rows = 0;
              memcpy(&rows, reinterpret_cast<const void*>(sidebar + 0x110), 4);
              if (rows != 0 && (relaid_now || !showing)) {
                const int zero = 0;
                memcpy(reinterpret_cast<void*>(sidebar + 0x110), &zero, 4);
                if (relaid_now) recounted_sidebar = sidebar, rows_before = rows;
                fprintf(stderr, "[window] task list: row count %d cleared, the game counts again for %dx%d (%s)\n",
                        rows, window.width(), window.height(),
                        relaid_now ? "in the re-show below" : "when the list is next shown");
              } else if (rows != 0) {
                fprintf(stderr, "[window] task list: row count %d kept (the list stays up with no re-layout)\n", rows);
              }
            }
          }
          if (alive && any_hud && handler) {
            // HUDHandler's own hide (0x12552c4, HideHUD: called by the game before minigames, popups and other
            // screens), the pair of its re-show below.
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = handler;
            EntryCall hc{};
            call_guest(ctx.image_base + 0x12552c4, &hc);
            fprintf(stderr, "[window] HUD handler %#llx hide (+0x12552c4): %s\n",
                    static_cast<unsigned long long>(handler), hc.rc == 0 ? "done" : "FAILED");
            if (hc.rc != 0) {
              ReportFrames();
              ReportRegisters(&ctx);
              alive = false;
            }
          }
          if (alive && any_hud && handler) {
            uint64_t vptr = 0, method = 0;
            memcpy(&vptr, reinterpret_cast<const void*>(handler), 8);
            if (vptr) memcpy(&method, reinterpret_cast<const void*>(vptr + 0xa0), 8);
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = handler;
            EntryCall c{};
            if (method) call_guest(method, &c);
            const bool ok = method && c.rc == 0;
            fprintf(stderr, "[window] HUD handler %#llx re-show (+%#llx): %s\n", static_cast<unsigned long long>(handler),
                    static_cast<unsigned long long>(method ? method - ctx.image_base : 0), ok ? "done" : "FAILED");
            if (ok && recounted_sidebar) {
              int rows = 0;
              memcpy(&rows, reinterpret_cast<const void*>(recounted_sidebar + 0x110), 4);
              fprintf(stderr, "[window] task list: %d rows for %dx%d (was %d)%s\n", rows, window.width(),
                      window.height(), rows_before, rows == 0 ? "; not counted yet" : "");
            }
            if (!ok) {
              ReportFrames();
              ReportRegisters(&ctx);
              alive = false;
            }
          }
          // Every other open menu (the store, popups, Daily Challenges, ...) stays open and is realigned in
          // place (local, 2026-11-30; CODE-MAP "UI layout"). The game only places a screen's elements when it
          // builds it, so the port moves them the way the game's own HUD relayout does, a rule fitted and
          // checked against that relayout (tools\uirelayout_check.py, run uirl3: every visible element of
          // four HUD menus within 4 px):
          //   * a hidden BGMenuGraphic on an edge of the old screen (within 8 px) is a screen anchor: its group
          //     -- it and the siblings after it -- shifts by (x / old width, y / old height) x the size change;
          //     an anchor elsewhere, or under an anchored group, is relative and inherits;
          //   * a BGMenuContainer at local 0,0 is transparent (its children move, it does not);
          //   * positions are local to the parent, so each element moves by its target shift minus what its
          //     ancestors already moved; descendants follow their parent.
          // Moves go through the game's SetPosition (0x13fb7f0), z kept. ARC_MENU_REALIGN=0 turns it off.
          static const bool realign = [] {
            const char* e = getenv("ARC_MENU_REALIGN");
            return !(e && *e == '0');
          }();
          if (alive && resized && realign && old_w > 0 && old_h > 0) {
            const uint64_t base = ctx.image_base;
            // The area a menu is laid out on, before, and how much it changes: the window's, but for a menu that is laid
            // out larger and shrunk to fit a small window (mods::SmallWindowScale; set per menu below).
            float was_w = static_cast<float>(old_w), was_h = static_cast<float>(old_h);
            float dw = static_cast<float>(window.width() - old_w), dh = static_cast<float>(window.height() - old_h);
            auto rd8 = [](uint64_t at, uint64_t* v) {
              if (!at || !ReadableHere(reinterpret_cast<const void*>(at), 8)) return false;
              memcpy(v, reinterpret_cast<const void*>(at), 8);
              return true;
            };
            auto rdf = [](uint64_t at) -> float {
              float f = 0;
              if (at && ReadableHere(reinterpret_cast<const void*>(at), 4)) memcpy(&f, reinterpret_cast<const void*>(at), 4);
              return f;
            };
            auto children = [&](uint64_t node, std::vector<uint64_t>* out) {
              uint64_t list = 0, b = 0, e = 0;
              if (!rd8(node + 0xe0, &list) || !list || !rd8(list, &b) || !rd8(list + 8, &e)) return;
              if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return;
              for (uint64_t p = b; p < e; p += 8) {
                uint64_t child = 0, cvt = 0;
                if (!rd8(p, &child) || !rd8(child, &cvt)) { out->clear(); return; }
                if (cvt < base + 0x1900000 || cvt > base + 0x1b10000) { out->clear(); return; }
                out->push_back(child);
              }
            };
            long moved = 0, failed = 0;
            auto set_pos = [&](uint64_t el, float x, float y, float z) {
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = el;
              arc_s_w(&ctx, 0, x);
              arc_s_w(&ctx, 1, y);
              arc_s_w(&ctx, 2, z);
              EntryCall c{};
              call_guest(base + 0x13fb7f0, &c);
              if (c.rc == 0) ++moved; else ++failed;
            };
            // node: the container whose children are placed; pabs: its absolute old position; pT / panch: the
            // target shift and "anchored" of the path; pacc: the shift its ancestors (and it) already received.
            std::function<void(uint64_t, float, float, float, float, bool, float, float, int)> place =
                [&](uint64_t node, float pax, float pay, float pTx, float pTy, bool panch, float paccx, float paccy,
                    int depth) {
                  if (depth > 32) return;
                  std::vector<uint64_t> kids;
                  children(node, &kids);
                  float sTx = pTx, sTy = pTy;
                  bool sanch = panch;
                  for (uint64_t c : kids) {
                    uint64_t vt = 0;
                    rd8(c, &vt);
                    const float x = rdf(c + 0x14), y = rdf(c + 0x24), z = rdf(c + 0x34);
                    const float ax = pax + x, ay = pay + y;
                    const bool hidden = ReadableHere(reinterpret_cast<const void*>(c + 0xd1), 1) &&
                                        *reinterpret_cast<const uint8_t*>(c + 0xd1) == 0;
                    // Per axis: near the start edge 0, near the far edge 1, near the centre line 0.5 (centred
                    // popups), otherwise the raw ratio. A screen anchor has at least one recognised axis.
                    auto axis = [](float a, float size, float* f) {
                      if (a <= 8) { *f = 0; return true; }
                      if (a >= size - 8) { *f = 1; return true; }
                      // 3 %: the welcome popup's centre anchor is 2.8 % off the line, its relative anchor 5.1 %.
                      if (std::fabs(a - size / 2) <= size * 0.03f) { *f = 0.5f; return true; }
                      *f = a / size;
                      return false;
                    };
                    float fx = 0, fy = 0;
                    const bool kx = axis(ax, was_w, &fx);
                    const bool ky = axis(ay, was_h, &fy);
                    // A nested anchor re-anchors only on a screen corner (the store's corner buttons under its
                    // centred frame); other nested anchors are relative and inherit. Targets in whole pixels, so
                    // children are not nudged by rounding at each level.
                    const bool corner = kx && ky && (fx == 0 || fx == 1) && (fy == 0 || fy == 1);
                    if (vt == base + 0x1a51a80 && hidden && ((!panch && (kx || ky)) || (panch && corner))) {
                      sTx = std::round(fx * dw);
                      sTy = std::round(fy * dh);
                      sanch = true;
                    }
                    const bool transparent = vt == base + 0x1a51c48 && x == 0 && y == 0;
                    const float lx = transparent ? 0 : sTx - paccx, ly = transparent ? 0 : sTy - paccy;
                    const int rx = static_cast<int>(lx >= 0 ? lx + 0.5f : lx - 0.5f);
                    const int ry = static_cast<int>(ly >= 0 ? ly + 0.5f : ly - 0.5f);
                    if (rx || ry) {
                      set_pos(c, x + rx, y + ry, z);
                      // A mirrored picture keeps its place plus its size (it is drawn back from there), and the game
                      // adds that at every placing: a popup's right and bottom corners ended up 12 pixels outside
                      // its frame (2026-12-17). What was added is taken off again.
                      const float ox = rdf(c + 0x14) - (x + rx), oy = rdf(c + 0x24) - (y + ry);
                      if (std::fabs(ox) > 0.5f || std::fabs(oy) > 0.5f) set_pos(c, x + rx - ox, y + ry - oy, z);
                    }
                    place(c, ax, ay, sTx, sTy, sanch, paccx + rx, paccy + ry, depth + 1);
                  }
                };
            uint64_t mgr = 0;
            rd8(base + 0x1ae0128, &mgr);
            for (const Shown& s : shown) {
              if (hud_family(s.id)) continue;  // the HUD is re-laid out by the game (above, or when menus close)
              if (panel_hidden && s.id == 19) continue;  // the game rebuilds the building panel next frame
              if (s.id == 19 && mods::JobListResized()) {  // and a character's job list (mods\joblist.cpp)
                fprintf(stderr, "[window] job list (menu 19): the game builds it again\n");
                continue;
              }
              // The store (CustomStoreMenus, vtable 0x1a08098) draws its card pages from code, which this rule
              // cannot move (the strip spilled out of the frame). The game re-lays the whole store out on every
              // tab switch with its page-open routine 0xc00400(store, page id +0x2e0, page data +0x2f8): close
              // the page (0xc00638), rebuild its card list, ShowMenu(91) -- sizing and build at the current
              // screen size. Resize does the same with the page already open; the page starts at its first card
              // again, as after a tab switch. ARC_STORE_REBUILD=0 falls back to the realignment.
              static const bool store_rebuild = [] {
                const char* e = getenv("ARC_STORE_REBUILD");
                return !(e && *e == '0');
              }();
              uint64_t mvt = 0, page = 0, page_data = 0;
              // Preferred: show_category with the first visible card kept (store_show, delta 0), the game's tab
              // switch entry, which calls the page-open routine itself; the page stays where it was scrolled.
              bool reshown = false;
              if (store_rebuild && rd8(s.menu, &mvt) && mvt == base + 0x1a08098) {
                if (!mods::StoreReshow(s.menu, &reshown)) {  // mods\store.cpp
                  ReportFrames();
                  ReportRegisters(&ctx);
                  alive = false;
                  break;
                }
                if (reshown) continue;
              }
              if (store_rebuild && mvt == base + 0x1a08098 && rd8(s.menu + 0x2e0, &page) &&
                  rd8(s.menu + 0x2f8, &page_data) && page_data) {
                ctx.sp = stack_top;
                memset(ctx.x, 0, sizeof(ctx.x));
                ctx.x[0] = s.menu;
                ctx.x[1] = page;
                ctx.x[2] = page_data;
                EntryCall sc{};
                call_guest(base + 0xc00400, &sc);
                fprintf(stderr, "[window] store menu %d re-laid out by its page-open routine (+0xc00400, page %#llx): %s\n",
                        s.id, static_cast<unsigned long long>(page), sc.rc == 0 ? "done" : "FAILED");
                if (sc.rc != 0) {
                  ReportFrames();
                  ReportRegisters(&ctx);
                  alive = false;
                  break;
                }
                continue;
              }
              uint64_t root = 0;
              if (!rd8(s.menu + 0x10, &root) || !root) continue;
              const long before = moved;
              const float fit0 = mods::SmallWindowScale(s.id, old_w, old_h);
              const float fit1 = mods::SmallWindowScale(s.id, window.width(), window.height());
              was_w = fit0 * static_cast<float>(old_w);
              was_h = fit0 * static_cast<float>(old_h);
              dw = fit1 * static_cast<float>(window.width()) - was_w;
              dh = fit1 * static_cast<float>(window.height()) - was_h;
              place(root, rdf(root + 0x14), rdf(root + 0x24), 0, 0, false, 0, 0, 0);
              mods::StretchMenuBackground(s.id, root, (was_w + dw) / was_w, (was_h + dh) / was_h);
              if (fit0 != fit1) {  // the root's matrix, as 0x1293354 writes it: x scale at +0x8, y scale at +0x1c
                const float shrink = 1.0f / fit1;
                memcpy(reinterpret_cast<void*>(root + 0x8), &shrink, 4);
                memcpy(reinterpret_cast<void*>(root + 0x1c), &shrink, 4);
              }
              fprintf(stderr, "[window] realigned open menu %d in place: %ld elements moved%s\n", s.id, moved - before,
                      failed ? " (some moves FAILED)" : "");
            }
          }
        }
        fflush(stderr);
      }
      // The game mods' frame (androidrecomp\mods\mods.cpp: the Kwik-E-Mart wait cut, the store's wheel, zoom limits,
      // wheel zoom, zoom memory, key panning, the town's lists for the wheel). In: this frame's wheel notches and
      // pan keys (a test's pan= when no key is held). Out: the window's wheel mode for the next frame's events.
      {
        mods::FrameIn in;
        in.frame = frames;
        in.zoom_notches = window.TakeZoomNotches();
        in.store_notches = window.TakeStoreNotches();
        in.store_x = window.StoreWheelX();
        window.PanKeys(&in.pan_x, &in.pan_y);
        if (!in.pan_x && !in.pan_y) {
          in.pan_x = g_script_pan_dx;
          in.pan_y = g_script_pan_dy;
        }
        if (g_script_hover_x >= 0) in.mouse_x = g_script_hover_x, in.mouse_y = g_script_hover_y;
        else if (!window.MouseOver(&in.mouse_x, &in.mouse_y)) in.mouse_x = in.mouse_y = -1;
        mods::FrameOut out;
        if (alive && !mods::Frame(in, &out)) alive = false;
        window.SetWheelZoom(out.town);
        window.SetWheelSideways(out.friend_map);
        window.SetWheelScrollAreas(out.scroll_areas);
        window.SetWheelStore(out.store_open);
        window.SetZoomLimit(out.zoom_limit);
      }
      // The game's keyboard (local, 2026-12-01; CODE-MAP "Text entry"): the JNI layer notes ScorpioJNI.showKeyboard;
      // the window then collects typing, and each change goes to the game the way Android's text field sends it,
      // through the native ScorpioJNI.setText(env, class, String). Only the length is logged (it may be an email).
      //
      // Live typing (Nick, 2026-12-01: the text vanished on a click, and only some keys stuck). One setText ends
      // the edit in the game: the callback 0x12c8760 copies the text into the field recorded at 0x1afb648, and the
      // field's next update (0x12c8668) takes it, turns editing off (its label shows again) and clears 0x1afb648, so
      // a second setText went nowhere. A phone sends it once, when Android's own text box (which shows the typing)
      // closes. The port has no such box, so it sends every change, each time first putting the same field back
      // in 0x1afb648, as the game's open routine 0x12c86ec does: the field shows the text so far after every key.
      // The field object is recorded when the game opens the keyboard. ARC_KEYBOARD_ONCE=1 sends the text only
      // when typing ends (Enter, Escape or a click), the phone's way, and the field stays blank while typing.
      {
        static const uint64_t set_text = g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_setText");
        static const bool once = getenv("ARC_KEYBOARD_ONCE") != nullptr;
        static uint64_t field = 0;
        auto* const current_field = reinterpret_cast<volatile uint64_t*>(ctx.image_base + 0x1afb648);
        static std::string pending;
        static bool have_pending = false;
        static std::string latest;  // the field's text as it stands (what Android's text box would hand back)
        // A field that is rebuilt while it is typed into (2026-12-14, Nick's game: a fault in the text callback
        // 0x12c8760 after two keys in the Friends menu's Add Friend box). That menu shows itself again (ShowMenu 76)
        // whenever its box hands over text, which destroys the box and its keyboard object; the next key then
        // re-armed the dead object and setText locked its mutex, null by then. A phone never meets this: it sends the
        // text once. So the box is remembered by its element id (the text widget, vtable 0x1a52058, holds its
        // keyboard at +0x170 and gives the keyboard a pointer to its own +0x118 at keyboard +8; id at +0x90), and
        // when the keyboard object is no longer one (its vtable 0x1a42df0 is gone after the destructor), the shown
        // menus are searched for the text widget with that id and typing carries on with its keyboard. If there is
        // none, nothing is sent and typing ends.
        static int32_t field_id = 0;
        static bool field_has_id = false;
        // Once a box has been rebuilt under the typing, its menu treats every hand-over as a finished entry (the
        // Find More Friends search runs on each one), so the rest of that typing is held and handed over once, when
        // typing ends: the phone's way.
        static bool field_deferred = false;
        auto kb_rd8 = [](uint64_t at) -> uint64_t {
          uint64_t v = 0;
          if (at && ReadableHere(reinterpret_cast<const void*>(at), 8)) memcpy(&v, reinterpret_cast<const void*>(at), 8);
          return v;
        };
        auto kb_alive = [&](uint64_t kb) { return kb && kb_rd8(kb) == ctx.image_base + 0x1a42df0; };
        auto kb_widget_of = [&](uint64_t kb) -> uint64_t {
          const uint64_t listener = kb_rd8(kb + 8);
          const uint64_t widget = listener > 0x118 ? listener - 0x118 : 0;
          return widget && kb_rd8(widget) == ctx.image_base + 0x1a52058 && kb_rd8(widget + 0x170) == kb ? widget : 0;
        };
        auto kb_find = [&](int32_t id) -> uint64_t {
          const uint64_t base = ctx.image_base;
          const uint64_t mgr = kb_rd8(base + 0x1ae0128);
          uint64_t found = 0;
          int visited = 0;
          std::function<void(uint64_t, int)> walk = [&](uint64_t node, int depth) {
            if (!node || found || depth > 24 || ++visited > 6000) return;
            const uint64_t vt = kb_rd8(node);
            if (vt < base + 0x1900000 || vt > base + 0x1b10000) return;
            if (vt == base + 0x1a52058 && static_cast<int32_t>(kb_rd8(node + 0x90)) == id) {
              const uint64_t kb = kb_rd8(node + 0x170);
              if (kb_alive(kb)) { found = kb; return; }
            }
            auto children_at = [&](uint64_t list) -> bool {
              const uint64_t b = kb_rd8(list), e = kb_rd8(list + 8);
              if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return false;
              for (uint64_t q = b; q < e; q += 8) walk(kb_rd8(q), depth + 1);
              return true;
            };
            const uint64_t list = kb_rd8(node + 0xe0);
            if (list && children_at(list)) return;
            const uint64_t holder = kb_rd8(node + 0x138);
            if (holder && kb_rd8(holder + 0xe0)) children_at(kb_rd8(holder + 0xe0));
          };
          if (!mgr) return 0;
          for (int mid = 0; mid <= 0x9a && !found; ++mid) {
            const uint64_t menu = kb_rd8(mgr + 0x80 + mid * 8);
            if (!menu || !ReadableHere(reinterpret_cast<const void*>(menu + 0xa5), 1) ||
                *reinterpret_cast<const uint8_t*>(menu + 0xa5) != 1)
              continue;
            walk(kb_rd8(menu + 0x10), 0);
          }
          return found;
        };
        std::string initial;
        if (arc::ShimTakeKeyboardRequest(&initial)) {
          window.StartTextEntry(initial);
          field = *current_field;
          const uint64_t widget = kb_alive(field) ? kb_widget_of(field) : 0;
          field_has_id = widget != 0;
          field_deferred = false;
          field_id = widget ? static_cast<int32_t>(kb_rd8(widget + 0x90)) : 0;
          have_pending = false;
          latest = initial;
          // Show the current text again at once (the game hid its label when it opened the keyboard).
          if (!once && field && !initial.empty()) { pending = initial; have_pending = true; }
        }
        std::string text;
        if (window.TakeTextChanged(&text)) { pending = text; have_pending = true; latest = text; }
        const bool ended = window.TakeTextEnded();
        // Ended with the game still waiting for this field's text (2026-12-11, Nick in the sandbox: the Create
        // Account email field opened, a click ended typing before a key, and the field then ignored taps). The game
        // keeps the field open (0x1afb648 set) until a setText arrives; Android always sends one when its text box
        // closes, typed into or not. So the text as it stands is sent once now.
        if (ended) {
          const bool waiting = field && *current_field == field;
          fprintf(stderr, "[keyboard] frame %ld: typing ended; the game %s for this field's text%s\n", frames,
                  waiting ? "still waits" : "is not waiting", have_pending ? " (a change is about to be sent)" : "");
          if (waiting && !have_pending) { pending = latest; have_pending = true; }
        }
        // The box was rebuilt since the last key: carry on with the new one, or stop.
        if (field && !kb_alive(field) && (have_pending || ended)) {
          const uint64_t again = field_has_id ? kb_find(field_id) : 0;
          fprintf(stderr, "[keyboard] frame %ld: the field's keyboard object is gone (the menu was rebuilt); %s\n", frames,
                  again ? "the rest goes to the rebuilt field when typing ends" : "no rebuilt field found, typing ends, nothing sent");
          if (*current_field == field) *current_field = 0;
          field = again;
          if (again) field_deferred = true;
          if (!again) {
            have_pending = false;
            if (!ended) window.TypeEnter();
          }
        }
        if (alive && set_text && have_pending && field == 0 && *current_field != 0 && !kb_alive(*current_field)) {
          // Never hand text to an object that is not a keyboard.
          fprintf(stderr, "[keyboard] frame %ld: the game's open field is not a keyboard object; nothing sent\n", frames);
          *current_field = 0;
          have_pending = false;
        }
        if (alive && set_text && have_pending && (!(once || field_deferred) || ended)) {
          if (field && *current_field == 0) {
            // The game finished the last one: re-arm the way its open routine 0x12c86ec does, by recording the
            // keyboard object again and calling 0x14276c0(keyboard, 1), the "editing began" step that tells the
            // text widget to take text from it again.
            *current_field = field;
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = field;
            ctx.x[1] = 1;
            EntryCall ec{};
            call_guest(ctx.image_base + 0x14276c0, &ec);
            if (ec.rc != 0) {
              fprintf(stderr, "[keyboard] re-arming the field FAILED\n");
              alive = false;
            }
          }
          text = pending;
          have_pending = false;
          alive = call(set_text, {arc_jni_string(text.c_str())});
          fprintf(stderr, "[keyboard] text handed to the game (%zu characters)%s\n", text.size(), alive ? "" : ": FAILED");
        }
        if (ended) field = 0;
      }
      // The game's picker (local, 2026-12-11; CODE-MAP "Text entry"): Create Account's Month and Year are pickers.
      // The JNI layer notes ScorpioJNI.showPicker; the window shows the choices; the chosen index goes back through
      // the native ScorpioJNI.updatePickerSelection(env, class, int), as Android's BGActivity.hidePicker sends it.
      {
        static const uint64_t update_picker = g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_updatePickerSelection");
        std::string title;
        std::vector<std::string> choices;
        int chosen = 0;
        if (arc::ShimTakePickerRequest(&title, &choices, &chosen)) window.StartPicker(title, choices, chosen);
        int index = 0;
        if (window.TakePickerDone(&index) && alive) {
          if (update_picker) {
            alive = call(update_picker, {static_cast<uint64_t>(static_cast<uint32_t>(index))});
            fprintf(stderr, "[picker] choice %d handed to the game%s\n", index, alive ? "" : ": FAILED");
          } else {
            fprintf(stderr, "[picker] the game has no updatePickerSelection: choice %d dropped\n", index);
          }
        }
      }
      // Storage permission (local, 2026-12-13; Nick: the portrait button hung the game; shim.h): answered yes through
      // the game's own native callback, which stores 1 (granted) in 0x1ae31f8 for the screenshot state (0x800568).
      if (arc::ShimTakeStoragePermissionRequest() && alive) {
        static const uint64_t permission_result =
            g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_WriteExternalStoragePermissionResult");
        if (permission_result) {
          alive = call(permission_result, {1});
          fprintf(stderr, "[permission] storage permission granted%s\n", alive ? "" : ": FAILED");
        } else {
          fprintf(stderr, "[permission] the game has no WriteExternalStoragePermissionResult\n");
        }
      }
      // The portrait's Save (local, 2026-12-13; shim.h): Android's share sheet becomes a copy of the picture in
      // Pictures\Tapped Out Untapped (ARC_PORTRAIT_DIR in tests), named by the time it was saved; then the game's own
      // ShareImageActivityResult(1), or 0 when it could not be copied (the game shows its error tip).
      {
        std::string guest;
        if (arc::ShimTakeShareImage(&guest) && alive) {
          std::filesystem::path dir;
          if (const char* d = getenv("ARC_PORTRAIT_DIR")) {
            dir = std::filesystem::u8path(d);
          } else {
#if defined(_WIN32)
            PWSTR pics = nullptr;
            if (SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics) == S_OK)
              dir = std::filesystem::path(pics) / L"Tapped Out Untapped";
            CoTaskMemFree(pics);
#endif
          }
          bool copied = false;
          std::filesystem::path out;
          std::vector<unsigned char> bytes;
          if (FILE* in = guest.empty() ? nullptr : arc::ShimFopenGuest(guest.c_str(), "rb")) {
            unsigned char buf[65536];
            for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
            fclose(in);
          }
          std::error_code ec;
          if (!bytes.empty() && !dir.empty() && (std::filesystem::create_directories(dir, ec), !ec || std::filesystem::is_directory(dir))) {
            const time_t now = time(nullptr);
            tm local{};
            localtime_s(&local, &now);
            char name[64];
            strftime(name, sizeof name, "Springfield %Y-%m-%d %H-%M-%S", &local);
            out = dir / (std::string(name) + ".png");
            for (int i = 2; std::filesystem::exists(out) && i < 100; ++i)
              out = dir / (std::string(name) + " (" + std::to_string(i) + ").png");
            if (FILE* f = _wfopen(out.wstring().c_str(), L"wb")) {
              copied = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
              copied = fclose(f) == 0 && copied;
            }
          }
          fprintf(stderr, "[portrait] picture of %zu bytes %s %s\n", bytes.size(), copied ? "saved to" : "NOT saved",
                  copied ? out.u8string().c_str() : (dir.empty() ? "(no folder)" : dir.u8string().c_str()));
          static const uint64_t share_result = g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_ShareImageActivityResult");
          if (share_result) {
            alive = call(share_result, {copied ? 1u : 0u});
            fprintf(stderr, "[portrait] ShareImageActivityResult(%d)%s\n", copied ? 1 : 0, alive ? "" : ": FAILED");
          }
        }
      }
      // Login probe (local, 2026-12-01; ARC_NEXUS_PROBE=1). Project Springfield logins end in "Error Blank Mayhem
      // Id" with NA [ NO ]: the game's check 0xd73ed4(type 1) did not find "NUCLEUS" among the Nexus service's
      // logged-in authenticators, although Nimble logged NUCLEUS as logged in. Every 60 frames this asks the same
      // questions directly and prints the answers when they change: the check's result, and the names in
      // getLoggedInAuthenticators() (NimbleCppNexusService::getService, then its virtual at +8, as 0xd73ed4 does).
      // Only type names and counts are printed, no ids or tokens.
      {
        static const bool probe = [] {
          const char* e = getenv("ARC_NEXUS_PROBE");
          return e && *e && *e != '0';
        }();
        static const uint64_t get_service =
            probe ? g_image.Lookup("_ZN2EA6Nimble5Nexus21NimbleCppNexusService10getServiceEv") : 0;
        static std::string last;
        if (probe && alive && get_service && frames % 60 == 0) {
          std::string now;
          alignas(16) uint64_t service_ref[2] = {0, 0};
          alignas(16) uint64_t names[4] = {0, 0, 0, 0};
          ctx.sp = stack_top;
          memset(ctx.x, 0, sizeof(ctx.x));
          ctx.x[8] = reinterpret_cast<uint64_t>(service_ref);
          EntryCall ec{};
          call_guest(get_service, &ec);
          const uint64_t service = service_ref[0];
          if (ec.rc == 0 && service && ReadableHere(reinterpret_cast<const void*>(service), 8)) {
            const uint64_t vtable = *reinterpret_cast<const uint64_t*>(service);
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = service;
            ctx.x[8] = reinterpret_cast<uint64_t>(names);
            EntryCall e2{};
            call_guest(*reinterpret_cast<const uint64_t*>(vtable + 8), &e2);
            if (e2.rc == 0) {
              // libc++ std::set<std::string>: {begin node, root (the end node's left), size}; a node is left, right,
              // parent, colour, then the string (short form: first byte is size * 2, text from the next byte).
              char head[64];
              snprintf(head, sizeof head, "authenticators %llu:", static_cast<unsigned long long>(names[2]));
              now = head;
              std::vector<uint64_t> stack;
              if (names[1]) stack.push_back(names[1]);
              int guard = 0;
              while (!stack.empty() && guard++ < 32) {
                const uint64_t n = stack.back();
                stack.pop_back();
                if (!ReadableHere(reinterpret_cast<const void*>(n), 0x38)) { now += " (unreadable node)"; break; }
                const auto* node = reinterpret_cast<const uint64_t*>(n);
                if (node[0]) stack.push_back(node[0]);
                if (node[1]) stack.push_back(node[1]);
                const auto* s = reinterpret_cast<const uint8_t*>(n + 0x20);
                std::string name;
                if (s[0] & 1) {
                  const uint64_t len = *reinterpret_cast<const uint64_t*>(n + 0x28);
                  const uint64_t ptr = *reinterpret_cast<const uint64_t*>(n + 0x30);
                  if (len < 64 && ReadableHere(reinterpret_cast<const void*>(ptr), len))
                    name.assign(reinterpret_cast<const char*>(ptr), len);
                } else {
                  name.assign(reinterpret_cast<const char*>(s + 1), s[0] >> 1);
                }
                now += " [" + name + "]";
              }
            } else {
              now = "getLoggedInAuthenticators failed";
            }
          } else {
            now = "no Nexus service";
          }
          // The game's own check, as RequestMayhemIDTask calls it.
          ctx.sp = stack_top;
          memset(ctx.x, 0, sizeof(ctx.x));
          ctx.x[1] = 1;
          EntryCall e3{};
          call_guest(ctx.image_base + 0xd73ed4, &e3);
          now += e3.rc == 0 ? ((ctx.x[0] & 1) ? "; game check NUCLEUS: yes" : "; game check NUCLEUS: no")
                            : "; game check failed";
          if (now != last) {
            fprintf(stderr, "[nexus] frame %ld: %s\n", frames, now.c_str());
            last = now;
          }
        }
      }
      // ARC_MOUSE_UI=1 (local, 2026-12-02, proof of concept; Nick: "remove the touch stuff entirely, mouse direct to
      // ui"). A mouse click on a game button skips the touch layer: the button under the cursor is found in the
      // showing menus' element trees, and the button's own press (BGMenuButton method 21, 0x13ff4c8) runs on mouse
      // down and its own release (method 23, 0x13ff570: checks it is enabled, then calls its callback +0x148, which
      // reaches the press dispatcher 0x127e3c0) on mouse up over it. Its move method (22, 0x13ff518), which lets go
      // of the button once the finger strays more than +0x160 pixels, is never called, so mouse jitter cannot cancel
      // a click. Moving more than kDrag pixels while holding a button cancels it (method 24, 0x13ff5dc) and becomes
      // an ordinary touch drag from the press point, so lists still scroll. A click on anything that is not a button
      // (the town, buildings, characters) is dropped; a drag there still goes through touch (see touch_clicks below).
      // CODE-MAP "Mouse straight to the UI".
      // Read each time (2026-12-03): the F1 panel's Desktop mouse mode switches it while the game runs. The panel
      // holds every click while it is open, so no press is in flight when it changes.
      const bool mouse_ui = [] { const char* v = arc::LiveSetting("ARC_MOUSE_UI"); return v && *v == '1'; }();
      struct MouseUi {
        uint64_t button = 0;  // the button held by the mouse, 0 when none
        uint64_t twin = 0;    // a second button of the same screen lying exactly under it, pressed with it
        int down_x = 0, down_y = 0;
        bool drag = false;    // the click became a touch drag: pass the rest through until the button goes up
        bool store = false;   // the drag is the store's rows or scrollbar (mods::StoreDragStart): no touch
        bool miss = false;    // a press held back from touch: left on no button, or any right press
        bool away = false;    // ... and it is outside the open dialog: the click closes that (dialog_box)
        bool pan = false;     // ... and it is the right button: moving more than kDrag becomes a touch drag (a pan)
        bool list = false;    // the held button is in a popup or other non-HUD menu (kept for logging and later use)
        std::chrono::steady_clock::time_point down_t{};  // when the held-back press went down
        bool still = false;   // a left hold became a touch press: jiggle within kDrag of the press is kept from the game
        long down_frame = 0;
      };
      // Holding to move things (2026-12-02, Nick: "i just need to bring back click-hold to move a building/decoration"
      // and "right click a building start moving it (left click details, right click move)"). The game's own tap and
      // hold enters rearrange mode with the object under the finger after gamescripts settings.xml
      // MultiSelectRearrangeMode HoldTimeToEnterMultiSelect = 1.0 s (its wheel shows from 0.5 s). A left press held
      // still for kHoldMs becomes a real touch press at the press point, so the game's hold runs its own way and a
      // drag after it moves the object; a quicker click is still the one-frame tap. A right click (no drag) on no
      // button is the same hold made instant (Nick: "i want right click on a building to be instant, no hold"): the
      // game's hold time (float +0x5fc of the settings object at image_base + 0x1ae3f48, read from that setting in
      // 0xfc030c) is set to 0.01 s, a touch press goes in, and after kRightFrames frames the press is let go and the
      // hold time put back.
      struct SynthHold {
        bool on = false;
        int x = 0, y = 0;
        long until = 0;       // frame at which the press is let go
        uint64_t at = 0;      // where the hold time was changed, 0 when it was not
        float saved = 0;
      };
      static SynthHold synth;
      constexpr int kHoldMs = 150;
      static const int kRightFrames = [] { const char* v = getenv("ARC_RIGHT_HOLD_FRAMES"); return v ? atoi(v) : 6; }();
      auto synth_end = [&](const char* why) {
        if (!synth.on) return;
        synth.on = false;
        fprintf(stderr, "[mouseui] frame %ld right-click hold ends (%s): release at %d,%d\n", frames, why, synth.x, synth.y);
        alive = call(released, {static_cast<uint32_t>(synth.x), static_cast<uint32_t>(synth.y), 0});
        if (synth.at) memcpy(reinterpret_cast<void*>(synth.at), &synth.saved, 4);
        synth.at = 0;
      };
      // A plain left click on no button (town ground, buildings, characters) reaches the game as one whole touch tap
      // on release, so buildings and characters are selected the game's way (2026-12-02). A left or right drag (more
      // than kDrag pixels) anywhere becomes a touch drag from where it was pressed, so the town pans; a right click
      // without a drag is dropped. History, all 2026-12-02: left clicks on no button were first dropped so the new
      // indicator click boxes could be tested, and left drags moved nothing ("right click drag pans"); Nick brought
      // left drag panning back ("need to bring that back feels wrong"). ARC_MOUSE_TOUCH_CLICKS=1 passes every left
      // press, move and release on no button straight to touch, as before any of this.
      static const bool touch_clicks = [] { const char* v = getenv("ARC_MOUSE_TOUCH_CLICKS"); return v && *v == '1'; }();
      static MouseUi mui;
      constexpr int kDrag = 8;
      // Click slop (local, 2026-12-02, Nick: "it's hard to actually click on any task because it interprets any jitter
      // too easily as a drag"; his log: taps on the quest list at x 70 to 120 became "left drag" pans). In the first
      // kSlopMs of a press, moving up to kSlop pixels is still a click; after that, or further, past kDrag is a drag.
      // ARC_CLICK_SLOP / ARC_CLICK_SLOP_MS change them.
      static const int kSlop = [] { const char* v = getenv("ARC_CLICK_SLOP"); return v ? atoi(v) : 24; }();
      static const int kSlopMs = [] { const char* v = getenv("ARC_CLICK_SLOP_MS"); return v ? atoi(v) : 250; }();
      auto drag_past = [&](int x, int y, int* dist, long long* ms) {
        *dist = std::max(std::abs(x - mui.down_x), std::abs(y - mui.down_y));
        *ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - mui.down_t).count();
        if (*dist <= kDrag) return false;
        return !(*ms < kSlopMs && *dist <= kSlop);
      };
      auto ui_guest = [&](uint64_t addr, std::initializer_list<uint64_t> args) -> bool {
        ctx.sp = stack_top;
        memset(ctx.x, 0, sizeof(ctx.x));
        int i = 0;
        for (uint64_t v : args) ctx.x[i++] = v;
        EntryCall c{};
        call_guest(addr, &c);
        return c.rc == 0;
      };
      auto ui_rd8 = [](uint64_t at) -> uint64_t {
        uint64_t v = 0;
        if (at && ReadableHere(reinterpret_cast<const void*>(at), 8)) memcpy(&v, reinterpret_cast<const void*>(at), 8);
        return v;
      };
      auto ui_rdf = [](uint64_t at) -> float {
        float f = 0;
        if (at && ReadableHere(reinterpret_cast<const void*>(at), 4)) memcpy(&f, reinterpret_cast<const void*>(at), 4);
        return f;
      };
      auto ui_rd4 = [](uint64_t at) -> int32_t {
        int32_t v = 0;
        if (at && ReadableHere(reinterpret_cast<const void*>(at), 4)) memcpy(&v, reinterpret_cast<const void*>(at), 4);
        return v;
      };
      auto ui_rdb = [](uint64_t at) -> int {
        return at && ReadableHere(reinterpret_cast<const void*>(at), 1) ? *reinterpret_cast<const uint8_t*>(at) : -1;
      };
      // The topmost drawable button with a callback under (px, py) in window pixels, or 0. A button's box is
      // (0, 0) to (+0xb8, +0xbc) through its own 2D transform (+0x8 a, +0xc b, +0x14 tx; +0x18 c, +0x1c d, +0x24 ty),
      // as its bounds method 12 (0x13fb924) computes it, composed with every parent's (the render walk pushes each
      // element's matrix, 0x13de0e4). Hits in a popup or other non-HUD menu win over the HUD's; within one menu
      // the last in drawing order wins. verbose logs every hit.
      struct UiBox { int menu; int id; float x0, y0, x1, y1; };
      int last_hit_menu = -1;       // the screen the last button_at hit is in
      bool last_hit_popup = false;  // the last button_at hit is in a non-HUD menu (popup, store): a drag may scroll it
      // Two buttons of one screen with the same box: the game's touch presses both (edit mode's monorail pieces, screen
      // 114: the piece's button and one over it; a touch logged SelectButton and SelectedButton, the click only the
      // upper one, which picks nothing. GitHub issue 4, 2026-12-22). The lower one of the last button_at hit, or 0.
      uint64_t last_hit_twin = 0;
      auto button_at = [&](int px, int py, bool verbose, std::vector<UiBox>* all = nullptr) -> uint64_t {
        const uint64_t base = ctx.image_base;
        const uint64_t mgr = ui_rd8(base + 0x1ae0128);
        if (!mgr) return 0;
        struct Affine { float a, b, c, d, tx, ty; };
        struct Clip { float x0, y0, x1, y1; };  // window pixels; a scrolling list's own area (see below)
        uint64_t best = 0, twin = 0;
        bool best_popup = false;
        int visited = 0, best_menu = -1;
        float best_box[4] = {};
        std::function<void(uint64_t, const Affine&, int, int, const Clip&)> walk =
            [&](uint64_t node, const Affine& P, int depth, int menu_id, const Clip& C) {
          if (!node || depth > 24 || ++visited > 6000) return;
          const uint64_t vt = ui_rd8(node);
          if (vt < base + 0x1900000 || vt > base + 0x1b10000) return;
          // A floating indicator (IndicatorItem and its two subclasses): left to the indicator search below, which
          // uses its click box. Its controller sometimes sits under HUD menu 2, where this walk found its button with
          // the game's full 290 x 312 box (Nick's game, 2026-12-02 frame 1946).
          if (vt == base + 0x1a425d0 || vt == base + 0x1a426a0 || vt == base + 0x1a42770) return;
          // Not drawn: neither it nor its children can be clicked. Not for a menu's root container (depth 0): its
          // byte reads 0 for a while after a popup closes although the menu is on screen and takes touches (runs
          // mui1 / mui2); whether a menu shows is its own +0xa5, checked before the walk.
          if (depth > 0 && ui_rdb(node + 0xd1) != 1) return;
          const Affine L{ui_rdf(node + 0x8), ui_rdf(node + 0xc), ui_rdf(node + 0x18), ui_rdf(node + 0x1c),
                         ui_rdf(node + 0x14), ui_rdf(node + 0x24)};
          const Affine W{P.a * L.a + P.b * L.c, P.a * L.b + P.b * L.d, P.c * L.a + P.d * L.c, P.c * L.b + P.d * L.d,
                         P.a * L.tx + P.b * L.ty + P.tx, P.c * L.tx + P.d * L.ty + P.ty};
          const uint32_t flags = static_cast<uint32_t>(ui_rd4(node + 0xb0));
          if ((flags & 0x24) == 0x24 && ui_rd8(node + 0x148)) {
            const float w = static_cast<float>(ui_rd4(node + 0xb8)), h = static_cast<float>(ui_rd4(node + 0xbc));
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            const float cx[4] = {0, w, 0, w}, cy[4] = {0, 0, h, h};
            for (int k = 0; k < 4; ++k) {
              const float sx = W.a * cx[k] + W.b * cy[k] + W.tx, sy = W.c * cx[k] + W.d * cy[k] + W.ty;
              x0 = std::min(x0, sx); x1 = std::max(x1, sx); y0 = std::min(y0, sy); y1 = std::max(y1, sy);
            }
            const bool shown = x0 < C.x1 && x1 > C.x0 && y0 < C.y1 && y1 > C.y0;
            if (all && w > 0 && h > 0 && shown) all->push_back({menu_id, ui_rd4(node + 0x90), x0, y0, x1, y1});
            if (px >= x0 && px <= x1 && py >= y0 && py <= y1 && w > 0 && h > 0 && px >= C.x0 && px <= C.x1 &&
                py >= C.y0 && py <= C.y1) {
              const bool hud = menu_id == 2 || menu_id == 3 || menu_id == 24 || menu_id == 25 || menu_id == 71 ||
                               menu_id == 75;
              if (verbose)
                fprintf(stderr, "[mouseui]   hit menu %d button %#llx id %#x box %.0f,%.0f-%.0f,%.0f\n", menu_id,
                        static_cast<unsigned long long>(node), ui_rd4(node + 0x90), x0, y0, x1, y1);
              if (!hud || !best_popup) {
                const bool same = best && best_menu == menu_id && std::fabs(best_box[0] - x0) < 1.5f && std::fabs(best_box[1] - y0) < 1.5f &&
                                  std::fabs(best_box[2] - x1) < 1.5f && std::fabs(best_box[3] - y1) < 1.5f;
                twin = same ? best : 0;
                best = node; best_popup = !hud; last_hit_menu = best_menu = menu_id;
                best_box[0] = x0, best_box[1] = y0, best_box[2] = x1, best_box[3] = y1;
              }
            }
          }
          const uint64_t holder = ui_rd8(node + 0x138);
          // A scrolling list (BGMenuScrollable, vtable +0x1a51e50) keeps its scroll in its own fields, +0x118 (x) and
          // +0x11c (y). Its draw method (0x1407264) writes them into its contents container's (+0x138) tx/ty for the
          // draw only, so the stored transforms do not show the scroll. Without this every button in a scrolled list
          // was boxed where it would sit unscrolled: Burns's job list was scrolled 144 px, a click on "Read from the
          // Necronomicon" hit the box of the golf row scrolled out above it, and he went golfing (Nick's game,
          // 2026-12-03; touch taps were right). Rows outside the list's own 0..+0xb8 x 0..+0xbc are not drawn:
          // clipped.
          Affine Wc = W;  // the contents container's parent frame, scroll included
          Clip Cc = C;
          const bool scroller = vt == base + 0x1a51e50 && holder;
          if (scroller) {
            const float sx = ui_rdf(node + 0x118), sy = ui_rdf(node + 0x11c);
            if (std::isfinite(sx) && std::isfinite(sy) && std::fabs(sx) < 1e6f && std::fabs(sy) < 1e6f) {
              Wc.tx = W.a * sx + W.b * sy + W.tx;
              Wc.ty = W.c * sx + W.d * sy + W.ty;
            }
            const float w = static_cast<float>(ui_rd4(node + 0xb8)), h = static_cast<float>(ui_rd4(node + 0xbc));
            if (w > 0 && h > 0) {
              float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
              const float cx[4] = {0, w, 0, w}, cy[4] = {0, 0, h, h};
              for (int k = 0; k < 4; ++k) {
                const float qx = W.a * cx[k] + W.b * cy[k] + W.tx, qy = W.c * cx[k] + W.d * cy[k] + W.ty;
                x0 = std::min(x0, qx); x1 = std::max(x1, qx); y0 = std::min(y0, qy); y1 = std::max(y1, qy);
              }
              Cc = Clip{std::max(C.x0, x0), std::max(C.y0, y0), std::min(C.x1, x1), std::min(C.y1, y1)};
            }
            if (verbose)
              fprintf(stderr, "[mouseui]   scroll list %#llx scroll %.0f,%.0f area %.0f,%.0f-%.0f,%.0f\n",
                      static_cast<unsigned long long>(node), sx, sy, Cc.x0, Cc.y0, Cc.x1, Cc.y1);
          }
          auto children_at = [&](uint64_t list, bool contents) -> bool {
            const uint64_t b = ui_rd8(list), e = ui_rd8(list + 8);
            if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return false;
            for (uint64_t q = b; q < e; q += 8) {
              const uint64_t child = ui_rd8(q);
              // The contents container may also be listed as an ordinary child: it is still the part that scrolls.
              const bool scrolls = contents || (scroller && child == holder);
              walk(child, scrolls ? Wc : W, depth + 1, menu_id, scrolls ? Cc : C);
            }
            return true;
          };
          const uint64_t list = ui_rd8(node + 0xe0);
          if (list && children_at(list, false)) return;
          if (holder && ui_rd8(holder + 0xe0)) children_at(ui_rd8(holder + 0xe0), scroller);
        };
        bool town_only = true;  // only HUD-family menus showing: the town is what is under the cursor
        for (int mid = 0; mid <= 0x9a; ++mid) {
          const uint64_t menu = ui_rd8(mgr + 0x80 + mid * 8);
          if (!menu || ui_rdb(menu + 0xa5) != 1) continue;
          if (!(mid == 2 || mid == 3 || mid == 24 || mid == 25 || mid == 71 || mid == 75)) town_only = false;
          walk(ui_rd8(menu + 0x10), Affine{1, 0, 0, 1, 0, 0}, 0, mid, Clip{-1e9f, -1e9f, 1e9f, 1e9f});
        }
        // The town's floating indicators (rent ready, quest marks, job done, dropped rewards; mods\indicators.cpp),
        // under the HUD and only when nothing covers the town. Of several under the cursor, the one whose centre is
        // nearest wins.
        if (!best && town_only) {
          std::vector<mods::IndicatorButton> ind;
          mods::IndicatorButtons(&ind);
          float best_d = 1e18f;
          for (const auto& ib : ind) {
            // The mouse's own box (icon + margins, mods::IndicatorButton hx0..hy1), not the game's larger tap box.
            if (!ib.drawn || px < ib.hx0 || px > ib.hx1 || py < ib.hy0 || py > ib.hy1) continue;
            const float cx = (ib.hx0 + ib.hx1) / 2 - px, cy = (ib.hy0 + ib.hy1) / 2 - py;
            if (verbose)
              fprintf(stderr, "[mouseui]   hit indicator type %d item %#llx button %#llx hit box %.0f,%.0f-%.0f,%.0f\n",
                      ib.type, static_cast<unsigned long long>(ib.item), static_cast<unsigned long long>(ib.button),
                      ib.hx0, ib.hy0, ib.hx1, ib.hy1);
            if (cx * cx + cy * cy < best_d) { best_d = cx * cx + cy * cy; best = ib.button; twin = 0; }
          }
        }
        last_hit_popup = best && best_popup;
        last_hit_twin = twin;
        return best;
      };
      // Where the open dialog is (2026-12-16, Nick: "know where the active dialog is if it's open and any click that
      // doesn't land inside it closes it"): the box round the dark panels (rectangles) of the screen opened last; its
      // texts and some pictures report more width than they draw, so they count only where there is no panel, and its
      // buttons (a close button on the corner) are inside wherever they are. Screens that came
      // within kTogether frames of each other are one dialog (the event hub's frame 99 and its page). False when there is
      // none: only the HUD, or a screen that is a way of playing in the town or takes a tap anywhere itself. The numbers
      // are the game's own list of screens (eMenu_ names at 0x1a42040), not an event's.
      static long menu_since[0x9b] = {};  // the frame each screen began to show, 0 while it does not
      // A screen that stays up while the game goes to another state belongs to what that state shows (Nick, 2026-12-22:
      // "sometimes clicking tabs in that window just closes it": the event hub's frame 99 stays through a change of
      // page, so from the second page on it was older than the page and its tabs counted as outside the dialog).
      static long menu_group[0x9b] = {};  // as menu_since, and begun again at each change of state
      auto note_menus = [&] {
        static char was[64] = "";
        char now[64] = "";
        arc::ShimCurrentStage(now, sizeof now);
        const bool changed = strcmp(was, now) != 0;
        if (changed) memcpy(was, now, sizeof was);
        const uint64_t mgr = ui_rd8(ctx.image_base + 0x1ae0128);
        for (int id = 0; mgr && id <= 0x9a; ++id) {
          const uint64_t menu = ui_rd8(mgr + 0x80 + id * 8);
          const bool shows = menu && ui_rdb(menu + 0xa5) == 1;
          if (!shows) menu_since[id] = menu_group[id] = 0;
          else if (!menu_since[id]) menu_since[id] = menu_group[id] = frames + 1;
          else if (changed) menu_group[id] = frames + 1;
        }
      };
      struct DialogBox { int menu = -1; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; bool menus[0x9b] = {}; };
      auto dialog_box = [&](DialogBox* out, bool verbose) -> bool {
        static const auto not_dialog = [](int id) {
          switch (id) {
            case 0: case 1: case 2: case 3: case 4: case 24: case 25: case 71: case 75:          // the HUDs and maps
            case 7: case 67: case 98: case 114: case 135:                                        // placing things
            // ... and the line of instruction over the town (40, eMenu_InfoText: the tutorial's "Place the Simpson House
            // in the shaded in area"). It was the open dialog, so the check that places the house, a button of screen 6,
            // was a click outside it and Back was sent, which there asks to quit (GitHub issue 2, 2026-12-21).
            case 40:
            // ... and edit mode's own bar (5) and the confirm / cancel buttons beside what is being placed (6): a
            // click in the town there lays a road or picks the next thing to move (Nick, 2026-12-18: Back was sent
            // 7 times while laying roads, and once out of edit mode).
            case 5: case 6:
            case 41:  // a race's banner over Springfield Downs, up until the race ends (Nick, 2026-12-16)
            case 42: case 51: case 68: case 87: case 88: case 107: case 121: case 129:           // games in the town
            case 8: case 9: case 10: case 11:                                                    // talking: a tap goes on
            case 31: case 34: case 35: case 66: case 110: case 152: case 153: case 154:          // loading, first start
            case 117: case 123: case 125: case 137: case 138: case 149:                          // effects over the town
              return true;
            default: return false;
          }
        };
        constexpr long kTogether = 45;
        note_menus();
        // Nothing is open in the plain town (its state, and the HUD itself taking the presses): whatever else shows is
        // a banner, and Back would ask to quit (2026-12-16, the race banner did). Any new banner is covered by this.
        char state[64];
        arc::ShimCurrentStage(state, sizeof state);
        const uint64_t taker = ui_rd8(ctx.image_base + 0x1afa340);
        if (!strcmp(state, "GameState_InGame") && ui_rd8(taker) == ctx.image_base + 0x1a40928) {
          if (verbose) fprintf(stderr, "[dialog] plain town: the HUD takes the presses\n");
          return false;
        }
        long last = 0;
        for (int id = 0; id <= 0x9a; ++id)
          if (menu_group[id] && !not_dialog(id)) last = std::max(last, menu_group[id]);
        if (!last) return false;
        const uint64_t B = ctx.image_base, mgr = ui_rd8(B + 0x1ae0128);
        const float W = static_cast<float>(window.width()), H = static_cast<float>(window.height());
        struct At { float a, b, c, d, tx, ty; };
        struct Area { float x0, y0, x1, y1; };
        int visited = 0;
        bool panels = true;  // rectangles first; everything else only when there are none
        uint64_t chain[32] = {};
        std::function<void(uint64_t, const At&, int, const Area&)> walk = [&](uint64_t node, const At& P, int depth, const Area& C) {
          if (!node || depth > 24 || ++visited > 20000) return;
          const uint64_t vt = ui_rd8(node);
          if (vt < B + 0x1900000 || vt > B + 0x1b10000) return;
          if (depth > 0 && ui_rdb(node + 0xd1) != 1) return;  // not drawn (as in button_at)
          const bool shown = ui_rdb(node + 0xcd) != 0 && ui_rdb(node + 0xce) == 0;  // what its draw asks (0x13fb8b8)
          chain[depth] = (vt - B) << 4 | (shown ? 1 : 0);
          const At L{ui_rdf(node + 0x8), ui_rdf(node + 0xc), ui_rdf(node + 0x18), ui_rdf(node + 0x1c), ui_rdf(node + 0x14),
                     ui_rdf(node + 0x24)};
          At M{P.a * L.a + P.b * L.c, P.a * L.b + P.b * L.d, P.c * L.a + P.d * L.c, P.c * L.b + P.d * L.d,
               P.a * L.tx + P.b * L.ty + P.tx, P.c * L.tx + P.d * L.ty + P.ty};
          const float w = static_cast<float>(ui_rd4(node + 0xb8)), h = static_cast<float>(ui_rd4(node + 0xbc));
          Area R{1e9f, 1e9f, -1e9f, -1e9f};
          for (int k = 0; k < 4; ++k) {
            const float lx = k & 1 ? w : 0, ly = k & 2 ? h : 0;
            const float sx = M.a * lx + M.b * ly + M.tx, sy = M.c * lx + M.d * ly + M.ty;
            R = Area{std::min(R.x0, sx), std::min(R.y0, sy), std::max(R.x1, sx), std::max(R.y1, sy)};
          }
          R = Area{std::max(R.x0, C.x0), std::max(R.y0, C.y0), std::min(R.x1, C.x1), std::min(R.y1, C.y1)};
          const uint64_t holder = ui_rd8(node + 0x138), list = ui_rd8(node + 0xe0);
          const bool scroller = vt == B + 0x1a51e50 && holder;
          int children = 0;
          auto into = [&](uint64_t v, const At& m, const Area& c) {
            const uint64_t q0 = ui_rd8(v), q1 = ui_rd8(v + 8);
            if (!q0 || q1 < q0 || (q1 - q0) % 8 || q1 - q0 > 8 * 2000) return;
            for (uint64_t q = q0; q < q1; q += 8) ++children, walk(ui_rd8(q), m, depth + 1, c);
          };
          if (scroller) {  // its contents are cut to its own area, which is the dialog's whatever is in it
            into(ui_rd8(holder + 0xe0), M, R);
          } else {
            if (list) into(list, M, C);
            if (!children && holder && ui_rd8(holder + 0xe0)) into(ui_rd8(holder + 0xe0), M, C);
          }
          if (children && !scroller) return;
          if (!(w > 0 && h > 0) || R.x1 <= R.x0 || R.y1 <= R.y0 || R.x1 <= 0 || R.y1 <= 0 || R.x0 >= W || R.y0 >= H) return;
          const bool rect = vt == B + 0x1a51b78;
          const uint32_t alpha = static_cast<uint32_t>(ui_rd4(node + 0xb4)) & 0xff;
          if (rect != panels || !shown || (rect && !alpha)) return;
          const bool whole = R.x0 <= 0.02f * W && R.y0 <= 0.02f * H && R.x1 >= 0.98f * W && R.y1 >= 0.98f * H;
          if (verbose && (whole || R.x0 < out->x0 - 1 || R.y0 < out->y0 - 1 || R.x1 > out->x1 + 1 || R.y1 > out->y1 + 1)) {
            fprintf(stderr, "[dialog]   element vt %#llx alpha %#x box %.0f,%.0f-%.0f,%.0f%s in", static_cast<unsigned long long>(vt - B),
                    alpha, R.x0, R.y0, R.x1, R.y1, whole ? " the whole window" : "");
            for (int k = 0; k < depth; ++k) fprintf(stderr, " %llx", static_cast<unsigned long long>(chain[k]));
            fprintf(stderr, "\n");
          }
          if (whole && rect && alpha != 0xff) return;  // a layer that darkens what is behind
          // A drawer's closed part (the original store's categories, 943 px beyond its left edge): the game cuts it off
          // when drawing. A dialog does not start outside the window.
          if (!whole && rect && (R.x0 < -0.02f * W || R.y0 < -0.02f * H || R.x1 > 1.02f * W || R.y1 > 1.02f * H)) return;
          out->x0 = std::min(out->x0, R.x0), out->y0 = std::min(out->y0, R.y0);
          out->x1 = std::max(out->x1, R.x1), out->y1 = std::max(out->y1, R.y1);
        };
        for (int pass = 0; pass < 2 && out->x1 < out->x0; ++pass) {
          panels = pass == 0;
          for (int id = 0; id <= 0x9a; ++id) {
            if (!menu_group[id] || not_dialog(id) || menu_group[id] < last - kTogether) continue;
            const uint64_t menu = ui_rd8(mgr + 0x80 + id * 8);
            if (verbose) fprintf(stderr, "[dialog]  screen %d, showing since frame %ld%s\n", id, menu_since[id], pass ? ", no panels" : "");
            out->menu = id;
            out->menus[id] = true;
            walk(ui_rd8(menu + 0x10), At{1, 0, 0, 1, 0, 0}, 0, Area{-1e9f, -1e9f, 1e9f, 1e9f});
          }
        }
        if (verbose)
          fprintf(stderr, "[dialog] frame %ld screen %d box %.0f,%.0f-%.0f,%.0f\n", frames, out->menu, out->x0, out->y0, out->x1, out->y1);
        return out->x1 > out->x0 && out->y1 > out->y0;
      };
      // The connection error screen: Back there asks to quit the game instead of closing anything. Told as the game's
      // Back handler (0x9db1a0) tells it: the main state machine's current state (+0x28) is its ErrorState entry.
      auto error_state = [&]() -> bool {
        const uint64_t B = ctx.image_base, machine = ui_rd8(B + 0x1adf5d0);
        if (!machine || !(ui_rdb(B + 0x1ae0570) & 1)) return false;
        const int32_t key = ui_rd4(B + 0x1ae0568);
        uint64_t n = ui_rd8(machine + 0x58);
        for (int k = 0; n && k < 64; ++k) {
          const int32_t at = ui_rd4(n + 0x20);
          if (at == key) return ui_rd8(machine + 0x28) && ui_rd8(machine + 0x28) == ui_rd8(n + 0x28);
          n = ui_rd8(n + (at < key ? 8 : 0));
        }
        return false;
      };
      auto outside_dialog = [&](int x, int y, int* menu) -> bool {
        static const bool on = [] { const char* v = getenv("ARC_CLICK_AWAY"); return !v || *v != '0'; }();
        DialogBox d;
        if (!on || !arc::ShimLoadCompleted() || error_state() || !dialog_box(&d, false)) return false;
        *menu = d.menu;
        // A screen of these that opened after the dialog lies over it, and the click is its (2026-12-16, case portrait:
        // the town picture's preview, 153, over a message: Save counted as outside the message and closed it).
        for (const int over : {8, 9, 10, 11, 31, 34, 35, 66, 110, 152, 153, 154})
          if (menu_since[over] > menu_since[d.menu]) return false;
        // A button of the dialog is inside it wherever it is. The confirm and cancel buttons beside what is being placed
        // (6) and edit mode's bar (5) are pressed whatever else shows: they belong to the town, not to a dialog.
        if (button_at(x, y, false) && last_hit_menu >= 0 && (d.menus[last_hit_menu] || last_hit_menu == 5 || last_hit_menu == 6))
          return false;
        constexpr float kEdge = 10;  // (a frame's corners are pictures beside the panels)
        return x < d.x0 - kEdge || x > d.x1 + kEdge || y < d.y0 - kEdge || y > d.y1 + kEdge;
      };
      // The wheel over a list (2026-12-16, Nick: "stops early and won't go further"). It was a finger dragged from the
      // mouse: rolled on, the finger left the window and the list stood still, and letting go added the game's fling. Now
      // the list's own glide (0x1406cf0: +0x1cc start in ms, +0x1d0 length, +0x1d4 / +0x1d8 from, +0x1dc / +0x1e0 by) is
      // aimed at a place between its ends, the ones its clamp 0x1406a64 keeps: 0 and visible less contents height.
      static uint64_t wheel_list = 0;
      static float wheel_aim = 0;
      auto wheel_to_list = [&](int px, int py, int notches) -> bool {
        const uint64_t B = ctx.image_base, mgr = ui_rd8(B + 0x1ae0128);
        struct At { float a, b, c, d, tx, ty; };
        uint64_t found = 0;
        float scale = 1;
        int visited = 0;
        std::function<void(uint64_t, const At&, int)> walk = [&](uint64_t node, const At& P, int depth) {
          if (!node || depth > 24 || ++visited > 20000) return;
          const uint64_t vt = ui_rd8(node);
          if (vt < B + 0x1900000 || vt > B + 0x1b10000) return;
          if (depth > 0 && ui_rdb(node + 0xd1) != 1) return;
          const At L{ui_rdf(node + 0x8), ui_rdf(node + 0xc), ui_rdf(node + 0x18), ui_rdf(node + 0x1c), ui_rdf(node + 0x14),
                     ui_rdf(node + 0x24)};
          const At M{P.a * L.a + P.b * L.c, P.a * L.b + P.b * L.d, P.c * L.a + P.d * L.c, P.c * L.b + P.d * L.d,
                     P.a * L.tx + P.b * L.ty + P.tx, P.c * L.tx + P.d * L.ty + P.ty};
          const uint64_t holder = ui_rd8(node + 0x138), list = ui_rd8(node + 0xe0);
          // Any list that moves and stops as the plain scrolling list does (its drag and its clamp), not held still.
          if (holder && ui_rd8(vt + 0xb0) == B + 0x14068d4 && ui_rd8(vt + 0x108) == B + 0x1406a64) {
            const float x1 = M.tx + M.a * ui_rdf(node + 0x100), y1 = M.ty + M.d * ui_rdf(node + 0x104);
            if (px >= M.tx && px <= x1 && py >= M.ty && py <= y1 && !ui_rdb(node + 0x191) && !ui_rdb(node + 0x193) &&
                ui_rdf(node + 0x12c) > ui_rdf(node + 0x104) + 0.5f)
              found = node, scale = M.d;
          }
          for (const uint64_t v : {list, holder ? ui_rd8(holder + 0xe0) : 0}) {
            const uint64_t q0 = ui_rd8(v), q1 = ui_rd8(v + 8);
            if (!q0 || q1 < q0 || (q1 - q0) % 8 || q1 - q0 > 8 * 2000) continue;
            for (uint64_t q = q0; q < q1; q += 8) walk(ui_rd8(q), M, depth + 1);
          }
        };
        // The open dialog's lists; with none open, or only a panel in the town, any (the task list).
        DialogBox d;
        const bool only = dialog_box(&d, false) && d.menu != 19;
        for (int id = 0; mgr && id <= 0x9a; ++id) {
          const uint64_t menu = ui_rd8(mgr + 0x80 + id * 8);
          if (!menu || ui_rdb(menu + 0xa5) != 1 || (only && !d.menus[id])) continue;
          walk(ui_rd8(menu + 0x10), At{1, 0, 0, 1, 0, 0}, 0);
        }
        if (!found || !(scale > 0.01f) || !ui_guest(B + 0x145ba68, {})) return false;
        const uint32_t now = static_cast<uint32_t>(ctx.x[0]);
        constexpr float kNotch = 120;  // window pixels
        constexpr uint32_t kGlideMs = 120;
        const float end = ui_rdf(found + 0x104) - ui_rdf(found + 0x12c), at = ui_rdf(found + 0x11c);
        const bool going = found == wheel_list && ui_rd4(found + 0x1d0) == static_cast<int32_t>(kGlideMs) &&
                           std::fabs(ui_rdf(found + 0x1d8) + ui_rdf(found + 0x1e0) - wheel_aim) < 0.5f;
        wheel_aim = std::max(end, std::min(0.0f, (going ? wheel_aim : at) + notches * kNotch / scale));
        wheel_list = found;
        auto put = [&](int off, auto v) { memcpy(reinterpret_cast<void*>(found + off), &v, 4); };
        put(0x1cc, now), put(0x1d0, kGlideMs);
        put(0x1d4, ui_rdf(found + 0x118)), put(0x1dc, 0.0f);
        put(0x1d8, at), put(0x1e0, wheel_aim - at);
        static int said = 0;
        if (said < 400) {
          ++said;
          fprintf(stderr, "[wheel] frame %ld list %#llx: %d notches at %d,%d, from %.1f to %.1f of %.1f%s\n", frames,
                  static_cast<unsigned long long>(found), notches, px, py, at, wheel_aim, end,
                  wheel_aim <= end ? " (the end)" : wheel_aim >= 0 ? " (the top)" : "");
        }
        return true;
      };
      // What is under window point (px, py), everything at once (2026-12-02, Nick: "develop a method to know what is
      // being clicked on more generically" and "hit boxes ... will frequently overlap"). Logs "[whatat]" lines:
      //   ui         every button hit (button_at's verbose list) and every drawn indicator whose click box holds it
      //   world      the ray from the camera through the point (0xe19fec, as 0xe1bb0c makes it from a touch), where
      //              it meets the ground (0xe1a1d4) and that ground point's grid square (0x10cb5cc)
      //   flyby / character / building
      //              every object in that category's scene list scored with the game's own pick functor (the same
      //              ctor and score method the game's picks run), every one scoring >= 0 listed highest first;
      //              buildings also say whether rearrange would select them (0x1267778)
      //   game       the game's own pick per category (0xe1bd6c, 0xe1bcec, 0xe1bb0c). The tap handler (0x8a9090)
      //              takes the first category that has one, in that order: fly-by, character, building.
      // Returns the movable building rearrange would take there, or 0. Guest calls only into read-only scoring.
      struct WhatAt { uint64_t ui = 0, flyby = 0, character = 0, building = 0, movable = 0, terrain = 0; float gx = 0, gz = 0; };
      auto what_at = [&](int px, int py, bool log) -> WhatAt {
        WhatAt w;
        const uint64_t B = ctx.image_base;
        auto gcall = [&](uint64_t addr, std::initializer_list<uint64_t> args, uint64_t x8 = 0) -> bool {
          if (!addr) return false;
          ctx.sp = stack_top;
          memset(ctx.x, 0, sizeof(ctx.x));
          int i = 0;
          for (uint64_t v : args) ctx.x[i++] = v;
          ctx.x[8] = x8;
          EntryCall c{};
          call_guest(addr, &c);
          return c.rc == 0;
        };
        auto score_of = [&](uint64_t functor, uint64_t obj) -> float {
          return gcall(ui_rd8(ui_rd8(functor) + 0x10), {functor, obj}) ? ctx.q[0].f32[0] : -2.0f;
        };
        w.ui = button_at(px, py, log);
        if (log) {
          std::vector<mods::IndicatorButton> ind;
          mods::IndicatorButtons(&ind);
          for (const auto& ib : ind)
            if (ib.drawn && px >= ib.hx0 && px <= ib.hx1 && py >= ib.hy0 && py <= ib.hy1)
              fprintf(stderr, "[whatat] ui indicator type %d item %#llx box %.0f,%.0f-%.0f,%.0f\n", ib.type,
                      static_cast<unsigned long long>(ib.item), ib.hx0, ib.hy0, ib.hx1, ib.hy1);
          fprintf(stderr, "[whatat] ui winner %#llx\n", static_cast<unsigned long long>(w.ui));
        }
        const uint64_t holder = ui_rd8(B + 0x1aec538);
        const uint64_t scene = holder ? ui_rd8(holder + 0xd0) : 0;
        if (!scene) {
          if (log) fprintf(stderr, "[whatat] no scene\n");
          return w;
        }
        alignas(16) static float scr[2], ray[6], ground[3];
        alignas(16) static int32_t grid[2];
        scr[0] = static_cast<float>(px);
        scr[1] = static_cast<float>(py);
        memset(ray, 0, sizeof(ray));
        memset(ground, 0, sizeof(ground));
        memset(grid, 0, sizeof(grid));
        gcall(B + 0xe19fec, {reinterpret_cast<uint64_t>(scr), reinterpret_cast<uint64_t>(ray)});
        // Where the ray meets the ground plane y = 0, the formula of 0xe1a1d4 (computed here: called as a guest
        // function its result came back 0,0,0 through both the pointer and s0..s2, runs whatat1 and whatat1b).
        {
          const float dx = ray[3] - ray[0], dy = ray[4] - ray[1], dz = ray[5] - ray[2];
          if (std::fabs(dy) >= 0.0001f) {
            const float t = -ray[1] / dy;
            ground[0] = ray[0] + dx * t;
            ground[1] = 0;
            ground[2] = ray[2] + dz * t;
          }
        }
        gcall(B + 0x10cb5cc, {reinterpret_cast<uint64_t>(ground), reinterpret_cast<uint64_t>(&grid[0]),
                              reinterpret_cast<uint64_t>(&grid[1])});
        w.gx = ground[0];
        w.gz = ground[2];
        if (log)
          fprintf(stderr, "[whatat] world ray %.1f,%.1f,%.1f -> %.1f,%.1f,%.1f ground %.2f,%.2f,%.2f grid %d,%d\n",
                  ray[0], ray[1], ray[2], ray[3], ray[4], ray[5], ground[0], ground[1], ground[2], grid[0], grid[1]);
        const uint64_t near_p = reinterpret_cast<uint64_t>(&ray[0]), far_p = reinterpret_cast<uint64_t>(&ray[3]);
        // Predicate object as 0xe1bb0c builds it (ObjectTouchPredicateFunction, no function = accept all).
        alignas(16) static uint64_t pred[2];
        pred[0] = B + 0x19fc5f0;
        pred[1] = 0;
        // The character pick's kind as the tap handler builds it when not in the quest-target mode: any priority.
        alignas(16) static int32_t ckind[2];
        ckind[0] = -1;
        ckind[1] = 0x0001;  // byte +4 = 1 (priority not needed), byte +5 = 0
        const uint64_t bkind = ui_rd8(B + 0x1abccc8);
        struct Cand { float s; uint64_t obj; };
        auto report = [&](const char* cat, std::vector<Cand>& v, int total, bool movable_check) {
          std::sort(v.begin(), v.end(), [](const Cand& a, const Cand& b) { return a.s > b.s; });
          if (log) fprintf(stderr, "[whatat] %s: %d scored, %zu hit\n", cat, total, v.size());
          const uint64_t mgr = ui_rd8(B + 0x1ae3f48);
          for (const auto& c : v) {
            int mov = -1;
            if (movable_check && mgr) mov = gcall(B + 0x1267778, {mgr, c.obj, 0}) ? static_cast<int>(ctx.x[0] & 1) : -1;
            // The object's 3D box (vfunc +0x88: min x,y,z then max x,y,z, as the building score reads it) and whether
            // the ground point is inside its footprint. A ray hit on a tall box can be far from the footprint
            // (whatat1: snow above a house hit the house); the hold's selection goes by the ground point.
            alignas(16) static float box[6];
            memset(box, 0, sizeof(box));
            memset(&ctx.q[0], 0, sizeof(ctx.q[0]));  // its float argument, 0 as the score passes it (0x1067ea4)
            gcall(ui_rd8(ui_rd8(c.obj) + 0x88), {c.obj, reinterpret_cast<uint64_t>(box)}, reinterpret_cast<uint64_t>(box));
            const bool foot = box[3] > box[0] && ground[0] >= box[0] && ground[0] <= box[3] && ground[2] >= box[2] &&
                              ground[2] <= box[5];
            if (mov == 1 && foot && !w.movable) w.movable = c.obj;
            if (log)
              fprintf(stderr, "[whatat]   %s %#llx vtable +%#llx score %.7f box %.1f,%.1f,%.1f-%.1f,%.1f,%.1f%s%s\n",
                      cat, static_cast<unsigned long long>(c.obj), static_cast<unsigned long long>(ui_rd8(c.obj) - B),
                      c.s, box[0], box[1], box[2], box[3], box[4], box[5], foot ? " UNDER" : " ray only",
                      mov == 1 ? " movable" : mov == 0 ? " not movable" : "");
            // The town tap's own building predicate 0x8a88c8 and the values it branches on (2026-12-04, the
            // construction lot Nick could not tap): +0xb0 nonzero, +0x1d1 bit 1 or +0x64 bit 0 reject; then
            // 0x11efb80(b, 1), state +0x27c, 0x12a8d50(mgr, b, 1, 1, 1, 0), definition list +0x78 and 0xfd4998.
            if (log && movable_check) {
              const int tp = gcall(B + 0x8a88c8, {c.obj}) ? static_cast<int>(ctx.x[0] & 1) : -1;
              const int vb0 = gcall(ui_rd8(ui_rd8(c.obj) + 0xb0), {c.obj}) ? static_cast<int>(ctx.x[0] & 0xffffffff) : -1;
              const int e80 = gcall(B + 0x11efb80, {c.obj, 1}) ? static_cast<int>(ctx.x[0] & 1) : -1;
              const uint64_t def = ui_rd8(c.obj + 0x1f0);
              const uint64_t m2 = ui_rd8(B + 0x1ae0210);
              const int d50 = m2 && gcall(B + 0x12a8d50, {m2, c.obj, 1, 1, 1, 0}) ? static_cast<int>(ctx.x[0] & 1) : -1;
              const int l78 = def ? (ui_rd8(def + 0x78) != ui_rd8(def + 0x80)) : -1;
              const int f98 = def && gcall(B + 0xfd4998, {def}) ? static_cast<int>(ctx.x[0] & 1) : -1;
              fprintf(stderr,
                      "[whatat]     tap predicate %d: +0xb0 %d, +0x1d1 %#x, +0x64 %#x, 11efb80 %d, state +0x27c %d, "
                      "12a8d50 %d, def +0x78 nonempty %d, fd4998 %d\n",
                      tp, vb0, ui_rd4(c.obj + 0x1d0) >> 8 & 0xff, ui_rd4(c.obj + 0x64) & 0xff, e80,
                      ui_rd4(c.obj + 0x27c), d50, l78, f98);
            }
          }
        };
        // A std::list in the scene (node: +0 next, +0x10 object), as 0x1067350 / 0x10673d8 walk it.
        auto score_list = [&](uint64_t head, uint64_t functor, std::vector<Cand>* out) -> int {
          int n = 0;
          for (uint64_t node = ui_rd8(head); node && node != head && n < 5000; node = ui_rd8(node), ++n) {
            const uint64_t obj = ui_rd8(node + 0x10);
            if (!obj) continue;
            const float s = score_of(functor, obj);
            if (s >= 0) out->push_back({s, obj});
          }
          return n;
        };
        {  // fly-bys: functor 0x1067fb8 (near, far), list scene + 0x2d8 (0x113fcc8)
          alignas(16) static uint8_t f[0x20];
          memset(f, 0, sizeof(f));
          std::vector<Cand> v;
          int n = 0;
          if (gcall(B + 0x1067fb8, {reinterpret_cast<uint64_t>(f), near_p, far_p})) n = score_list(scene + 0x2d8, reinterpret_cast<uint64_t>(f), &v);
          report("flyby", v, n, false);
        }
        {  // characters: functor 0x1067a3c (near, far, predicate, kind), list scene + 0x298 (0x113f9b8)
          alignas(16) static uint8_t f[0x40];
          memset(f, 0, sizeof(f));
          std::vector<Cand> v;
          int n = 0;
          alignas(16) static uint64_t cpred[2];  // 0xe1bcec's predicate: function 0xe1bcdc
          cpred[0] = B + 0x19fc5f0;
          cpred[1] = B + 0xe1bcdc;
          if (gcall(B + 0x1067a3c, {reinterpret_cast<uint64_t>(f), near_p, far_p, reinterpret_cast<uint64_t>(cpred),
                                    reinterpret_cast<uint64_t>(ckind)}))
            n = score_list(scene + 0x298, reinterpret_cast<uint64_t>(f), &v);
          report("character", v, n, false);
        }
        if (bkind) {  // buildings: functor 0x1067d8c (near, far, predicate, kind) over the deque *(scene + 0x5b0)
          alignas(16) static uint8_t f[0x30];
          alignas(16) static uint64_t ib[4], ie[4];
          memset(f, 0, sizeof(f));
          memset(ib, 0, sizeof(ib));
          memset(ie, 0, sizeof(ie));
          std::vector<Cand> v;
          int n = 0;
          const uint64_t cont = ui_rd8(scene + 0x5b0), cvt = ui_rd8(cont);
          if (cont && cvt &&
              gcall(B + 0x1067d8c, {reinterpret_cast<uint64_t>(f), near_p, far_p, reinterpret_cast<uint64_t>(pred), bkind}) &&
              gcall(ui_rd8(cvt + 0x70), {cont}, reinterpret_cast<uint64_t>(ib)) &&
              gcall(ui_rd8(cvt + 0x78), {cont}, reinterpret_cast<uint64_t>(ie))) {
            // libc++ deque iterator as 0x1067274 walks it: +0 current, +0x10 block end, +0x18 map slot; 32 per block.
            uint64_t cur = ib[0], blk_end = ib[2], slot = ib[3];
            const uint64_t end = ie[0];
            while (cur && cur != end && n < 20000) {
              const uint64_t obj = ui_rd8(cur);
              ++n;
              if (obj) {
                const float s = score_of(reinterpret_cast<uint64_t>(f), obj);
                if (s >= 0) v.push_back({s, obj});
              }
              cur += 8;
              if (cur == blk_end) {
                slot += 8;
                cur = ui_rd8(slot);
                blk_end = cur + 0x100;
              }
            }
          }
          report("building", v, n, true);
        }
        // Terrain (roads, rivers) under the ground point, as rearrange's selection tests each square (0x1270324):
        // tile 0x1195004(world) (packed x, z); for each terrain layer at manager +0x128 that has the square
        // (0x118d898), the cell from method +0x18(layer, x, z), its type from the cell's flags (+4: 0x10 gives 1,
        // 0x20 gives 2, else 0), the type's definition 0xea1008(layer + 0x10, type), selectable when the manager's
        // mask +0x618 has the bit at definition +4 or +8.
        {
          const uint64_t mgr = ui_rd8(B + 0x1ae3f48);
          alignas(16) static int32_t tile[2];
          if (mgr && gcall(B + 0x1195004, {reinterpret_cast<uint64_t>(ground)})) {
            tile[0] = static_cast<int32_t>(ctx.x[0] & 0xffffffff);
            tile[1] = static_cast<int32_t>(ctx.x[0] >> 32);
            // The manager's own list (+0x128) is filled only while rearrange is open (run terr1: 0 layers in town).
            // Otherwise the scene's list at +0x478 (0x1270324 matches its entries' [+8] to a layer by kind +0x3c):
            // each entry's +8 is taken as the layer.
            uint64_t lb = ui_rd8(mgr + 0x128), le = ui_rd8(mgr + 0x130);
            const uint64_t mask = ui_rd8(mgr + 0x618);
            int step = 0;  // 0: the vector holds layers; 8: it holds entries whose +8 is the layer
            if (!(lb && le > lb) && scene) {
              lb = ui_rd8(scene + 0x478); le = ui_rd8(scene + 0x480); step = 8;
            }
            const int nl = (lb && le >= lb && le - lb <= 8 * 64) ? static_cast<int>((le - lb) / 8) : 0;
            if (log) fprintf(stderr, "[whatat] terrain: tile %d,%d, %d layers (%s), mask %#llx\n", tile[0], tile[1], nl,
                             step ? "scene" : "rearrange", static_cast<unsigned long long>(mask));
            for (int i = 0; i < nl; ++i) {
              const uint64_t e = ui_rd8(lb + 8 * i);
              const uint64_t layer = (step && e) ? ui_rd8(e + 8) : e;
              if (!layer) continue;
              if (!gcall(B + 0x118d898, {layer, reinterpret_cast<uint64_t>(tile)}) || !(ctx.x[0] & 1)) {
                if (log) fprintf(stderr, "[whatat]   layer %d kind %d: square not in it\n", i, ui_rd4(layer + 0x3c));
                continue;
              }
              if (!gcall(ui_rd8(ui_rd8(layer) + 0x18), {layer, static_cast<uint32_t>(tile[0]), static_cast<uint32_t>(tile[1])}))
                continue;
              const uint64_t cell = ctx.x[0];
              const uint16_t flags = static_cast<uint16_t>(cell >> 32);
              const int type = (flags & 0x10) ? 1 : ((flags >> 4) & 2);
              const uint64_t def = gcall(B + 0xea1008, {layer + 0x10, static_cast<uint32_t>(type)}) ? ctx.x[0] : 0;
              const int b4 = def ? ui_rd4(def + 4) : -1, b8 = def ? ui_rd4(def + 8) : -1;
              const bool sel = def && (((mask >> (b4 & 31)) & 1) || ((mask >> (b8 & 31)) & 1));
              if (sel && !w.terrain) w.terrain = layer;
              if (log)
                fprintf(stderr, "[whatat]   layer %d kind %d: cell %#llx type %d def %#llx bits %d,%d%s\n", i,
                        ui_rd4(layer + 0x3c), static_cast<unsigned long long>(cell), type,
                        static_cast<unsigned long long>(def), b4, b8, sel ? " SELECTABLE" : "");
            }
          }
        }
        // The game's own picks, from a touch at the point (two ints at +8), as the tap handler calls them.
        alignas(16) static uint8_t touch[0x48];
        memset(touch, 0, sizeof(touch));
        const int32_t pt[2] = {px, py};
        memcpy(touch + 8, pt, 8);
        const uint64_t t = reinterpret_cast<uint64_t>(touch);
        if (gcall(B + 0xe1bd6c, {t})) w.flyby = ctx.x[0];
        if (gcall(B + 0xe1bcec, {t, reinterpret_cast<uint64_t>(ckind)})) w.character = ctx.x[0];
        if (bkind && gcall(B + 0xe1bb0c, {t, 0, bkind})) w.building = ctx.x[0];
        if (log && bkind && gcall(B + 0xe1bb0c, {t, B + 0x8a88c8, bkind}))
          fprintf(stderr, "[whatat] game building with the tap's predicate 0x8a88c8: %#llx\n",
                  static_cast<unsigned long long>(ctx.x[0]));
        // The tap's own kind (0x8a9658..0x8a9728): TouchPriority from 0x109168c, then {on - 1, (on - 1) & 1, on}.
        if (log) {
          const uint64_t tpo = ui_rd8(B + 0x1adf8b0);
          const int on = tpo && gcall(B + 0x109168c, {tpo}) ? static_cast<int>(ctx.x[0] & 1) : -1;
          alignas(16) static int32_t tkind[2];
          tkind[0] = (on == 1) ? 0 : -1;
          tkind[1] = (on == 1) ? 0x0100 : 0x0001;
          const uint64_t pick = gcall(B + 0xe1bb0c, {t, B + 0x8a88c8, reinterpret_cast<uint64_t>(tkind)}) ? ctx.x[0] : 0;
          const uint64_t def_ = pick ? ui_rd8(pick + 0x1f0) : 0;
          fprintf(stderr, "[whatat] TouchPriority %d; the tap's exact pick %#llx (priority %d)\n", on,
                  static_cast<unsigned long long>(pick), def_ ? ui_rd4(def_ + 0x24c) : -1);
        }
        if (log)
          fprintf(stderr, "[whatat] game flyby %#llx character %#llx building %#llx; movable %#llx\n",
                  static_cast<unsigned long long>(w.flyby), static_cast<unsigned long long>(w.character),
                  static_cast<unsigned long long>(w.building), static_cast<unsigned long long>(w.movable));
        return w;
      };
      // True when the pointer was handled here and must not reach the touch layer.
      auto mouse_to_ui = [&](const arc::Window::Pointer& q) -> bool {
        if (q.mouse && q.right && !mouse_ui) return true;  // the right button only means something here
        if (!mouse_ui || !q.mouse || q.id != 0) return false;
        const uint64_t B = ctx.image_base;
        if (q.kind == arc::Window::Pointer::Down) synth_end("another press");
        if (q.kind == arc::Window::Pointer::Down && q.right) {
          mui = MouseUi{};
          mui.miss = mui.pan = true;
          mui.down_x = q.x;
          mui.down_y = q.y;
          mui.down_t = std::chrono::steady_clock::now();
          fprintf(stderr, "[mouseui] frame %ld right down %d,%d\n", frames, q.x, q.y);
          return true;
        }
        if (q.kind == arc::Window::Pointer::Down) {
          mui = MouseUi{};
          fprintf(stderr, "[mouseui] frame %ld down %d,%d\n", frames, q.x, q.y);
          int dialog = -1;
          if (outside_dialog(q.x, q.y, &dialog)) {  // nothing under it is pressed; a drag still pans
            fprintf(stderr, "[mouseui] outside the open dialog (screen %d)\n", dialog);
            mui.miss = mui.away = true;
            mui.down_x = q.x;
            mui.down_y = q.y;
            mui.down_t = std::chrono::steady_clock::now();
            mui.down_frame = frames;
            return true;
          }
          const uint64_t b = button_at(q.x, q.y, true);
          if (!b && touch_clicks) return false;
          if (!b) {
            mui.miss = true;
            mui.down_x = q.x;
            mui.down_y = q.y;
            mui.down_t = std::chrono::steady_clock::now();
            mui.down_frame = frames;
            return true;
          }
          mui.button = b;
          mui.twin = last_hit_twin;
          mui.list = last_hit_popup;
          mui.down_x = q.x;
          mui.down_y = q.y;
          mui.down_t = std::chrono::steady_clock::now();
          if (mui.twin) {
            ui_guest(B + 0x13ff4c8, {mui.twin, static_cast<uint32_t>(q.x), static_cast<uint32_t>(q.y)});
            fprintf(stderr, "[mouseui] press button %#llx id %#x, the one under it with the same box\n",
                    static_cast<unsigned long long>(mui.twin), ui_rd4(mui.twin + 0x90));
          }
          ui_guest(B + 0x13ff4c8, {b, static_cast<uint32_t>(q.x), static_cast<uint32_t>(q.y)});
          fprintf(stderr, "[mouseui] press button %#llx id %#x\n", static_cast<unsigned long long>(b), ui_rd4(b + 0x90));
          return true;
        }
        if (mui.store) {
          mods::StoreDragTo(q.y);
          if (q.kind == arc::Window::Pointer::Up) {
            mods::StoreDragEnd();
            mui.store = false;
          }
          return true;
        }
        if (mui.drag) {
          // A hold in progress: a hand's couple of pixels of jiggle must not cancel the game's tap and hold (Nick,
          // 2026-12-02: "still needs to allow for slight natural jiggle of a couple pixels"), so moves within kDrag
          // of the press point are kept back; the first move past it goes on as a drag from the press point.
          if (mui.still && q.kind == arc::Window::Pointer::Move) {
            int dist = 0;
            long long ms = 0;
            if (!drag_past(q.x, q.y, &dist, &ms)) return true;
            fprintf(stderr, "[mouseui] held press moved %d px after %lld ms: drag\n", dist, ms);
            mui.still = false;
            if (mods::StoreDragStart(mui.down_x, mui.down_y)) {  // the store: the held touch is let go where it was
              mui.drag = false;
              mui.store = true;
              alive = call(released, {static_cast<uint32_t>(mui.down_x), static_cast<uint32_t>(mui.down_y), 0});
              mods::StoreDragTo(q.y);
              return true;
            }
            alive = call(moved, {static_cast<uint32_t>(q.x), static_cast<uint32_t>(q.y),
                                 static_cast<uint32_t>(mui.down_x), static_cast<uint32_t>(mui.down_y), 0});
            return true;
          }
          if (q.kind == arc::Window::Pointer::Up) {
            mui.drag = false;
            if (mui.still) {  // released without leaving the press point: let go where it was pressed
              mui.still = false;
              alive = call(released, {static_cast<uint32_t>(mui.down_x), static_cast<uint32_t>(mui.down_y), 0});
              return true;
            }
          }
          return false;
        }
        if (mui.miss) {
          if (q.kind == arc::Window::Pointer::Up) {
            mui.miss = false;
            if (mui.away) {
              int dialog = -1;
              if (!outside_dialog(mui.down_x, mui.down_y, &dialog)) return true;  // it closed by itself meanwhile
              const bool ok = key_pressed && key_released && call(key_pressed, {4}) && call(key_released, {4});
              fprintf(stderr, "[mouseui] frame %ld up: click outside, screen %d: Back %s\n", frames, dialog, ok ? "sent" : "FAILED");
              if (!ok) alive = false;
              return true;
            }
            if (!mui.pan) {
              // A plain left click on no button and no indicator: one whole touch tap where it was pressed, press
              // and release in the same frame, which the game reads as a tap (see the wheel notes in window.h). The
              // game's own touch handling then selects the building or character there (Nick, 2026-12-02: "now
              // click to select buildings and characters"). Indicators cannot take it through their larger game
              // boxes: mods ContainsPointHook makes them answer with their click boxes. Sent on release, so a held
              // left button never becomes the game's long press.
              const uint64_t dx = static_cast<uint32_t>(mui.down_x), dy = static_cast<uint32_t>(mui.down_y);
              fprintf(stderr, "[mouseui] frame %ld up %d,%d: left click on no button, tap at %d,%d\n", frames, q.x,
                      q.y, mui.down_x, mui.down_y);
              alive = call(pressed, {dx, dy, 0});
              if (alive) alive = call(released, {dx, dy, 0});
              return true;
            }
            // A right click: the game's tap and hold at the press point, done for the player (see SynthHold). Not on
            // a button, where a held touch would press it.
            // ARC_RIGHT_CLICK_MOVE=0 (the F1 panel's Right Click to Move, 2026-12-03, read live): a right click
            // does nothing; a right drag still pans.
            if (const char* rc = arc::LiveSetting("ARC_RIGHT_CLICK_MOVE"); rc && *rc == '0') {
              fprintf(stderr, "[mouseui] frame %ld up %d,%d: right click, Right Click to Move is off\n", frames, q.x,
                      q.y);
              return true;
            }
            if (button_at(mui.down_x, mui.down_y, false)) {
              fprintf(stderr, "[mouseui] frame %ld up %d,%d: right click on a button, dropped\n", frames, q.x, q.y);
              return true;
            }
            // Only on a building or decoration the player can move (Nick, 2026-12-02: right click on empty ground and
            // on a character entered rearrange with nothing selected, "i want it to do nothing"; roads and rivers
            // too, they are edited square by square). The game's hold enters rearrange wherever it is (0x88bcf0), so
            // ask what_at first. A fly-by or character the game's tap would take (they come before buildings in its
            // order) means nothing. Otherwise the building must have its footprint under the point, not just its
            // tall 3D box (the snow in front of a house hit the house's box), and rearrange's own check must accept
            // it; roads and rivers are terrain, not in the building list, so they give nothing (run roadhold: the
            // game's own hold on a road selected no square either).
            {
              const WhatAt w = what_at(mui.down_x, mui.down_y, false);
              // Roads and rivers count too (Nick, 2026-12-02: "i said roads/rivers SHOULD be included"): the hold
              // then opens rearrange with the terrain tools, where they are extended or deleted square by square.
              const char* why = w.flyby ? "a fly-by" : w.character ? "a character"
                              : (!w.movable && !w.terrain) ? "nothing movable" : nullptr;
              if (why) {
                fprintf(stderr, "[mouseui] frame %ld up %d,%d: right click on %s (ground %.0f,%.0f), dropped\n", frames,
                        q.x, q.y, why, w.gx, w.gz);
                return true;
              }
              fprintf(stderr, "[mouseui] right click: movable %#llx terrain layer %#llx under %.0f,%.0f\n",
                      static_cast<unsigned long long>(w.movable), static_cast<unsigned long long>(w.terrain), w.gx, w.gz);
            }
            synth.on = true;
            synth.x = mui.down_x;
            synth.y = mui.down_y;
            synth.until = frames + kRightFrames;
            synth.at = 0;
            if (const uint64_t settings = ui_rd8(B + 0x1ae3f48)) {
              const float t = ui_rdf(settings + 0x5fc);
              if (t > 0 && t < 10) {  // a sane hold time, so this is the field it should be
                synth.at = settings + 0x5fc;
                synth.saved = t;
                const float quick = 0.01f;
                memcpy(reinterpret_cast<void*>(synth.at), &quick, 4);
              }
            }
            fprintf(stderr, "[mouseui] frame %ld up %d,%d: right click, instant hold at %d,%d (hold time %.2f -> %s)\n",
                    frames, q.x, q.y, synth.x, synth.y, synth.saved, synth.at ? "0.01" : "unchanged, not found");
            alive = call(pressed, {static_cast<uint32_t>(synth.x), static_cast<uint32_t>(synth.y), 0});
            return true;
          }
          int dist = 0;
          long long ms = 0;
          if (!drag_past(q.x, q.y, &dist, &ms)) return true;
          if (mods::StoreDragStart(mui.down_x, mui.down_y)) {
            mui.miss = false;
            mui.store = true;
            mods::StoreDragTo(q.y);
            return true;
          }
          // A left or right drag: a touch drag from the press point (the town pans). Nick, 2026-12-02, after trying
          // left drags that moved nothing: "need to bring that back feels wrong".
          fprintf(stderr, "[mouseui] %s drag from %d,%d (%d px after %lld ms): touch takes over (pan)\n",
                  mui.pan ? "right" : "left", mui.down_x, mui.down_y, dist, ms);
          mui.miss = false;
          mui.drag = true;
          const uint64_t dx = static_cast<uint32_t>(mui.down_x), dy = static_cast<uint32_t>(mui.down_y);
          alive = call(pressed, {dx, dy, 0});
          if (alive) alive = call(moved, {static_cast<uint32_t>(q.x), static_cast<uint32_t>(q.y), dx, dy, 0});
          return true;
        }
        if (!mui.button) return false;
        const uint64_t b = mui.button;
        if (q.kind == arc::Window::Pointer::Move) {
          int dist = 0;
          long long ms = 0;
          if (!drag_past(q.x, q.y, &dist, &ms)) return true;
          // Became a drag: let go of the button (if it is still on screen) and start a touch drag where the press was.
          if (button_at(mui.down_x, mui.down_y, false) == b) {
            if (mui.twin && last_hit_twin == mui.twin) ui_guest(B + 0x13ff5dc, {mui.twin});
            ui_guest(B + 0x13ff5dc, {b});
          }
          mui.button = mui.twin = 0;
          if (mods::StoreDragStart(mui.down_x, mui.down_y)) {
            mui.store = true;
            mods::StoreDragTo(q.y);
            return true;
          }
          fprintf(stderr, "[mouseui] drag from %d,%d (%d px after %lld ms): button released, touch takes over\n",
                  mui.down_x, mui.down_y, dist, ms);
          mui.drag = true;
          const uint64_t dx = static_cast<uint32_t>(mui.down_x), dy = static_cast<uint32_t>(mui.down_y);
          alive = call(pressed, {dx, dy, 0});
          if (alive) alive = call(moved, {static_cast<uint32_t>(q.x), static_cast<uint32_t>(q.y), dx, dy, 0});
          return true;
        }
        // Up: the button's own release when the mouse is still over it, otherwise a cancel.
        const bool over = button_at(q.x, q.y, false) == b;
        const uint64_t twin = mui.twin && last_hit_twin == mui.twin ? mui.twin : 0;  // (still there, under it)
        // A message (MessageAction, screen 12) takes the game's button handler back in every frame (0xee95bc) and keeps
        // the one it took it from at +0x88. With another screen opened over it (the town picture's preview over
        // "Sideshow Bob has been spotted", case portrait, 2026-12-16) that screen's first press answered the hidden
        // message instead: Save did nothing until a second click. The press goes to the kept handler; the message
        // takes over again in its next update. Handler is the message's object + 0x30.
        if (over && last_hit_menu > 12 && menu_since[12] && menu_since[last_hit_menu] > menu_since[12]) {
          const uint64_t handler = ui_rd8(B + 0x1afa340);
          const uint64_t kept = handler && ui_rd8(handler) == B + 0x1a14c78 ? ui_rd8(handler + 0x58) : 0;
          if (kept && ui_rd8(kept) > B && ui_rd8(kept) < B + 0x1b10000) {
            memcpy(reinterpret_cast<void*>(B + 0x1afa340), &kept, 8);
            fprintf(stderr, "[mouseui] screen %d lies over a message: the press goes to the screen\n", last_hit_menu);
          }
        }
        if (over) {
          if (twin) ui_guest(B + 0x13ff570, {twin});
          // (the lower one's press may have taken the upper one away: it is released only if it is still the one there)
          if (!twin || button_at(q.x, q.y, false) == b) ui_guest(B + 0x13ff570, {b});
        } else if (button_at(mui.down_x, mui.down_y, false) == b) {
          if (mui.twin && last_hit_twin == mui.twin) ui_guest(B + 0x13ff5dc, {mui.twin});
          ui_guest(B + 0x13ff5dc, {b});
        }
        fprintf(stderr, "[mouseui] frame %ld up %d,%d: %s\n", frames, q.x, q.y, over ? "button released (click)" : "cancelled");
        mui.button = mui.twin = 0;
        return true;
      };
      // Cutscene videos (local, 2026-12-02, Nick: a quest cutscene left his game on a black screen, "Play the
      // video"). The game asks Java to play dlc\NAME.mp4 (ScorpioJavaUtils.displayVideo, noted by the JNI layer)
      // and waits for the native ScorpioJNI.videoCompleteCallback(true), which runs the quest's completion
      // (0x12d3d1c: the TriggerVideoAction's callback 0x11fc2bc, then the video flag App +8 cleared and the sound
      // unmuted). As the Java does (ScorpioJavaUtils.playVideo): the video covers the game, fitted on black, while
      // it plays; videoVisibleCallback once it shows; a click or Back skips it when flags has 1 (otherwise clicks
      // do nothing, and Back goes to the game only when flags has 2); a file that cannot be played ends it at once
      // with true, so the quest goes on. stopVideoIfPlaying(z) from the game ends it with z.
      static arc::VideoPlayer video;
      static bool video_on = false, video_shown = false;
      static int video_flags = 0;
      static const uint64_t video_complete_cb = g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_videoCompleteCallback");
      static const uint64_t video_visible_cb = g_image.Lookup("Java_com_ea_simpsons_ScorpioJNI_videoVisibleCallback");
      auto video_end = [&](bool completed, const char* why) {
        if (video_on) video.Stop();
        video_on = false;
        fprintf(stderr, "[video] frame %ld: %s; videoCompleteCallback(%d)\n", frames, why, completed ? 1 : 0);
        if (alive) alive = call(video_complete_cb, {completed ? 1u : 0u});
      };
      {
        std::string vpath;
        int vflags = 0;
        if (arc::ShimTakeVideoRequest(&vpath, &vflags)) {
          if (video_on) {
            fprintf(stderr, "[video] frame %ld: already playing one; the new request is ignored (as on Android)\n",
                    frames);
          } else {
            std::string err;
            if (!vpath.empty() && video.Open(vpath, &err)) {
              video_on = true;
              video_shown = false;
              video_flags = vflags;
              synth_end("a video started");
              mui = MouseUi{};
              fprintf(stderr, "[video] frame %ld: playing %s (flags %d: %s)\n", frames, vpath.c_str(), vflags,
                      (vflags & 1) ? "a click or Back skips it" : "not skippable");
            } else {
              fprintf(stderr, "[video] cannot play \"%s\": %s\n", vpath.c_str(), vpath.empty() ? "no path" : err.c_str());
              video_end(true, "not played");
            }
          }
        }
        bool z = true;
        if (arc::ShimTakeVideoStop(&z)) video_end(z, "stopped by the game");
      }
      {
        int wx = 0, wy = 0;
        if (const int n = window.TakeListNotches(&wx, &wy)) {
          if (!video_on && !wheel_to_list(wx, wy, n)) window.DragForWheel(n, wx, wy);
        }
      }
      arc::Window::Pointer p;
      while (alive && window.NextPointer(&p)) {
        if (video_on) {
          // The video covers the game: no pointer reaches it. A press skips a skippable video.
          if (p.kind == arc::Window::Pointer::Down && (video_flags & 1)) video_end(true, "skipped by a click");
          continue;
        }
        if (mouse_to_ui(p)) {
          // Keep the HUD up as a touch does (Nick, 2026-12-03: the task list and buttons vanished soon after mouse
          // use, even right after closing a window). HUDHandler_Update 0x1255858 hides them once 10 s pass since
          // the time at [0x1ae0218] +0x70; the touch path stamps it, but a press here goes straight to the UI. So
          // stamp it with the game's own routine 0x123ec74 (what GameState_Enter calls), on presses and releases.
          static const bool keep_alive = [] { const char* v = getenv("ARC_MOUSE_HUD_KEEPALIVE"); return !(v && *v == '0'); }();
          if (keep_alive && p.kind != arc::Window::Pointer::Move) {
            if (const uint64_t input_time = ui_rd8(ctx.image_base + 0x1ae0218)) {
              ui_guest(ctx.image_base + 0x123ec74, {input_time});
              static long stamps = 0;
              if (++stamps <= 3)
                fprintf(stderr, "[mouseui] frame %ld: input time stamped (HUD keep-alive)\n", frames);
            }
          }
          continue;
        }
        const uint64_t x = static_cast<uint32_t>(p.x);
        const uint64_t y = static_cast<uint32_t>(p.y);
        const uint64_t fx = static_cast<uint32_t>(p.from_x);
        const uint64_t fy = static_cast<uint32_t>(p.from_y);
        const uint64_t id = static_cast<uint32_t>(p.id);  // finger index: 1 = second finger of a pinch
        if (p.kind == arc::Window::Pointer::Down)
          alive = call(pressed, {x, y, id});
        else if (p.kind == arc::Window::Pointer::Move)
          alive = call(moved, {x, y, fx, fy, id});
        else
          alive = call(released, {x, y, id});
      }
      if (trace_frames_until > 0 && frames >= trace_frames_until) {
        arc_trace_force(0);
        fprintf(stderr, "[trace] frame %ld: full guest trace off\n", frames);
        trace_frames_until = 0;
      }
      // The two holds (see SynthHold): a left press held still long enough becomes a touch press; a right-click hold
      // lets go when its time is up.
      if (alive && mouse_ui) {
        const auto now = std::chrono::steady_clock::now();
        if (synth.on && frames >= synth.until) synth_end("time");
        // Two frames as well as the time: a slow frame must not turn a click into a hold (run pick1: a traced frame
        // took longer than kHoldMs between a scripted press and its release).
        if (alive && mui.miss && !mui.pan && !touch_clicks && frames - mui.down_frame >= 2 &&
            now - mui.down_t >= std::chrono::milliseconds(kHoldMs)) {
          mui.miss = false;
          mui.drag = true;
          mui.still = true;
          fprintf(stderr, "[mouseui] frame %ld left held at %d,%d: touch press (the game's tap and hold)\n", frames,
                  mui.down_x, mui.down_y);
          alive = call(pressed, {static_cast<uint32_t>(mui.down_x), static_cast<uint32_t>(mui.down_y), 0});
        }
      }
      // ARC_AUTO_CONTINUE=<frames> (local, 2026-11-30): one centre tap that many frames after the game enters
      // FrontEndState_TapToContinue, so a player is not left facing a title screen that may draw nothing.
      // A frame-numbered --entry-at tap misses it: how long loading takes depends on the installed DLC.
      {
        static const char* const ac_s = getenv("ARC_AUTO_CONTINUE");
        static const long ac = ac_s ? strtol(ac_s, nullptr, 0) : -1;
        static long seen_at = -1;
        static int step = 0;  // 0 waiting, 1 pressed, 2 done
        if (alive && ac >= 0 && step < 2) {
          if (seen_at < 0 && arc::ShimTapToContinueSeen()) seen_at = frames;
          const uint64_t cx = static_cast<uint64_t>(window.width() / 2);
          const uint64_t cy = static_cast<uint64_t>(window.height() / 2);
          if (seen_at >= 0 && step == 0 && frames >= seen_at + ac) {
            fprintf(stderr, "[boot] tap to continue: auto tap at frame %ld\n", frames);
            alive = call(pressed, {cx, cy, 0});
            step = 1;
          } else if (step == 1) {
            alive = call(released, {cx, cy, 0});
            step = 2;
          }
        }
      }
      // ARC_MEM_STATS=1 (local, 2026-11-30): the shim's heap accounting every 10 seconds, with the frame; and
      // every 30 seconds a walk of the address space: committed private memory per allocation, compared with
      // the previous walk -- growth of allocations that already existed (a heap growing) versus new ones.
      {
        static const bool ms = getenv("ARC_MEM_STATS") != nullptr;
        static auto last = std::chrono::steady_clock::now();
        static auto last_walk = std::chrono::steady_clock::now();
        if (ms && std::chrono::steady_clock::now() - last >= std::chrono::seconds(10)) {
          last = std::chrono::steady_clock::now();
          {
            const std::time_t wall = std::time(nullptr);
            char hms[16] = "";
            std::tm local{};
            if (localtime_s(&local, &wall) == 0) std::strftime(hms, sizeof hms, "%H:%M:%S", &local);
            fprintf(stderr, "[memstats] %s frame %ld\n", hms, frames);
          }
          arc::ShimMemReport(stderr);
          arc::ShimGLReport(stderr);
#if defined(_WIN32)
          // ARC_AUDIO_PEEK=1 (local, 2026-11-30): the game's sound categories, live. Music manager at
          // libscorpio *0x1adff68: +0x4c / +0x50 the two volumes it was given (sfx / music sliders), +0x54 its
          // "push" flag, +0x60 the mixer. Mixer +0x28..+0x30: category pointers. Per category (0x13e6fec): +0x41
          // muted, +0x42 paused, +0x44 volume, +0x18 first node of its modifier set (value at node +0x28), +0x70 id.
          if (getenv("ARC_AUDIO_PEEK")) arc::ShimAudioReport(stderr);
          if (getenv("ARC_AUDIO_PEEK")) {
            auto readable = [](uint64_t p, size_t n) {
              MEMORY_BASIC_INFORMATION m;
              return p && VirtualQuery(reinterpret_cast<void*>(p), &m, sizeof m) && m.State == MEM_COMMIT &&
                     !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                     p + n <= reinterpret_cast<uint64_t>(m.BaseAddress) + m.RegionSize;
            };
            auto rd64 = [&](uint64_t p) { return readable(p, 8) ? *reinterpret_cast<uint64_t*>(p) : 0; };
            auto rdf = [&](uint64_t p) { return readable(p, 4) ? *reinterpret_cast<float*>(p) : -1.0f; };
            auto rd8 = [&](uint64_t p) { return readable(p, 1) ? *reinterpret_cast<uint8_t*>(p) : 0xff; };
            const uint64_t mgr = rd64(ctx.image_base + 0x1adff68);
            if (mgr) {
              fprintf(stderr, "[audiopeek] manager sfx %g music %g push %u\n", rdf(mgr + 0x4c), rdf(mgr + 0x50),
                      rd8(mgr + 0x54));
              const uint64_t mixer = rd64(mgr + 0x60);
              const uint64_t b = rd64(mixer + 0x28), e = rd64(mixer + 0x30);
              for (uint64_t p = b; mixer && p && p < e && p < b + 8 * 32; p += 8) {
                const uint64_t cat = rd64(p);
                if (!cat) continue;
                const uint64_t node = rd64(cat + 0x18);
                const uint64_t pair = rd64(cat + 0x60);  // the two master floats Category_EffectiveGain multiplies in
                fprintf(stderr,
                        "[audiopeek]   category %#llx id %#llx muted %u paused %u volume %g first-modifier %g%s master %g x %g\n",
                        (unsigned long long)cat, (unsigned long long)rd64(cat + 0x70), rd8(cat + 0x41),
                        rd8(cat + 0x42), rdf(cat + 0x44), node && node != cat + 0x10 ? rdf(node + 0x28) : -2.0f,
                        node == cat + 0x10 ? " (no modifiers)" : "", rdf(pair), rdf(pair + 4));
                // Its live sound instances (vector +0x78..+0x80); Sound_ApplyGain multiplies the category gain by
                // the instance's own volume at +0x0 and passes the source index at +0x8.
                const uint64_t ib = rd64(cat + 0x78), ie = rd64(cat + 0x80);
                for (uint64_t q = ib; ib && q < ie && q < ib + 8 * 8; q += 8) {
                  const uint64_t inst = rd64(q);
                  if (!inst) continue;
                  const uint32_t raw = readable(inst, 4) ? *reinterpret_cast<uint32_t*>(inst) : 0;
                  fprintf(stderr, "[audiopeek]     instance %#llx volume %g (bits %#x) index %u\n",
                          (unsigned long long)inst, rdf(inst), raw,
                          readable(inst + 8, 4) ? *reinterpret_cast<uint32_t*>(inst + 8) : 0xffffffffu);
                }
              }
            }
          }
#endif
        }
#if defined(_WIN32)
        if (ms && std::chrono::steady_clock::now() - last_walk >= std::chrono::seconds(30)) {
          last_walk = std::chrono::steady_clock::now();
          static std::map<uint64_t, uint64_t> prev;
          std::map<uint64_t, uint64_t> now;
          MEMORY_BASIC_INFORMATION mbi;
          for (uint8_t* p = nullptr; VirtualQuery(p, &mbi, sizeof mbi) == sizeof mbi;
               p = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize) {
            if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE)
              now[reinterpret_cast<uint64_t>(mbi.AllocationBase)] += mbi.RegionSize;
            if (reinterpret_cast<uint64_t>(mbi.BaseAddress) + mbi.RegionSize < reinterpret_cast<uint64_t>(mbi.BaseAddress))
              break;
          }
          uint64_t total = 0, grown = 0, fresh = 0, gone = 0;
          long n_fresh = 0, n_gone = 0;
          std::map<uint64_t, long> fresh_sizes;  // MB bucket -> count
          std::vector<std::pair<int64_t, uint64_t>> growers;
          for (const auto& kv : now) {
            total += kv.second;
            auto it = prev.find(kv.first);
            if (it == prev.end()) {
              fresh += kv.second;
              ++n_fresh;
              ++fresh_sizes[kv.second >> 20];
            } else if (kv.second > it->second) {
              grown += kv.second - it->second;
              growers.push_back({static_cast<int64_t>(kv.second - it->second), kv.first});
            }
          }
          for (const auto& kv : prev)
            if (!now.count(kv.first)) { gone += kv.second; ++n_gone; }
          if (!prev.empty()) {
            fprintf(stderr,
                    "[vmwalk] frame %ld: private committed %llu MB in %zu allocations; since last: existing grew %llu MB, "
                    "%ld new (%llu MB), %ld released (%llu MB)\n",
                    frames, (unsigned long long)(total >> 20), now.size(), (unsigned long long)(grown >> 20), n_fresh,
                    (unsigned long long)(fresh >> 20), n_gone, (unsigned long long)(gone >> 20));
            std::sort(growers.begin(), growers.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (size_t i = 0; i < growers.size() && i < 4; ++i) {
              // What the allocation is: its whole span (reserved too), the protection it was created with, and
              // whether it has a guard page -- a thread stack does.
              uint64_t span = 0;
              int guards = 0;
              DWORD alloc_protect = 0;
              MEMORY_BASIC_INFORMATION r;
              for (uint8_t* q = reinterpret_cast<uint8_t*>(growers[i].second);
                   VirtualQuery(q, &r, sizeof r) == sizeof r &&
                   reinterpret_cast<uint64_t>(r.AllocationBase) == growers[i].second;
                   q = static_cast<uint8_t*>(r.BaseAddress) + r.RegionSize) {
                span += r.RegionSize;
                alloc_protect = r.AllocationProtect;
                if (r.Protect & PAGE_GUARD) ++guards;
              }
              fprintf(stderr,
                      "[vmwalk]   grew %+lld KB: allocation %#llx (now %llu MB of %llu MB reserved, created %#lx, %d guard)\n",
                      (long long)(growers[i].first >> 10), (unsigned long long)growers[i].second,
                      (unsigned long long)(now[growers[i].second] >> 20), (unsigned long long)(span >> 20),
                      alloc_protect, guards);
            }
            int shown = 0;
            for (auto it = fresh_sizes.rbegin(); it != fresh_sizes.rend() && shown < 4; ++it, ++shown)
              fprintf(stderr, "[vmwalk]   new: %ld x %llu-%llu MB\n", it->second, (unsigned long long)it->first,
                      (unsigned long long)it->first + 1);
          }
          prev.swap(now);
          // Which Windows heap is it: committed bytes per heap (HeapSummary), marking the CRT's and the process
          // heap, and which heap the biggest grower belongs to.
          // OPT-IN ONLY (ARC_HEAP_SUMMARY=1), local 2026-11-30: HeapSummary takes each heap's lock, including the
          // graphics driver's and Windows' own heaps, on the window thread. Twice in Nick's play sessions, shortly
          // after a maximize, the window thread stopped here for good (hang report 18:03, call at main+0x5522)
          // while the game thread sat idle waiting for its next frame: a thread holding one of those heap locks
          // needed the window thread to answer, and it was stuck waiting for the lock. Never on in play-native.
          static const bool heap_summary = [] {
            const char* e = getenv("ARC_HEAP_SUMMARY");
            return e && *e == '1';
          }();
          HANDLE heaps[64];
          const DWORD nh = heap_summary ? GetProcessHeaps(64, heaps) : 0;
          const HANDLE crt = reinterpret_cast<HANDLE>(_get_heap_handle());
          const HANDLE proc = GetProcessHeap();
          for (DWORD i = 0; i < nh && i < 64; ++i) {
            HEAP_SUMMARY hs{};
            hs.cb = sizeof hs;
            if (!HeapSummary(heaps[i], 0, &hs)) continue;
            if (hs.cbCommitted < (16u << 20)) continue;
            fprintf(stderr, "[vmwalk]   heap %p%s%s: committed %llu MB, allocated %llu MB\n", heaps[i],
                    heaps[i] == crt ? " (CRT)" : "", heaps[i] == proc ? " (process)" : "",
                    (unsigned long long)(hs.cbCommitted >> 20), (unsigned long long)(hs.cbAllocated >> 20));
          }
        }
#endif
      }
      // Resume, as Android does (local, 2026-11-30): a phone calls BGCoreJNIBridge.resume when the app comes to the
      // front, and the port never did. Every sound category stayed flagged muted (+0x41, read by the gain
      // computation 0x13e6fec), so music never played. Called once, at the first frame after "Load Completed",
      // when the categories exist. ARC_NO_RESUME=1 skips it.
      {
        static bool resumed = getenv("ARC_NO_RESUME") != nullptr;
        if (alive && !resumed && arc::ShimLoadCompleted()) {
          resumed = true;
          const uint64_t resume_fn = g_image.Lookup((std::string(kBridge) + "resume").c_str());
          alive = !resume_fn || call(resume_fn, {});
          fprintf(stderr, "[boot] resume called at frame %ld%s\n", frames, resume_fn ? "" : " (not found)");
        }
      }
      // ARC_FONT_REBUILD_AFTER_LOAD=1 (local, 2026-11-30): run the game's own font rebuild once, on this thread,
      // at the first frame boundary after "Load Completed" -- the same calls, in the same order, that
      // libscorpio 0x7a2d0c makes when the server's CustomFontEnabled changes the font flag:
      //   x = 0x13c86c8() (the font manager); 0x9d55cc(x) (clears its file cache at +0x108);
      //   0x9d5738(x) (registers the fonts again); y = 0xe955ec(); 0xa603bc(y).
      // Why: DLCTask unmounts and remounts core/res-core after the first fonts were opened, and the font file
      // cache keeps entries from the closed archive. The game only rebuilds when the flag changes, and with
      // CustomFontEnabled=0 (Helvetica, what MuMu shows) it never does here -- the server's config arrives
      // before DLCTask -- so the first new font size (the Daily Task menu's) reads 0 bytes, FreeType gives no
      // face, and 0x1427be4 reads through null.
      {
        static const char* const fr_s = getenv("ARC_FONT_REBUILD_AFTER_LOAD");
        static bool fr_done = !(fr_s && *fr_s && *fr_s != '0');
        // Also right after each DLCTask (local, 2026-12-01; ARC_FONT_REBUILD_AFTER_DLC=0 turns it off): the
        // remount happens at the first DLCTask, before the title screen, so text drawn in a new font size before
        // the town load (title play bar, login screens, dialog buttons) read 0 bytes and drew nothing.
        static const bool after_dlc = [] {
          const char* e = getenv("ARC_FONT_REBUILD_AFTER_DLC");
          return !(e && *e == '0');
        }();
        static bool in_dlc = false;
        bool dlc_ended = false;
        if (after_dlc && fr_s && *fr_s && *fr_s != '0') {
          char st[64];
          arc::ShimCurrentStage(st, sizeof st);
          const bool now_dlc = strcmp(st, "DLCTask") == 0;
          if (in_dlc && !now_dlc) dlc_ended = true;
          in_dlc = now_dlc;
        }
        // The F1 panel's Game Font (2026-12-03): the same rebuild, mid-game, once the town has loaded. Taken only then,
        // so a change made earlier waits for the load's own rebuild (which reads the live value too).
        const bool panel_font = fr_done && arc::ShimLoadCompleted() && arc::SettingsPanelTakeFontChange();
        if (alive && ((!fr_done && arc::ShimLoadCompleted()) || dlc_ended || panel_font)) {
          if (arc::ShimLoadCompleted()) fr_done = true;
          auto plain = [&](uint64_t off, uint64_t x0, bool* ok) -> uint64_t {
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = x0;
            EntryCall c{};
            call_guest(ctx.image_base + off, &c);
            if (c.rc != 0) {
              *ok = false;
              fprintf(stderr, "[boot] font rebuild: call %#llx failed (rc %d)\n",
                      static_cast<unsigned long long>(off), c.rc);
            }
            return ctx.x[0];
          };
          // ARC_FONT=helvetica | game (local, 2026-12-01; settings.ini "Font"): the player's choice of font,
          // whatever the server's CustomFontEnabled keys say (Project Springfield sets them all to 1, the local
          // server to 0). The choice is the byte FontChooser 0x9d965c reads, settings object *0x1adea98 + 0x6e
          // (0 = helveticaneue.ttf, 1 = comiccrazyrevised.otf); it is set here, just before the game's own
          // rebuild below registers the fonts again. Unset: the server decides, as before.
          // Read live (the F1 panel). The server's own value is kept from before the first override, so "Let the
          // server decide" (ARC_FONT unset) can put it back.
          {
            static int server_flag = -1;
            const char* font = arc::LiveSetting("ARC_FONT");
            uint64_t settings = 0;
            memcpy(&settings, reinterpret_cast<const void*>(ctx.image_base + 0x1adea98), 8);
            if (settings && ReadableHere(reinterpret_cast<const void*>(settings + 0x6e), 1)) {
              auto* flag = reinterpret_cast<volatile uint8_t*>(settings + 0x6e);
              if (font && *font) {
                if (server_flag < 0) server_flag = *flag;
                const uint8_t want = strcmp(font, "game") == 0 ? 1 : 0;
                fprintf(stderr, "[boot] font choice %s: flag was %d, set to %d\n", font, *flag, want);
                *flag = want;
              } else if (server_flag >= 0) {
                fprintf(stderr, "[boot] font choice: the server's (flag %d)\n", server_flag);
                *flag = static_cast<uint8_t>(server_flag);
              }
            }
          }
          bool ok = true;
          const uint64_t x = plain(0x13c86c8, 0, &ok);
          if (ok) plain(0x9d55cc, x, &ok);
          if (ok) plain(0x9d5738, x, &ok);
          const uint64_t y = ok ? plain(0xe955ec, 0, &ok) : 0;
          if (ok) plain(0xa603bc, y, &ok);
          fprintf(stderr, "[boot] font rebuild (%s) at frame %ld: %s\n",
                  panel_font ? "settings panel" : dlc_ended ? "after DLCTask" : "after load", frames,
                  ok ? "done" : "FAILED");
          if (!ok) alive = false;
        }
      }
      if (!alive) break;
      // Where a --entry-at=frame:N step belongs: after this frame's events,
      // before anything is drawn for it. Android hands an engine its lifecycle
      // messages and the engine acts on them at the top of a frame, so a call
      // made here is not the same call made before the loop -- which is the
      // whole reason for being able to say which.
      //
      // The observation is PvZ2Native's (OptiJuegos, MIT): its lifecycle
      // driver queues an AndroidAppEvent and drains the queue at the top of
      // every onDrawFrame rather than acting when the call arrives. No code
      // from it is used here; the scheduling idea is theirs.
      for (size_t i = 0; i < entries.size(); ++i)
        if (!issued[i] && entries[i].at_frame == frames + 1) {
          issued[i] = 1;
          if (!run_entry(entries[i])) return 1;
        }
      // ARC_WINDOW_SCRIPT (local, 2026-11-30): scripted window actions for tests, "FRAME:ACTION,..." with
      // ACTION one of maximize, restore, minimize, size=WxH, or shot=FILE.ppm (a screenshot of that frame).
      // E.g. "1300:shot=a.ppm,1310:maximize,1400:shot=b.ppm,1410:restore,1500:shot=c.ppm".
      {
        struct WinStep { long frame; std::string action; };
        // base: added to every step's frame (0 for ARC_WINDOW_SCRIPT, the current frame for a steps file).
        auto parse_steps = [](const char* s, long base) {
          std::vector<WinStep> out;
          for (const char* p = s; p && *p;) {
            const char* comma = strchr(p, ',');
            const std::string item(p, comma ? comma - p : strlen(p));
            const size_t colon = item.find(':');
            if (colon != std::string::npos) {
              const long f = base + strtol(item.c_str(), nullptr, 10);
              const std::string act = item.substr(colon + 1);
              // tap=XxY (test tooling, 2026-12-01): press at X,Y (window pixels) on this frame, release two
              // frames later, like _run.cmd's taps but without its command-line length limit (long soaks).
              if (act.rfind("tap=", 0) == 0) {
                out.push_back({f, "press=" + act.substr(4)});
                out.push_back({f + 2, "release=" + act.substr(4)});
              } else if (act.rfind("tapindicator=", 0) == 0) {
                // tapindicator=TYPE/N/FX/FY (test tooling, 2026-12-02): a TOUCH tap (the game's own touch entries,
                // not the mouse path) at fraction FX, FY of the box of the Nth drawn on-screen indicator of that
                // type; fractions outside 0..1 land outside the box. For checking where the game accepts a tap.
                out.push_back({f, "tapinddown=" + act.substr(13)});
                out.push_back({f + 2, "tapindup"});
              } else if (act.rfind("clickindicator=", 0) == 0) {
                // clickindicator=TYPE (test tooling, 2026-12-02): a mouse click on the centre of a drawn indicator of
                // that type (any for the first drawn one), found when the step runs; the release two frames later.
                // clickindicator=TYPE/DX/DY: DX, DY pixels from the centre of its icon instead.
                out.push_back({f, "mdownind=" + act.substr(15)});
                out.push_back({f + 2, "mupind"});
              } else if (act.rfind("clickid=", 0) == 0) {
                // clickid=HEX (test tooling, 2026-12-16): the same on the highest button on screen whose id is HEX or
                // one of the 63 after it (a list's rows count up from one id), wherever its window opened.
                out.push_back({f, "mdownid=" + act.substr(8)});
                out.push_back({f + 2, "mupid"});
              } else if (act.rfind("click=", 0) == 0) {
                // click=XxY (test tooling, 2026-12-02): the same through the window's mouse queue (mdown / mup),
                // so the mouse path (ARC_MOUSE_UI) sees it as a real click.
                out.push_back({f, "mdown=" + act.substr(6)});
                out.push_back({f + 2, "mup=" + act.substr(6)});
              } else {
                out.push_back({f, act});
              }
            }
            p = comma ? comma + 1 : p + strlen(p);
          }
          return out;
        };
        static std::vector<WinStep> steps = parse_steps(getenv("ARC_WINDOW_SCRIPT"), 0);
        // ARC_STEPS_FILE=PATH (test tooling, 2026-12-03): steps added while a run goes, so a test can look at a
        // screenshot before choosing its next click. Checked every 10 frames; the file holds steps in the
        // ARC_WINDOW_SCRIPT form with frames counted from when it is read ("5:click=100x200,30:shot=a.ppm"), and is
        // deleted once read. A run meant for this needs a frame count long enough to wait in.
        {
          static const char* const steps_file = getenv("ARC_STEPS_FILE");
          if (steps_file && *steps_file && frames % 10 == 0) {
            if (FILE* f = fopen(steps_file, "rb")) {
              std::string text;
              char buf[1024];
              for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
              fclose(f);
              remove(steps_file);
              while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
              const std::vector<WinStep> more = parse_steps(text.c_str(), frames);
              steps.insert(steps.end(), more.begin(), more.end());
              fprintf(stderr, "[script] frame %ld: %zu steps from %s: %s\n", frames, more.size(), steps_file,
                      text.c_str());
            }
          }
        }
#if defined(_WIN32)
        {
          static const char* const hw = getenv("ARC_HWWATCH");
          static const long hw_frame = [] {
            const char* s = getenv("ARC_HWWATCH_FRAME");
            return s ? strtol(s, nullptr, 10) : 1L;
          }();
          if (hw && frames + 1 == hw_frame) {
            uint64_t addr[4] = {};
            int len[4] = {};
            int n = 0;
            if (strncmp(hw, "ptr:", 4) == 0) {
              // "ptr:0xGLOBAL+0xOFF[:LEN]": the object a libscorpio global points at, plus an offset. E.g.
              // ptr:0x1b009f0+0x5c:8 is the current renderer's (BGOGLES2Renderer) stored width and height.
              char* end = nullptr;
              const uint64_t global = strtoull(hw + 4, &end, 16);
              uint64_t field = 0;
              int flen = 8;
              if (end && *end == '+') field = strtoull(end + 1, &end, 16);
              if (end && *end == ':') flen = static_cast<int>(strtol(end + 1, nullptr, 10));
              uint64_t obj = 0;
              if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + global), 8))
                memcpy(&obj, reinterpret_cast<const void*>(ctx.image_base + global), 8);
              if (obj) {
                addr[0] = obj + field; len[0] = flen;
                n = 1;
              }
              fprintf(stderr, "[hwwatch] global %#llx -> object %#llx\n", static_cast<unsigned long long>(global),
                      static_cast<unsigned long long>(obj));
            } else if (strncmp(hw, "ui+", 3) == 0) {
              // "ui+0xOFF[:LEN]": a field of the MenuManager itself (global 0x1ae0128), e.g. ui+0x2d8 is the
              // slot of menu id 75 (slots at +0x80 + id*8).
              char* end = nullptr;
              const uint64_t field = strtoull(hw + 3, &end, 16);
              int flen = 8;
              if (end && *end == ':') flen = static_cast<int>(strtol(end + 1, nullptr, 10));
              uint64_t mgr = 0;
              memcpy(&mgr, reinterpret_cast<const void*>(ctx.image_base + 0x1ae0128), 8);
              if (mgr) {
                addr[0] = mgr + field; len[0] = flen;
                n = 1;
              }
              fprintf(stderr, "[hwwatch] UI manager %#llx\n", static_cast<unsigned long long>(mgr));
            } else if (strncmp(hw, "hud", 3) == 0) {
              // "hud" or "hud+0xOFF[:LEN]": a field of CustomHUDMenu (default +0x94, 8 bytes).
              uint64_t field = 0x94;
              int flen = 8;
              if (hw[3] == '+') {
                char* end = nullptr;
                field = strtoull(hw + 4, &end, 16);
                if (end && *end == ':') flen = static_cast<int>(strtol(end + 1, nullptr, 10));
              }
              // CustomHUDMenu's size field: UI manager (global 0x1ae0128) slot +0x90 -> object +0x94 (2 floats),
              // written by the UI resize handler 0x12928e8. Who reads it is who lays the HUD out.
              uint64_t mgr = 0, hud = 0;
              if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1ae0128), 8))
                memcpy(&mgr, reinterpret_cast<const void*>(ctx.image_base + 0x1ae0128), 8);
              if (mgr && ReadableHere(reinterpret_cast<const void*>(mgr + 0x90), 8))
                memcpy(&hud, reinterpret_cast<const void*>(mgr + 0x90), 8);
              if (hud) {
                addr[0] = hud + field; len[0] = flen;
                n = 1;
              }
              fprintf(stderr, "[hwwatch] UI manager %#llx, CustomHUDMenu %#llx\n",
                      static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(hud));
            } else if (strcmp(hw, "screen") == 0) {
              // The size OGLESInit / OGLESResize store: App_Get (0x13c8e84) -> [App + 0x350] -> +0x60 and +0x70.
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              EntryCall c{};
              call_guest(ctx.image_base + 0x13c8e84, &c);
              const uint64_t app = c.rc == 0 ? ctx.x[0] : 0;
              uint64_t disp = 0;
              if (app && ReadableHere(reinterpret_cast<const void*>(app + 0x350), 8))
                memcpy(&disp, reinterpret_cast<const void*>(app + 0x350), 8);
              if (disp) {
                addr[0] = disp + 0x60; len[0] = 8;
                addr[1] = disp + 0x70; len[1] = 8;
                n = 2;
              }
              fprintf(stderr, "[hwwatch] App %#llx, display %#llx\n", static_cast<unsigned long long>(app),
                      static_cast<unsigned long long>(disp));
            } else {
              for (const char* p = hw; *p && n < 4;) {
                char* end = nullptr;
                addr[n] = strtoull(p, &end, 16);
                len[n] = 8;
                if (end && *end == ':') len[n] = static_cast<int>(strtol(end + 1, &end, 10));
                if (addr[n]) ++n;
                p = end && *end ? end + 1 : p + strlen(p);
              }
            }
            const bool armed = n && ArmHwWatch(addr, len, n);
            if (armed && getenv("ARC_HWWATCH_ALL")) {
              for (int k = 0; k < n && k < 4; ++k) { g_hw_all_addr[k] = addr[k]; g_hw_all_len[k] = len[k]; }
              g_hw_all_n = n;
            }
            for (int i = 0; i < n; ++i)
              fprintf(stderr, "[hwwatch] watch %d: %#llx, %d bytes, read or write -- %s\n", i,
                      static_cast<unsigned long long>(addr[i]), len[i], armed ? "armed" : "NOT armed");
          }
        }
#endif
#if defined(_WIN32)
        // ARC_UI_DUMP=N (local, 2026-11-30, UI groundwork): at frame N, walk every showing menu's element tree
        // from its root (menu +0x10) and print each element: depth, address, vtable (image offset; tools\re.py
        // class VTABLE+0x10 names it), translation (+0x14 x, +0x24 y; written by SetPosition 0x13fb7f0),
        // scale (+0x70, +0x74), drawable byte (+0xd1), flags (+0xb0). Children: element +0x138 -> +0xe0 is a
        // vector (begin, end) of child pointers, the list the render walk 0x13fc224 follows. Static reading so
        // far; this dump is how it gets confirmed. Every read is checked.
        {
          // One frame or several, comma-separated (e.g. before and after a scripted resize).
          static const std::vector<long> dump_frames = [] {
            std::vector<long> out;
            for (const char* p = getenv("ARC_UI_DUMP"); p && *p;) {
              char* end = nullptr;
              const long f = strtol(p, &end, 10);
              if (end == p) break;
              out.push_back(f);
              p = *end ? end + 1 : end;
            }
            return out;
          }();
          if (std::find(dump_frames.begin(), dump_frames.end(), frames + 1) != dump_frames.end()) {
            fprintf(stderr, "[uidump] frame %ld, screen %dx%d\n", frames + 1, window.width(), window.height());
            const uint64_t base = ctx.image_base;
            auto rd8 = [](uint64_t at, uint64_t* v) {
              if (!at || !ReadableHere(reinterpret_cast<const void*>(at), 8)) return false;
              memcpy(v, reinterpret_cast<const void*>(at), 8);
              return true;
            };
            auto rdf = [](uint64_t at) -> float {
              float f = 0;
              if (at && ReadableHere(reinterpret_cast<const void*>(at), 4)) memcpy(&f, reinterpret_cast<const void*>(at), 4);
              return f;
            };
            auto rdb = [](uint64_t at) -> int {
              return at && ReadableHere(reinterpret_cast<const void*>(at), 1) ? *reinterpret_cast<const uint8_t*>(at) : -1;
            };
            long printed = 0;
            std::function<void(uint64_t, int)> walk = [&](uint64_t node, int depth) {
              if (!node || depth > 24 || printed > 4000) return;
              uint64_t vt = 0;
              if (!rd8(node, &vt)) return;
              uint32_t flags = 0;
              if (ReadableHere(reinterpret_cast<const void*>(node + 0xb0), 4)) memcpy(&flags, reinterpret_cast<const void*>(node + 0xb0), 4);
              fprintf(stderr, "[uidump] %*s%#llx vt +%#llx pos %.0f,%.0f scale %.3f,%.3f draw %d flags %#x\n", depth * 2, "",
                      static_cast<unsigned long long>(node), static_cast<unsigned long long>(vt >= base ? vt - base : vt),
                      rdf(node + 0x14), rdf(node + 0x24), rdf(node + 0x70), rdf(node + 0x74), rdb(node + 0xd1), flags);
              ++printed;
              // Children (confirmed by BGMenuContainer's methods: ldr x19, [x0, #0xe0]; ldp x11, x9, [x19]):
              // node +0xe0 points at a list whose first two words are begin and end. Accepted only if every
              // entry is an object whose vtable lies in the image's data (0x1900000..0x1b10000), not code.
              auto children_at = [&](uint64_t list) -> bool {
                uint64_t b = 0, e = 0;
                if (!rd8(list, &b) || !rd8(list + 8, &e)) return false;
                if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return false;
                for (uint64_t p = b; p < e; p += 8) {
                  uint64_t child = 0, cvt = 0;
                  if (!rd8(p, &child) || !rd8(child, &cvt)) return false;
                  if (cvt < base + 0x1900000 || cvt > base + 0x1b10000) return false;
                }
                for (uint64_t p = b; p < e; p += 8) {
                  uint64_t child = 0;
                  if (rd8(p, &child)) walk(child, depth + 1);
                }
                return true;
              };
              uint64_t list = 0, holder = 0;
              if (rd8(node + 0xe0, &list) && list && children_at(list)) return;
              if (rd8(node + 0x138, &holder) && holder && rd8(holder + 0xe0, &list) && list) children_at(list);
            };
            uint64_t mgr = 0;
            rd8(base + 0x1ae0128, &mgr);
            for (int id = 0; mgr && id <= 0x9a; ++id) {
              uint64_t menu = 0, root = 0;
              if (!rd8(mgr + 0x80 + id * 8, &menu) || !menu) continue;
              if (rdb(menu + 0xa5) != 1) continue;
              uint64_t mvt = 0;
              rd8(menu, &mvt);
              rd8(menu + 0x10, &root);
              fprintf(stderr, "[uidump] menu %d %#llx vt +%#llx root %#llx size %.0fx%.0f\n", id,
                      static_cast<unsigned long long>(menu), static_cast<unsigned long long>(mvt - base),
                      static_cast<unsigned long long>(root), rdf(menu + 0x94), rdf(menu + 0x98));
              walk(root, 1);
            }
            fprintf(stderr, "[uidump] end (%ld elements)\n", printed);
          }
        }
        // ARC_PEEK_UI=N (local, 2026-11-30): at frame N, print the UI manager the renderer's resize notifies
        // (global at libscorpio 0x1ae0128; resize handler 0x12928e8) and every child in its table at +0x80 to
        // +0x558, each as "slot, object, vtable offset". tools\re.py class VTABLE+0x10 names the class.
        {
          static const long peek = [] {
            const char* s = getenv("ARC_PEEK_UI");
            return s ? strtol(s, nullptr, 10) : -1L;
          }();
          if (frames + 1 == peek) {
            const uint64_t base = ctx.image_base;
            uint64_t mgr = 0, vt = 0;
            if (ReadableHere(reinterpret_cast<const void*>(base + 0x1ae0128), 8))
              memcpy(&mgr, reinterpret_cast<const void*>(base + 0x1ae0128), 8);
            auto rd = [](uint64_t at, size_t n) { return at && ReadableHere(reinterpret_cast<const void*>(at), n); };
            if (rd(mgr, 8)) memcpy(&vt, reinterpret_cast<const void*>(mgr), 8);
            fprintf(stderr, "[peekui] manager %#llx vtable +%#llx, size %d x %d\n",
                    static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(vt ? vt - base : 0),
                    rd(mgr + 0x598, 8) ? *reinterpret_cast<const int*>(mgr + 0x598) : 0,
                    rd(mgr + 0x598, 8) ? *reinterpret_cast<const int*>(mgr + 0x59c) : 0);
            for (uint64_t off = 0x80; off < 0x558; off += 8) {  // the manager itself has no vtable
              if (!rd(mgr + off, 8)) continue;
              const uint64_t child = *reinterpret_cast<const uint64_t*>(mgr + off);
              if (!rd(child, 8) || !rd(child + 0x94, 8)) continue;
              const uint64_t cvt = *reinterpret_cast<const uint64_t*>(child);
              const float* sz = reinterpret_cast<const float*>(child + 0x94);
              fprintf(stderr, "[peekui]   slot +%#llx  object %#llx  vtable +%#llx  size %.0f x %.0f\n",
                      static_cast<unsigned long long>(off), static_cast<unsigned long long>(child),
                      static_cast<unsigned long long>(cvt - base), sz[0], sz[1]);
            }
          }
        }
#endif
        // Game actions in the test script, so a test needs no taps (local, 2026-11-30, Nick: "open the shop,
        // close a window, fire a debug message, without tapping"):
        //   mark=TEXT   a "[mark] frame N TEXT" line in the log, to line test steps up with what follows
        //   back        Android's Back key (keyPressed / keyReleased 4), the game's own back handling
        //   key=N       any Android key code the same way
        //   show=ID     MenuManager::ShowMenu(manager, ID, no provider, 0, 0, 0) -- raw: a screen that needs a
        //               provider or setup may misbehave; prefer the game's own route when there is one
        //   hide=ID     MenuManager::HideMenu(manager, menu, ID) for a showing menu
        //   menus       list the showing menus by id
        auto game_action = [&](const std::string& a) -> bool {
          auto guest = [&](uint64_t addr, std::initializer_list<uint64_t> args) -> bool {
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            int i = 0;
            for (uint64_t v : args) ctx.x[i++] = v;
            EntryCall c{};
            call_guest(addr, &c);
            return c.rc == 0;
          };
          uint64_t mgr = 0;
          memcpy(&mgr, reinterpret_cast<const void*>(ctx.image_base + 0x1ae0128), 8);
          if (a.rfind("mark=", 0) == 0) {
            fprintf(stderr, "[mark] frame %ld %s\n", frames + 1, a.c_str() + 5);
            return true;
          }
          // traceframes=N (2026-12-02): every guest function entered in the next N frames, one "[fn]" line each,
          // for comparing what two inputs run (the count method). Ended by the frame loop (trace_frames_until).
          // playvideo=NAME[:FLAGS] (test tooling, 2026-12-02): the game's own video start 0x12d34c8(path, "mp4",
          // callback argument 0, callback 0, flags) for ASSET_ROOT\dlc\NAME, as TriggerVideoAction calls it but with
          // no quest completion behind it: the game mutes its sound and asks Java (the port) to play the file.
          if (a.rfind("playvideo=", 0) == 0) {
            static std::string vpath, vext = "mp4";
            std::string spec = a.substr(10);
            int flags = 1;
            const size_t colon = spec.find(':');
            if (colon != std::string::npos) {
              flags = atoi(spec.c_str() + colon + 1);
              spec.resize(colon);
            }
            const char* root = arc::ShimAssetRoot();
            vpath = std::string(root ? root : "") + "/dlc/" + spec;
            const bool ok = guest(ctx.image_base + 0x12d34c8, {reinterpret_cast<uint64_t>(vpath.c_str()),
                                                              reinterpret_cast<uint64_t>(vext.c_str()), 0, 0,
                                                              static_cast<uint64_t>(flags)});
            fprintf(stderr, "[script] playvideo %s flags %d: %s\n", vpath.c_str(), flags, ok ? "started" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          // runscript=PACKAGE:NAME (tests, 2026-12-16): run one of the game's scripts, as the town picture's preview runs
          // its tip (0x9a9da4..0x9a9f24): a script reference (0x106dce4) set from the text (0x106e0d0), an empty
          // argument list (0xf76960), ScriptManager_Run 0xf78110, then both taken down again.
          if (a.rfind("runscript=", 0) == 0) {
            static std::string name;
            name = a.substr(10);
            alignas(16) static uint8_t ref[0x100];
            alignas(16) static uint64_t text[3], args[3];
            memset(ref, 0, sizeof ref);
            memset(args, 0, sizeof args);
            text[0] = reinterpret_cast<uint64_t>(name.c_str());  // the game's string: text, its end, the end of its room
            text[1] = text[0] + name.size();
            text[2] = text[1] + 1;
            const uint64_t B = ctx.image_base, r = reinterpret_cast<uint64_t>(ref), l = reinterpret_cast<uint64_t>(args);
            const uint64_t scripts = ui_rd8(B + 0x1adf7e8);
            const bool ok = scripts && guest(B + 0x106dce4, {r}) && guest(B + 0x106e0d0, {r, reinterpret_cast<uint64_t>(text)}) &&
                            guest(B + 0xf76960, {l, 0}) && guest(B + 0xf78110, {scripts, r, 0, l, 0, 1, 0, 0}) &&
                            guest(B + 0xf77088, {l}) && (!args[0] || guest(B + 0x19bdd50, {args[0]})) && guest(B + 0x106dd48, {r});
            fprintf(stderr, "[script] runscript %s: %s\n", name.c_str(), ok ? "run" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          // playsound=NAME (tests, 2026-12-16): a sound by name as a script's sound action plays it: found in the game's
          // sound set (0x1adf8b0 +0x100) by 0x10a3500(set, name, name, default), which makes one when there is none, then
          // played by 0x7247b0(sound).
          if (a.rfind("playsound=", 0) == 0) {
            static std::string name;
            name = a.substr(10);
            const uint64_t B = ctx.image_base, sounds = ui_rd8(B + 0x1adf8b0), set = sounds ? ui_rd8(sounds + 0x100) : 0;
            const uint64_t text = reinterpret_cast<uint64_t>(name.c_str());
            bool ok = set && guest(B + 0x10a3500, {set, text, text, B + 0x1adffa0});
            const uint64_t sound = ok ? ctx.x[0] : 0;
            ok = sound && guest(B + 0x7247b0, {sound});
            fprintf(stderr, "[script] playsound %s: %s\n", name.c_str(), ok ? "done" : "FAILED");
            return true;
          }
          // whatat=XxY: everything under window point X,Y (what_at, "[whatat]" lines).
          if (a.rfind("whatat=", 0) == 0) {
            int wx = 0, wy = 0;
            if (sscanf(a.c_str() + 7, "%dx%d", &wx, &wy) == 2) {
              fprintf(stderr, "[whatat] frame %ld at %d,%d\n", frames, wx, wy);
              what_at(wx, wy, true);
            }
            return true;
          }
          if (a.rfind("whatdump", 0) == 0) {
            // whatdump=XxY (tests, 2026-12-03, pop-outs): remember the building under the point (the game's own pick,
            // else the movable footprint) and print its first 0x400 bytes as words; whatdump alone prints the
            // remembered one again (after camera moves), for diffing a building between frames.
            static uint64_t kept = 0;
            int wx = 0, wy = 0;
            if (sscanf(a.c_str(), "whatdump=%dx%d", &wx, &wy) == 2) {
              const WhatAt w = what_at(wx, wy, false);
              kept = w.building ? w.building : w.movable;
            }
            if (kept && ReadableHere(reinterpret_cast<const void*>(kept), 0x400)) {
              std::string line;
              char buf[32];
              for (int off = 0; off < 0x400; off += 4) {
                uint32_t v;
                memcpy(&v, reinterpret_cast<const void*>(kept + off), 4);
                snprintf(buf, sizeof(buf), " %x=%08x", off, v);
                line += buf;
              }
              fprintf(stderr, "[whatdump] frame %ld building %#llx:%s\n", frames, static_cast<unsigned long long>(kept),
                      line.c_str());
            } else {
              fprintf(stderr, "[whatdump] frame %ld: no building\n", frames);
            }
            return true;
          }
          if (a.rfind("traceframes=", 0) == 0) {
            trace_frames_until = frames + atol(a.c_str() + 12);
            fprintf(stderr, "[trace] frame %ld: full guest trace until frame %ld\n", frames, trace_frames_until);
            arc_trace_force(1);
            return true;
          }
          if (a == "storeelems" && mgr) {
            // storeelems (test tooling, 2026-12-01): the store menu's (91) main-page elements by name-list index
            // (StoreMenusNameList.txt, "Objects: 146"): table [menu +0x1f8] + 8 x index. Prints the element,
            // its vtable (image offset), screen x / y (+0x14 / +0x24), drawable byte +0xd1, type flags +0xb0, id +0x90.
            uint64_t m = 0, tab = 0, page = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
            if (m && ReadableHere(reinterpret_cast<const void*>(m + 0x1f8), 8)) memcpy(&tab, reinterpret_cast<const void*>(m + 0x1f8), 8);
            page = tab;  // element i at [menu +0x1f8] + 8 x i (the builder stores index 30 at +0xf0)
            fprintf(stderr, "[storeelems] menu %#llx table %#llx page %#llx\n", (unsigned long long)m, (unsigned long long)tab, (unsigned long long)page);
            for (int i = 0; page && i < 146; ++i) {
              uint64_t e = 0, vt = 0, id = 0;
              if (!ReadableHere(reinterpret_cast<const void*>(page + 8 * i), 8)) break;
              memcpy(&e, reinterpret_cast<const void*>(page + 8 * i), 8);
              if (!e || !ReadableHere(reinterpret_cast<const void*>(e), 0xe0)) { fprintf(stderr, "[storeelems] %3d -\n", i); continue; }
              memcpy(&vt, reinterpret_cast<const void*>(e), 8);
              memcpy(&id, reinterpret_cast<const void*>(e + 0x90), 8);
              fprintf(stderr, "[storeelems] %3d %#llx vt %#llx x %.0f y %.0f draw %u flags %#x id %#llx\n", i,
                      (unsigned long long)e, (unsigned long long)(vt - ctx.image_base), *reinterpret_cast<const float*>(e + 0x14),
                      *reinterpret_cast<const float*>(e + 0x24), *reinterpret_cast<const uint8_t*>(e + 0xd1),
                      *reinterpret_cast<const uint32_t*>(e + 0xb0), (unsigned long long)id);
            }
            return true;
          }
          if (a.rfind("storewatch=", 0) == 0 && mgr) {
            // storewatch=INDEX:OFF:LEN+INDEX:OFF:LEN... (test tooling, 2026-12-02): hardware watch (read or write,
            // each code location logged once with its call chain) on up to four fields of store main-page elements,
            // e.g. 41:d1:1 the camera button's drawable byte. Offsets in hex.
            uint64_t at[4];
            int lens[4], n = 0;
            uint64_t m = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
            std::string rest = a.substr(11);
            while (!rest.empty() && n < 4) {
              const size_t plus = rest.find('+');
              const std::string item = rest.substr(0, plus);
              rest = plus == std::string::npos ? "" : rest.substr(plus + 1);
              int idx = -1, len = 0;
              unsigned off = 0;
              if (sscanf(item.c_str(), "%d:%x:%d", &idx, &off, &len) != 3 || idx < 0 || idx >= 146) continue;
              const uint64_t e = mods::StoreElement(m, idx);
              if (!e) continue;
              at[n] = e + off;
              lens[n] = len;
              fprintf(stderr, "[storewatch] element %d %#llx +%#x (%d bytes) at %#llx\n", idx, (unsigned long long)e,
                      off, len, (unsigned long long)at[n]);
              ++n;
            }
            fprintf(stderr, "[storewatch] %d watches %s\n", n, n && ArmHwWatch(at, lens, n) ? "armed" : "NOT armed");
            return true;
          }
          if (a.rfind("storeimg=", 0) == 0 && mgr) {
            // storeimg=INDEX/FILE (test tooling, 2026-12-02): queue FILE (e.g. MOD_ICO_SortFilter.rgb) as the image of
            // one store main-page element with the game's own loader 0x129468c(manager, 1, element, name, menu 91),
            // the call the menu builder makes for a picture whose provider answer is a file (0x127f050).
            int idx = -1;
            static char name[96];
            name[0] = 0;
            if (sscanf(a.c_str() + 9, "%d/%95s", &idx, name) == 2 && idx >= 0 && idx < 146) {
              uint64_t m = 0, tab = 0, e = 0;
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
              if (m && ReadableHere(reinterpret_cast<const void*>(m + 0x1f8), 8)) memcpy(&tab, reinterpret_cast<const void*>(m + 0x1f8), 8);
              if (tab && ReadableHere(reinterpret_cast<const void*>(tab + 8 * idx), 8)) memcpy(&e, reinterpret_cast<const void*>(tab + 8 * idx), 8);
              if (e) {
                ctx.sp = stack_top;
                memset(ctx.x, 0, sizeof(ctx.x));
                ctx.x[0] = mgr;
                ctx.x[1] = 1;
                ctx.x[2] = e;
                ctx.x[3] = reinterpret_cast<uint64_t>(name);
                ctx.x[4] = 91;
                EntryCall ic{};
                call_guest(ctx.image_base + 0x129468c, &ic);
                fprintf(stderr, "[storeimg] element %d %#llx: %s queued (%s)\n", idx, (unsigned long long)e, name,
                        ic.rc == 0 ? "ok" : "FAILED");
              }
            }
            return true;
          }
          if (a == "imgqueue" && mgr) {
            // imgqueue (test tooling, 2026-12-02): MenuManager's image-load requests, queued by 0x129468c(manager,
            // kind, element, name, group): array +0x560 of 0x28-byte entries {kind, group, element, name 16 bytes,
            // done byte}, count +0x590.
            int32_t n = 0;
            uint64_t arr = 0;
            memcpy(&n, reinterpret_cast<const void*>(mgr + 0x590), 4);
            memcpy(&arr, reinterpret_cast<const void*>(mgr + 0x560), 8);
            fprintf(stderr, "[imgqueue] count %d array %#llx\n", n, (unsigned long long)arr);
            for (int i = 0; arr && i < n && i < 400; ++i) {
              const uint8_t* e = reinterpret_cast<const uint8_t*>(arr + 0x28 * i);
              if (!ReadableHere(e, 0x28)) break;
              uint64_t el = 0, nm0 = 0, nm1 = 0;
              memcpy(&el, e + 8, 8);
              memcpy(&nm0, e + 0x10, 8);
              memcpy(&nm1, e + 0x18, 8);
              const char* s = PrintableAt(nm0);
              fprintf(stderr, "[imgqueue] %3d kind %d group %d element %#llx name %#llx %#llx %s done %u\n", i,
                      *reinterpret_cast<const int32_t*>(e), *reinterpret_cast<const int32_t*>(e + 4),
                      (unsigned long long)el, (unsigned long long)nm0, (unsigned long long)nm1, s ? s : "", e[0x20]);
            }
            return true;
          }
          if (a == "storeprov" && mgr) {
            // storeprov (test tooling, 2026-12-02): the store menu's resource provider (menu +0x28) and the object
            // it forwards to (+8), with their vtables as image offsets.
            uint64_t m = 0, p = 0, inner = 0, vp = 0, vi = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
            if (m && ReadableHere(reinterpret_cast<const void*>(m + 0x28), 8)) memcpy(&p, reinterpret_cast<const void*>(m + 0x28), 8);
            if (p && ReadableHere(reinterpret_cast<const void*>(p), 0x10)) {
              memcpy(&vp, reinterpret_cast<const void*>(p), 8);
              memcpy(&inner, reinterpret_cast<const void*>(p + 8), 8);
            }
            if (inner && ReadableHere(reinterpret_cast<const void*>(inner), 8)) memcpy(&vi, reinterpret_cast<const void*>(inner), 8);
            fprintf(stderr, "[storeprov] menu %#llx provider %#llx vt %#llx inner %#llx vt %#llx\n", (unsigned long long)m,
                    (unsigned long long)p, (unsigned long long)(vp ? vp - ctx.image_base : 0), (unsigned long long)inner,
                    (unsigned long long)(vi ? vi - ctx.image_base : 0));
            return true;
          }
          if (a.rfind("storedump=", 0) == 0 && mgr) {
            // storedump=INDEX (test tooling, 2026-12-02): the first 0x158 bytes of one store main-page element, as
            // 8-byte words, to compare a shown element with a hidden one.
            const int idx = atoi(a.c_str() + 10);
            uint64_t m = 0, tab = 0, e = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
            if (m && ReadableHere(reinterpret_cast<const void*>(m + 0x1f8), 8)) memcpy(&tab, reinterpret_cast<const void*>(m + 0x1f8), 8);
            if (idx >= 0 && idx < 146 && tab && ReadableHere(reinterpret_cast<const void*>(tab + 8 * idx), 8))
              memcpy(&e, reinterpret_cast<const void*>(tab + 8 * idx), 8);
            if (e && ReadableHere(reinterpret_cast<const void*>(e), 0x158)) {
              for (int off = 0; off < 0x158; off += 0x20) {
                const uint64_t* w = reinterpret_cast<const uint64_t*>(e + off);
                fprintf(stderr, "[storedump] %3d +%03x %016llx %016llx %016llx %016llx\n", idx, off,
                        (unsigned long long)w[0], (unsigned long long)w[1], (unsigned long long)w[2], (unsigned long long)w[3]);
              }
            }
            return true;
          }
          if (a.rfind("storeset=", 0) == 0 && mgr) {
            // storeset=INDEX/X/Y/DRAW (test tooling, 2026-12-02): moves one store main-page element (name-list index,
            // as storeelems) to screen X / Y (+0x14 / +0x24) and sets its drawable byte +0xd1. For trying out a header
            // button the front page hides (HelpButton, 35) next to the camera and gear.
            int idx = -1, draw = -1;
            float x = 0, y = 0;
            if (sscanf(a.c_str() + 9, "%d/%f/%f/%d", &idx, &x, &y, &draw) == 4 && idx >= 0 && idx < 146) {
              uint64_t m = 0, tab = 0, e = 0;
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + 91 * 8), 8);
              if (m && ReadableHere(reinterpret_cast<const void*>(m + 0x1f8), 8)) memcpy(&tab, reinterpret_cast<const void*>(m + 0x1f8), 8);
              if (tab && ReadableHere(reinterpret_cast<const void*>(tab + 8 * idx), 8)) memcpy(&e, reinterpret_cast<const void*>(tab + 8 * idx), 8);
              if (e && ReadableHere(reinterpret_cast<const void*>(e), 0xe0)) {
                *reinterpret_cast<float*>(e + 0x14) = x;
                *reinterpret_cast<float*>(e + 0x24) = y;
                *reinterpret_cast<uint8_t*>(e + 0xd1) = static_cast<uint8_t>(draw);
                fprintf(stderr, "[storeset] element %d %#llx: x %.0f y %.0f draw %d\n", idx, (unsigned long long)e, x, y, draw);
              } else {
                fprintf(stderr, "[storeset] element %d: no store element\n", idx);
              }
            }
            return true;
          }
          // Where the scripted finger is, for move= (the game's touch move takes x, y, from x, from y, finger id,
          // as the window's own pointer path passes them).
          static int finger_x = 0, finger_y = 0;
          if (a.rfind("move=", 0) == 0) {
            // move=XxY (local, 2026-12-01): the finger, held by an earlier press=, moves there (a drag pans the town).
            int tx = 0, ty = 0;
            sscanf(a.c_str() + 5, "%dx%d", &tx, &ty);
            const bool ok = call(moved, {static_cast<uint64_t>(tx), static_cast<uint64_t>(ty),
                                         static_cast<uint64_t>(finger_x), static_cast<uint64_t>(finger_y), 0});
            finger_x = tx;
            finger_y = ty;
            if (!ok) alive = false;
            return true;
          }
          // mdown=XxY, mmove=XxY, mup=XxY (test tooling, 2026-12-02): mouse button events queued in the window as a
          // real mouse makes them (delivered next frame), for the mouse path; press= / release= / move= call the
          // game's touch entry points directly instead.
          // indicators (test tooling, 2026-12-02): every indicator tap button: type, item, screen box, drawn.
          // mdownind=TYPE / mupind: clickindicator's two halves (see the script parser).
          // buttons (test tooling, 2026-12-02): every drawn menu button's box as the mouse path computes it.
          if (a == "dialogbox") {  // (test tooling, 2026-12-16) what dialog_box finds, and what made it that large
            DialogBox d;
            if (!dialog_box(&d, true)) fprintf(stderr, "[dialog] frame %ld none open\n", frames);
            return true;
          }
          if (a == "buttons") {
            std::vector<UiBox> all;
            button_at(-100000, -100000, false, &all);
            fprintf(stderr, "[buttons] frame %ld: %zu buttons\n", frames + 1, all.size());
            for (const auto& b : all)
              fprintf(stderr, "[buttons]   menu %d id %#x box %.0f,%.0f-%.0f,%.0f\n", b.menu, b.id, b.x0, b.y0, b.x1, b.y1);
            return true;
          }
          static int ind_x = -1, ind_y = -1;
          if (a == "indicators" || a.rfind("mdownind=", 0) == 0) {
            std::vector<mods::IndicatorButton> ind;
            mods::IndicatorButtons(&ind);
            if (a == "indicators") {
              fprintf(stderr, "[indicators] frame %ld: %zu buttons\n", frames + 1, ind.size());
              for (const auto& ib : ind)
              {
                fprintf(stderr, "[indicators]   type %d item %#llx box %.0f,%.0f-%.0f,%.0f drawn %d\n", ib.type,
                        static_cast<unsigned long long>(ib.item), ib.x0, ib.y0, ib.x1, ib.y1, ib.drawn ? 1 : 0);
                const float* r = ib.raw;
                fprintf(stderr, "[indicators]     item a %.3f d %.3f t %.1f,%.1f | button a %.3f d %.3f t %.1f,%.1f | "
                        "game world matrix %s a %.3f d %.3f t %.1f,%.1f | size %.0fx%.0f\n",
                        r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8] != 0 ? "yes" : "NO", r[9], r[10], r[12],
                        r[13], r[14], r[15]);
                fprintf(stderr, "[indicators]     icon %s %.0f,%.0f-%.0f,%.0f (%d pictures) hit %.0f,%.0f-%.0f,%.0f\n",
                        ib.icon ? "yes" : "no", ib.ix0, ib.iy0, ib.ix1, ib.iy1, ib.pictures, ib.hx0, ib.hy0, ib.hx1,
                        ib.hy1);
              }
              return true;
            }
            // TYPE: the centre of the mouse's hit box (icon + margins). TYPE/DX/DY: DX, DY pixels from the centre of
            // the icon itself (indicators with an icon only), e.g. above it but inside the game's own tap box.
            std::string want = a.substr(9);
            int dx = 0, dy = 0;
            const bool offset = sscanf(want.c_str(), "%*[^/]/%d/%d", &dx, &dy) == 2;
            if (offset) want = want.substr(0, want.find('/'));
            ind_x = ind_y = -1;
            for (const auto& ib : ind) {
              if (!ib.drawn || (want != "any" && ib.type != atoi(want.c_str()))) continue;
              // With no icon (land price tags, job done), DX, DY are from the centre of the hit box (the game's box).
              const bool from_icon = offset && ib.icon;
              const int cx = from_icon ? static_cast<int>((ib.ix0 + ib.ix1) / 2) + dx
                                       : static_cast<int>((ib.hx0 + ib.hx1) / 2) + dx;
              const int cy = from_icon ? static_cast<int>((ib.iy0 + ib.iy1) / 2) + dy
                                       : static_cast<int>((ib.hy0 + ib.hy1) / 2) + dy;
              if (cx < 0 || cy < 0 || cx >= window.width() || cy >= window.height()) continue;  // off screen
              // With an offset the point must belong to this icon alone: which income icon comes first changes with
              // the town's clock, and another icon's box under the point would take the click (2026-12-05).
              bool shared = false;
              for (const auto& other : ind)
                if (offset && other.item != ib.item && other.drawn && cx >= other.hx0 - 60 && cx <= other.hx1 + 60 &&
                    cy >= other.hy0 - 60 && cy <= other.hy1 + 60)
                  shared = true;
              if (shared) continue;
              ind_x = cx;
              ind_y = cy;
              fprintf(stderr, "[indicators] clicking type %d item %#llx at %d,%d\n", ib.type,
                      static_cast<unsigned long long>(ib.item), cx, cy);
              break;
            }
            if (ind_x < 0) fprintf(stderr, "[indicators] no drawn indicator of type %s on screen\n", want.c_str());
            else window.InjectMouse(arc::Window::Pointer::Down, ind_x, ind_y);
            return true;
          }
          if (a == "mupind") {
            if (ind_x >= 0) window.InjectMouse(arc::Window::Pointer::Up, ind_x, ind_y);
            return true;
          }
          static int id_x = -1, id_y = -1;
          if (a.rfind("mdownid=", 0) == 0) {
            char* rest = nullptr;  // (clickid=HEX/DX/DY: DX, DY pixels from its middle instead)
            const int32_t want = static_cast<int32_t>(strtol(a.c_str() + 8, &rest, 16));
            int dx = 0, dy = 0;
            if (rest && *rest == '/') sscanf(rest + 1, "%d/%d", &dx, &dy);
            std::vector<UiBox> all;
            button_at(-100000, -100000, false, &all);
            id_x = id_y = -1;
            for (const auto& b : all) {
              const int x = static_cast<int>((b.x0 + b.x1) / 2), y = static_cast<int>((b.y0 + b.y1) / 2);
              if (b.id < want || b.id >= want + 64 || x < 0 || y < 0 || x >= window.width() || y >= window.height()) continue;
              if (id_y < 0 || y < id_y) id_x = x, id_y = y;
            }
            if (id_x >= 0) id_x += dx, id_y += dy;
            fprintf(stderr, "[script] clickid %#x: %s %d,%d\n", want, id_x < 0 ? "NOT FOUND" : "at", id_x, id_y);
            if (id_x >= 0) window.InjectMouse(arc::Window::Pointer::Down, id_x, id_y);
            return true;
          }
          if (a == "mupid") {
            if (id_x >= 0) window.InjectMouse(arc::Window::Pointer::Up, id_x, id_y);
            return true;
          }
          static int tap_x = -1, tap_y = -1;
          if (a.rfind("tapinddown=", 0) == 0) {
            int type = 0, n = 0;
            float fx = 0.5f, fy = 0.5f;
            // Slashes: the window script splits its steps on commas.
            sscanf(a.c_str() + 11, "%d/%d/%f/%f", &type, &n, &fx, &fy);
            std::vector<mods::IndicatorButton> ind;
            mods::IndicatorButtons(&ind);
            tap_x = tap_y = -1;
            int seen = 0;
            for (const auto& ib : ind) {
              if (!ib.drawn || ib.type != type) continue;
              if (ib.x0 < 0 || ib.y0 < 0 || ib.x1 >= window.width() || ib.y1 >= window.height()) continue;
              if (seen++ != n) continue;
              tap_x = static_cast<int>(ib.x0 + fx * (ib.x1 - ib.x0));
              tap_y = static_cast<int>(ib.y0 + fy * (ib.y1 - ib.y0));
              fprintf(stderr, "[indicators] touch tap on type %d item %#llx (box %.0f,%.0f-%.0f,%.0f) at %.2f,%.2f = %d,%d\n",
                      ib.type, static_cast<unsigned long long>(ib.item), ib.x0, ib.y0, ib.x1, ib.y1, fx, fy, tap_x, tap_y);
              break;
            }
            if (tap_x < 0) {
              fprintf(stderr, "[indicators] no on-screen indicator %d of type %d\n", n, type);
              return true;
            }
            if (!call(pressed, {static_cast<uint64_t>(tap_x), static_cast<uint64_t>(tap_y), 0})) alive = false;
            return true;
          }
          if (a == "tapindup") {
            if (tap_x >= 0 && !call(released, {static_cast<uint64_t>(tap_x), static_cast<uint64_t>(tap_y), 0}))
              alive = false;
            return true;
          }
          // mdown= / mmove= / mup=XxY: the left mouse button; rdown= / rmove= / rup=XxY: the right one.
          if (a.rfind("mdown=", 0) == 0 || a.rfind("mmove=", 0) == 0 || a.rfind("mup=", 0) == 0 ||
              a.rfind("rdown=", 0) == 0 || a.rfind("rmove=", 0) == 0 || a.rfind("rup=", 0) == 0) {
            const size_t eq = a.find('=');
            int tx = 0, ty = 0;
            sscanf(a.c_str() + eq + 1, "%dx%d", &tx, &ty);
            const auto kind = a[1] == 'd' ? arc::Window::Pointer::Down
                              : a[1] == 'm' ? arc::Window::Pointer::Move : arc::Window::Pointer::Up;
            window.InjectMouse(kind, tx, ty, a[0] == 'r');
            return true;
          }
          if (a.rfind("press=", 0) == 0 || a.rfind("release=", 0) == 0) {
            const bool down = a[0] == 'p';
            int tx = 0, ty = 0;
            sscanf(a.c_str() + (down ? 6 : 8), "%dx%d", &tx, &ty);
            finger_x = tx;
            finger_y = ty;
            const bool ok = call(down ? pressed : released, {static_cast<uint64_t>(tx), static_cast<uint64_t>(ty), 0});
            if (!ok) alive = false;
            return true;
          }
          if (a.rfind("selectbuilding=", 0) == 0) {
            // selectbuilding=N (local, 2026-12-01): select the Nth live BuildingInstance (heap order, vtable
            // 0x1a3afb0) the game's own way: GotoBuildingSelectedCallback's method 2 (0xfe94d8), which reads only
            // its building at +0x28, fetches GameState_BuildingSelected, fills its building and skin and switches
            // state. A stand-in callback object carries the building. Taps on a building were unreliable (money
            // or dropped rewards on it get collected instead).
            // selectbuilding=NAME picks by name instead: the building's virtual method +0x48 returns the name the
            // game logs ("Building Selected: %s" in SetSelectedBuilding 0x80e4c8).
            const std::string arg = a.substr(15);
            const bool by_name = !arg.empty() && !isdigit(static_cast<unsigned char>(arg[0]));
            int want = by_name ? -1 : atoi(arg.c_str());
            static uint64_t objs[4096];
            const int n = FindObjects(ctx.image_base + 0x1a3afb0, objs, 4096);
            for (int i = 0; by_name && i < n && want < 0; ++i) {
              uint64_t vt = 0, fn = 0;
              memcpy(&vt, reinterpret_cast<const void*>(objs[i]), 8);
              if (vt) memcpy(&fn, reinterpret_cast<const void*>(vt + 0x48), 8);
              if (!fn) continue;
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = objs[i];
              EntryCall nc{};
              call_guest(fn, &nc);
              const char* nm = reinterpret_cast<const char*>(ctx.x[0]);
              if (nc.rc == 0 && nm && ReadableHere(nm, 1) && arg == nm) want = i;
            }
            if (want < 0 || want >= n) {
              fprintf(stderr, "[script] selectbuilding %d: only %d buildings found\n", want, n);
              return true;
            }
            static uint64_t stand_in[8];
            memset(stand_in, 0, sizeof(stand_in));
            stand_in[0] = ctx.image_base + 0x1a21b70;  // GotoBuildingSelectedCallback's vtable, for anyone who looks
            stand_in[5] = objs[want];                  // +0x28: the building
            // A plain guest call (x0 = the object), not the JNI-style call above (that one puts the JNI env and
            // object in x0 / x1).
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            ctx.x[0] = reinterpret_cast<uint64_t>(stand_in);
            EntryCall sc{};
            call_guest(ctx.image_base + 0xfe94d8, &sc);
            const bool ok = sc.rc == 0;
            fprintf(stderr, "[script] selectbuilding %d of %d (%#llx): %s\n", want, n,
                    static_cast<unsigned long long>(objs[want]), ok ? "done" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          if (a == "charremember" || a == "selectchar" || a == "selectcharpan" || a.rfind("selectchar=", 0) == 0 ||
              a.rfind("selectcharpan=", 0) == 0 || a.rfind("dojob=", 0) == 0) {
            // selectchar / selectcharpan (test tooling, 2026-12-03): select again the character that
            // GameState_CharacterSelected (vtable 0x19f3388) last showed (its +0x158), the game's own way:
            // 0x123e0a8(state machine from 0x123dbe4, params) with params {character, skin 0, job 0, 0, pan}, as the
            // idle-character button does (0x104bbe0: job 0, pan 1). selectchar passes pan 0 (no camera move first).
            // Clicks on walking characters miss; the idle button in the test town drops back to the town.
            // The state clears +0x158 when its panel closes, so charremember (while the panel is up) keeps the
            // character for a later selectchar.
            static uint64_t objs[16];
            static uint64_t remembered = 0;
            const int n = FindObjects(ctx.image_base + 0x19f3388, objs, 16);
            uint64_t chr = 0;
            if (n > 0 && ReadableHere(reinterpret_cast<const void*>(objs[0] + 0x158), 8))
              memcpy(&chr, reinterpret_cast<const void*>(objs[0] + 0x158), 8);
            if (a == "charremember") {
              if (chr) remembered = chr;
              fprintf(stderr, "[script] charremember: %#llx\n", static_cast<unsigned long long>(remembered));
              return true;
            }
            if (!chr) chr = remembered;
            // selectchar=NAME: a CharacterInstance (vtable 0x1a26368) by the name its method +0x48 returns, as
            // "Character Selected: NAME" logs it (Homer, Burns, HankScorpio).
            const bool pan_named = a.rfind("selectcharpan=", 0) == 0;  // selectcharpan=NAME: the same with pan 1
            if (a.rfind("selectchar=", 0) == 0 || pan_named) {
              const std::string want_name = a.substr(a.find('=') + 1);
              static uint64_t chars[1024];
              const int nc = FindObjects(ctx.image_base + 0x1a26368, chars, 1024);
              chr = 0;
              for (int i = 0; i < nc && !chr; ++i) {
                uint64_t cvt = 0, fn = 0;
                memcpy(&cvt, reinterpret_cast<const void*>(chars[i]), 8);
                if (cvt) memcpy(&fn, reinterpret_cast<const void*>(cvt + 0x48), 8);
                if (!fn) continue;
                ctx.sp = stack_top;
                memset(ctx.x, 0, sizeof(ctx.x));
                ctx.x[0] = chars[i];
                EntryCall nc2{};
                call_guest(fn, &nc2);
                const char* nm = reinterpret_cast<const char*>(ctx.x[0]);
                if (nc2.rc == 0 && nm && ReadableHere(nm, 1) && want_name == nm) chr = chars[i];
              }
              if (!chr) {
                fprintf(stderr, "[script] %s: not among %d characters\n", a.c_str(), nc);
                return true;
              }
            }
            if (!chr) {
              fprintf(stderr, "[script] %s: no character selected before (%d states)\n", a.c_str(), n);
              return true;
            }
            // dojob=N (with the panel up): select the same character with the job of row N (the panel's rows,
            // state +0x138..+0x140, job at row +0x48) and pan 1, as a quest task's "Do it" does (0x8c47f4 / 0x8c6070
            // pass a job), so the builder scrolls that row to the top.
            uint64_t job = 0;
            if (a.rfind("dojob=", 0) == 0) {
              const int row = atoi(a.c_str() + 6);
              uint64_t b = 0, e = 0, r = 0;
              if (n > 0 && ReadableHere(reinterpret_cast<const void*>(objs[0] + 0x138), 16)) {
                memcpy(&b, reinterpret_cast<const void*>(objs[0] + 0x138), 8);
                memcpy(&e, reinterpret_cast<const void*>(objs[0] + 0x140), 8);
              }
              if (b && e > b && row >= 0 && static_cast<uint64_t>(row) < (e - b) / 8) {
                memcpy(&r, reinterpret_cast<const void*>(b + 8 * row), 8);
                uint32_t id = 0;
                if (r && ReadableHere(reinterpret_cast<const void*>(r + 0x48), 4))
                  memcpy(&id, reinterpret_cast<const void*>(r + 0x48), 4);
                // The row holds the job's id (the builder matches the state's job +0x48 against row +0x48). The job
                // object: a pointer in the row whose target has the same id at +0x48. Not found in run jt18, so
                // dojob does nothing yet (0x113dbe8 looks up characters by id, not jobs).
                for (int off = 0; id && !job && off < 0x200; off += 8) {
                  uint64_t p = 0;
                  if (!ReadableHere(reinterpret_cast<const void*>(r + off), 8)) break;
                  memcpy(&p, reinterpret_cast<const void*>(r + off), 8);
                  if (p < 0x10000 || (p & 7) || !ReadableHere(reinterpret_cast<const void*>(p + 0x48), 4)) continue;
                  uint32_t pid = 0;
                  memcpy(&pid, reinterpret_cast<const void*>(p + 0x48), 4);
                  if (pid == id && p != r) {
                    job = p;
                    fprintf(stderr, "[script] %s: job object at row +%#x\n", a.c_str(), off);
                  }
                }
                fprintf(stderr, "[script] %s: job id %#x\n", a.c_str(), id);
              }
              fprintf(stderr, "[script] %s: %llu rows, job %#llx\n", a.c_str(),
                      static_cast<unsigned long long>(b && e > b ? (e - b) / 8 : 0), static_cast<unsigned long long>(job));
              if (!job) return true;
            }
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            EntryCall mc{};
            call_guest(ctx.image_base + 0x123dbe4, &mc);
            const uint64_t machine = mc.rc == 0 ? ctx.x[0] : 0;
            static uint64_t params[4];
            params[0] = chr;
            params[1] = 0;
            params[2] = job;
            params[3] = a == "selectcharpan" || pan_named || job ? 0x100 : 0;  // +0x18 byte 0, +0x19 byte pan
            bool ok = false;
            if (machine) {
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = machine;
              ctx.x[1] = reinterpret_cast<uint64_t>(params);
              EntryCall sc{};
              call_guest(ctx.image_base + 0x123e0a8, &sc);
              ok = sc.rc == 0;
            }
            fprintf(stderr, "[script] %s %#llx: %s\n", a.c_str(), static_cast<unsigned long long>(chr),
                    ok ? "done" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          if (a == "jobcounts") {
            // jobcounts (test tooling, 2026-12-15): how many rows each character's job list has now, busy or not:
            // the game's gatherer 0x104e390(character, out), which only fills the five groups it is given
            // (CODE-MAP, "How a character's job list is ordered").
            static uint64_t chars[2048];
            const int nc = FindObjects(ctx.image_base + 0x1a26368, chars, 2048);
            fprintf(stderr, "[jobcounts] %d characters\n", nc);
            for (int i = 0; i < nc && alive; ++i) {
              uint64_t cvt = 0, fn = 0, def = 0;
              memcpy(&cvt, reinterpret_cast<const void*>(chars[i]), 8);
              memcpy(&def, reinterpret_cast<const void*>(chars[i] + 0x1b0), 8);
              if (cvt) memcpy(&fn, reinterpret_cast<const void*>(cvt + 0x48), 8);
              if (!fn || !def) continue;
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = chars[i];
              EntryCall name_call{};
              call_guest(fn, &name_call);
              const char* nm = reinterpret_cast<const char*>(ctx.x[0]);
              const std::string who = name_call.rc == 0 && nm && ReadableHere(nm, 1) ? nm : "?";
              static uint64_t out[32];
              memset(out, 0, sizeof(out));
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = chars[i];
              ctx.x[1] = reinterpret_cast<uint64_t>(out);
              EntryCall gather{};
              call_guest(ctx.image_base + 0x104e390, &gather);
              if (gather.rc != 0) {
                fprintf(stderr, "[jobcounts] %s: FAILED\n", who.c_str());
                alive = false;
                break;
              }
              long long n[5], defined = 0;
              for (int g = 0; g < 5; ++g) n[g] = static_cast<long long>(out[g * 3 + 1] - out[g * 3]) / 8;
              uint64_t jobs[2] = {0, 0};
              if (ReadableHere(reinterpret_cast<const void*>(def + 0x110), 16))
                memcpy(jobs, reinterpret_cast<const void*>(def + 0x110), 16);
              defined = static_cast<long long>(jobs[1] - jobs[0]) / 8;
              fprintf(stderr, "[jobcounts] %s: quest %lld temp %lld plain %lld goto %lld locked %lld | defined %lld\n",
                      who.c_str(), n[0], n[1], n[2], n[3], n[4], defined);
            }
            return true;
          }
          if (a.rfind("pick=", 0) == 0) {
            // pick=INDEX (local, 2026-12-11): answers the game's picker in a test, where no dialog is shown.
            const bool open = window.PickerOpen();
            window.PickerAnswer(atoi(a.c_str() + 5));
            fprintf(stderr, "[script] pick=%s: %s\n", a.c_str() + 5, open ? "answered" : "no picker open");
            return true;
          }
          if (a.rfind("type=", 0) == 0 || a == "typeenter") {
            // type=TEXT / typeenter (local, 2026-12-01): text and Enter into the window's text entry, as if typed
            // (only while the game's keyboard is up). Commas cannot appear in TEXT (they separate steps).
            const bool active = window.TextEntryActive();
            if (a == "typeenter") window.TypeEnter();
            else window.TypeText(a.substr(5));
            fprintf(stderr, "[script] %s: %s\n", a == "typeenter" ? "typeenter" : "type",
                    active ? "done" : "no text entry open");
            return true;
          }
          if (a.rfind("setvolume=", 0) == 0) {
            // setvolume=ID:LEVEL (local, 2026-12-02, tests): what moving a volume slider does -- the settings
            // screen's slider callback 0x9791f0(object, id, level in s0): id 5 music, 6 sound effects. It sets the
            // sound manager's volume (Sound_SetMusicVolume / Sound_SetSfxVolume) and saves both levels through
            // setAppDefaultLevels. The object is only read for music above 0 (to restart the music), so tests use
            // id 6, or music 0, with a stand-in object.
            int id = 0;
            float level = 0;
            bool ok = false;
            if (sscanf(a.c_str() + 10, "%d:%f", &id, &level) == 2 && (id == 5 || id == 6)) {
              static uint8_t standin[0x100] = {};
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              ctx.x[0] = reinterpret_cast<uint64_t>(standin);
              ctx.x[1] = static_cast<uint64_t>(id);
              arc_s_w(&ctx, 0, level);
              EntryCall vc{};
              call_guest(ctx.image_base + 0x9791f0, &vc);
              ok = vc.rc == 0;
            }
            uint64_t sm = 0;
            float sfx = -1, music = -1;
            if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1adff68), 8))
              memcpy(&sm, reinterpret_cast<const void*>(ctx.image_base + 0x1adff68), 8);
            if (sm && ReadableHere(reinterpret_cast<const void*>(sm + 0x4c), 8)) {
              memcpy(&sfx, reinterpret_cast<const void*>(sm + 0x4c), 4);
              memcpy(&music, reinterpret_cast<const void*>(sm + 0x50), 4);
            }
            fprintf(stderr, "[script] setvolume %d to %g: %s; sound manager now sfx %g, music %g\n", id, level,
                    ok ? "done" : "FAILED", sfx, music);
            return true;
          }
          if (a.rfind("watchcam=", 0) == 0 || a.rfind("campos", 0) == 0) {
            // watchcam=OFF (hex, tests): a hardware watch on 4 bytes of the town camera ([0x1adfb90] + 0xb8) at
            // OFF; campos: print the camera's +0x3c / +0x40 / +0x84 (x, y, zoom). Local, 2026-12-02 (WASD pan).
            uint64_t holder = 0, cam = 0;
            if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8))
              memcpy(&holder, reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8);
            if (holder && ReadableHere(reinterpret_cast<const void*>(holder + 0xb8), 8))
              memcpy(&cam, reinterpret_cast<const void*>(holder + 0xb8), 8);
            if (cam && ReadableHere(reinterpret_cast<const void*>(cam), 0x90)) {
              const float* f = reinterpret_cast<const float*>(cam);
              fprintf(stderr, "[script] camera %#llx: +0x3c %g, +0x40 %g, +0x84 %g\n",
                      static_cast<unsigned long long>(cam), f[0x3c / 4], f[0x40 / 4], f[0x84 / 4]);
              if (a.rfind("watchcam=", 0) == 0) {
                const uint64_t at[1] = {cam + strtoull(a.c_str() + 9, nullptr, 16)};
                const int len[1] = {4};
                fprintf(stderr, "[script] watchcam %#llx: %s\n", static_cast<unsigned long long>(at[0]),
                        ArmHwWatch(at, len, 1) ? "armed" : "FAILED");
              }
            } else {
              fprintf(stderr, "[script] camera not found\n");
            }
            return true;
          }
          if (a == "cullprobe") {
            // cullprobe (tests, 2026-12-03, building culling): the point buildings are culled around (visibility
            // manager [0x1adfbb0] +0 / +4, set from the screen centre by 0x1240f6c), the cached squared screen
            // diagonal 0x1adfb88, the renderer size the centre comes from ([[0x1abcd18]] +0x60 w, +0x5c h) and the
            // town camera's position and zoom.
            auto rd = [&](uint64_t p, void* out, size_t n) {
              if (!p || !ReadableHere(reinterpret_cast<const void*>(p), n)) return false;
              memcpy(out, reinterpret_cast<const void*>(p), n);
              return true;
            };
            uint64_t vis = 0, holder = 0, cam = 0, pp = 0, app = 0;
            float pt[2] = {0, 0}, diag = 0, cf[3] = {0, 0, 0};
            uint32_t wh[2] = {0, 0};
            rd(ctx.image_base + 0x1adfbb0, &vis, 8);
            rd(vis, pt, 8);
            rd(ctx.image_base + 0x1adfb88, &diag, 4);
            rd(ctx.image_base + 0x1abcd18, &pp, 8);
            rd(pp, &app, 8);
            rd(app + 0x5c, wh, 8);
            rd(ctx.image_base + 0x1adfb90, &holder, 8);
            rd(holder + 0xb8, &cam, 8);
            rd(cam + 0x3c, cf, 8);
            rd(cam + 0x84, cf + 2, 4);
            fprintf(stderr, "[cull] frame %ld point %.1f,%.1f diag %.0f size %ux%u cam %.1f,%.1f zoom %.3f\n", frames,
                    pt[0], pt[1], diag > 0 ? std::sqrt(diag) : 0.0, wh[1], wh[0], cf[0], cf[1], cf[2]);
            return true;
          }
          if (a.rfind("setzoom=", 0) == 0) {
            // setzoom=Z (tests, 2026-12-03): the town camera's zoom (+0x84) set directly.
            uint64_t holder = 0, cam = 0;
            if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8))
              memcpy(&holder, reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8);
            if (holder && ReadableHere(reinterpret_cast<const void*>(holder + 0xb8), 8))
              memcpy(&cam, reinterpret_cast<const void*>(holder + 0xb8), 8);
            const float z = static_cast<float>(atof(a.c_str() + 8));
            if (cam && z > 0.05f && z < 5.f && ReadableHere(reinterpret_cast<const void*>(cam + 0x84), 4)) {
              memcpy(reinterpret_cast<void*>(cam + 0x84), &z, 4);
              fprintf(stderr, "[script] frame %ld zoom set to %.3f\n", frames, z);
            }
            return true;
          }
          if (a == "atlasdump") {
            // atlasdump (tests, 2026-12-04, pop-out again in Nick's grown town): each runtime art atlas page
            // (manager [0x1ae0118] +0x38 + 8 x class): images held +0xacc, images per texture +0xad0, textures in
            // use +0xae0, texture limit +0xae4 (CODE-MAP "Buildings vanishing anywhere on screen at zoom 0.3").
            const uint64_t mgr = ui_rd8(ctx.image_base + 0x1ae0118);
            for (int i = 0; mgr && i < 8; ++i) {
              const uint64_t page = ui_rd8(mgr + 0x38 + 8 * i);
              if (!page || !ReadableHere(reinterpret_cast<const void*>(page + 0xac8), 0x40)) continue;
              fprintf(stderr, "[script] frame %ld atlas page %d: images %d, per texture %d, textures %d of %d%s\n", frames,
                      i, ui_rd4(page + 0xacc), ui_rd4(page + 0xad0), ui_rd4(page + 0xae0), ui_rd4(page + 0xae4),
                      ui_rd4(page + 0xae0) >= ui_rd4(page + 0xae4) ? " FULL" : "");
            }
            return true;
          }
          if (a.rfind("setcam=", 0) == 0 || a.rfind("movecam=", 0) == 0) {
            // setcam=XxY / movecam=DXxDY (tests, 2026-12-03, Nick's pop-out spots): put the town camera's position
            // (+0x3c / +0x40) at X,Y, or move it by DX,DY. The game's camera update still clamps it to the town.
            const bool rel = a[0] == 'm';
            float vx = 0, vy = 0;
            uint64_t holder = 0, cam = 0;
            if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8))
              memcpy(&holder, reinterpret_cast<const void*>(ctx.image_base + 0x1adfb90), 8);
            if (holder && ReadableHere(reinterpret_cast<const void*>(holder + 0xb8), 8))
              memcpy(&cam, reinterpret_cast<const void*>(holder + 0xb8), 8);
            if (sscanf(a.c_str() + (rel ? 8 : 7), "%fx%f", &vx, &vy) == 2 && cam &&
                ReadableHere(reinterpret_cast<const void*>(cam + 0x3c), 8)) {
              float* p = reinterpret_cast<float*>(cam + 0x3c);
              if (rel) { p[0] += vx; p[1] += vy; } else { p[0] = vx; p[1] = vy; }
              fprintf(stderr, "[script] frame %ld camera now %.1f,%.1f\n", frames, p[0], p[1]);
            } else {
              fprintf(stderr, "[script] %s: camera not found or bad value\n", a.c_str());
            }
            return true;
          }
          if (a.rfind("pan=", 0) == 0) {
            // pan=DXxDY (tests): hold a WASD direction (-1, 0, 1 each, e.g. pan=1x0 = D) until pan=0x0. An x, not a
            // comma: the script separates its steps with commas.
            if (sscanf(a.c_str() + 4, "%dx%d", &g_script_pan_dx, &g_script_pan_dy) != 2)
              g_script_pan_dx = g_script_pan_dy = 0;
            fprintf(stderr, "[script] pan %d,%d\n", g_script_pan_dx, g_script_pan_dy);
            return true;
          }
          if (a.rfind("hover=", 0) == 0) {
            if (sscanf(a.c_str() + 6, "%dx%d", &g_script_hover_x, &g_script_hover_y) != 2) g_script_hover_x = g_script_hover_y = -1;
            return true;
          }
          if (a.rfind("volumes", 0) == 0) {
            // volumes (tests): print the sound manager's levels (+0x4c sound effects, +0x50 music).
            uint64_t sm = 0;
            float sfx = -1, music = -1;
            if (ReadableHere(reinterpret_cast<const void*>(ctx.image_base + 0x1adff68), 8))
              memcpy(&sm, reinterpret_cast<const void*>(ctx.image_base + 0x1adff68), 8);
            if (sm && ReadableHere(reinterpret_cast<const void*>(sm + 0x4c), 8)) {
              memcpy(&sfx, reinterpret_cast<const void*>(sm + 0x4c), 4);
              memcpy(&music, reinterpret_cast<const void*>(sm + 0x50), 4);
            }
            fprintf(stderr, "[script] volumes: sfx %g, music %g\n", sfx, music);
            return true;
          }
          if (a.rfind("gotostate=", 0) == 0) {
            // gotostate=VTABLE (local, 2026-12-01): switch the game to the state object with that vtable (image
            // offset, e.g. 19f8318 GameState_PlaceLand), the way the game's callbacks do: the state machine from
            // 0x123dbe4, then SetNextState 0x708d78(machine, state, 0, 0).
            const uint64_t vt = strtoull(a.c_str() + 10, nullptr, 16);
            uint64_t st[4];
            const int n = FindObjects(ctx.image_base + vt, st, 4);
            bool ok = false;
            if (n > 0) {
              ctx.sp = stack_top;
              memset(ctx.x, 0, sizeof(ctx.x));
              EntryCall mc{};
              call_guest(ctx.image_base + 0x123dbe4, &mc);
              const uint64_t machine = mc.rc == 0 ? ctx.x[0] : 0;
              if (machine) {
                ctx.sp = stack_top;
                memset(ctx.x, 0, sizeof(ctx.x));
                ctx.x[0] = machine;
                ctx.x[1] = st[0];
                EntryCall sc{};
                call_guest(ctx.image_base + 0x708d78, &sc);
                ok = sc.rc == 0;
              }
            }
            fprintf(stderr, "[script] gotostate %#llx: %d objects, %s\n", static_cast<unsigned long long>(vt), n,
                    ok ? "switched" : "FAILED");
            return true;
          }
          if (a == "fault") {
            // fault (local, 2026-12-04, tests of the exit after a fault): a guest call to an address with no
            // code, through the same guarded call as every frame.
            fprintf(stderr, "[script] fault: calling an address with no code\n");
            alive = call(ctx.image_base + 0x10, {});
            return true;
          }
          if (a == "backifmenu") {
            // backifmenu (local, 2026-12-01): Back only while a screen other than the HUD family (2, 3, 24, 25, 71,
            // 75) and the event hub (99) is showing, so a run can clear whatever popups it starts with (they vary:
            // daily reminders, quest panels) without opening Quit Game in town. Repeat it a few times.
            int open = -1;
            for (int id = 0; mgr && id <= 0x9a && open < 0; ++id) {
              if (id == 2 || id == 3 || id == 24 || id == 25 || id == 71 || id == 75 || id == 99) continue;
              uint64_t m = 0;
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
              if (m && *reinterpret_cast<const uint8_t*>(m + 0xa5)) open = id;
            }
            if (open < 0) {
              fprintf(stderr, "[script] backifmenu: only the HUD is showing, nothing sent\n");
              return true;
            }
            const bool ok = key_pressed && key_released && call(key_pressed, {4}) && call(key_released, {4});
            fprintf(stderr, "[script] backifmenu: menu %d open, Back %s\n", open, ok ? "sent" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          // panel: F1 (the settings panel opens or closes); panelclick=XxY: a left click on it at window pixels
          // (test tooling, 2026-12-03).
          if (a == "panel") {
            arc::SettingsPanelToggle();
            return true;
          }
          if (a.rfind("panelclick=", 0) == 0) {
            int px = 0, py = 0;
            if (sscanf(a.c_str() + 11, "%dx%d", &px, &py) == 2) arc::SettingsPanelClick(px, py);
            fprintf(stderr, "[script] panelclick %d,%d (panel %s)\n", px, py,
                    arc::SettingsPanelOpen() ? "open" : "closed");
            return true;
          }
          // panelrow=KEY or panelrow=KEY:WORD: the panel row with that settings.ini key, by name (a switch flips,
          // a list takes the entry with that settings.ini word), so panel tests survive a change of layout.
          if (a.rfind("panelrow=", 0) == 0) {
            const std::string arg = a.substr(9);
            const size_t colon = arg.find(':');
            const std::string key = arg.substr(0, colon);
            const std::string word = colon == std::string::npos ? std::string() : arg.substr(colon + 1);
            const bool ok = arc::SettingsPanelRow(key.c_str(), word.empty() ? nullptr : word.c_str());
            fprintf(stderr, "[script] panelrow %s%s%s: %s\n", key.c_str(), word.empty() ? "" : " = ", word.c_str(),
                    ok ? "done" : "FAILED (panel closed, row not shown, or no such entry)");
            return true;
          }
          if (a == "back" || a.rfind("key=", 0) == 0) {
            const uint64_t code = a == "back" ? 4 : strtoull(a.c_str() + 4, nullptr, 10);
            const bool ok = key_pressed && key_released && call(key_pressed, {code}) && call(key_released, {code});
            fprintf(stderr, "[script] key %llu: %s\n", static_cast<unsigned long long>(code), ok ? "sent" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
#if defined(_WIN32)
          if (a == "spritearm" || a == "spritelist") {
            // BGSceneSpriteArrayNode (vtable 0x1a36400): its sprite positions are a vector of 12-byte (x, y, z)
            // at +0xd8 (begin), +0xe0 (end), +0xe8 (capacity end); PrecipitationInstance (weather) owns them.
            // spritelist prints each node's count and capacity; spritearm also puts a hardware write watch on
            // the first bytes past each vector's capacity (up to four nodes), to catch whatever overruns it.
            uint64_t nodes[64];
            const int n = FindObjects(ctx.image_base + 0x1a36400, nodes, 64);
            uint64_t at[4];
            int lens[4] = {8, 8, 8, 8}, armed = 0;
            for (int i = 0; i < n; ++i) {
              uint64_t v[3];
              memcpy(v, reinterpret_cast<const void*>(nodes[i] + 0xd8), 24);
              fprintf(stderr, "[script] sprite node %#llx: %lld positions, capacity %lld (storage %#llx)\n",
                      static_cast<unsigned long long>(nodes[i]), static_cast<long long>((v[1] - v[0]) / 12),
                      static_cast<long long>((v[2] - v[0]) / 12), static_cast<unsigned long long>(v[0]));
              // The first three positions (x, y, z floats) and the node's matrix translation (+0x14 / +0x24 /
              // +0x34 if it is laid out like the UI elements), to tell world-fixed sprites from screen-fixed ones.
              for (int k = 0; k < 3 && v[0] && v[0] + 12 * (k + 1) <= v[1]; ++k) {
                float p[3];
                memcpy(p, reinterpret_cast<const void*>(v[0] + 12 * k), 12);
                fprintf(stderr, "[script]   position %d: %.1f, %.1f, %.1f\n", k, p[0], p[1], p[2]);
              }
              if (a == "spritearm" && v[2] > v[0] && armed < 4) at[armed++] = v[2];
            }
            if (armed) fprintf(stderr, "[script] spritearm: %d write watches past capacity %s\n", armed,
                               ArmHwWatch(at, lens, armed) ? "armed" : "FAILED");
            fprintf(stderr, "[script] %d sprite-array nodes\n", n);
            return true;
          }
#endif
#if defined(_WIN32)
          if (a.rfind("vtfind=", 0) == 0) {
            // vtfind=VTABLE[!watch] (local, 2026-12-01): live objects of a class (heap blocks whose first word is
            // image base + VTABLE), each with the menu-element fields: translation +0x14 / +0x24, scale +0x70 /
            // +0x74, drawable +0xd1, parent +0x80 and the parent's vtable. "!watch" also arms a hardware watch on
            // the first object's x (+0x14, 4 bytes), whose writer is then reported with its call chain.
            // "!watchnew" watches the first object that the previous vtfind did not list.
            const bool watch_new = a.find("!watchnew") != std::string::npos;
            const bool watch = !watch_new && a.find("!watch") != std::string::npos;
            const uint64_t vt = strtoull(a.c_str() + 7, nullptr, 16);
            uint64_t objs[64];
            const int n = FindObjects(ctx.image_base + vt, objs, 64);
            static std::set<uint64_t> seen_before;
            if (watch_new) {
              for (int i = 0; i < n; ++i)
                if (!seen_before.count(objs[i])) {
                  uint64_t at[1] = {objs[i] + 0x14};
                  int len[1] = {4};
                  fprintf(stderr, "[script] vtfind watch on new object %#llx x: %s\n",
                          static_cast<unsigned long long>(objs[i]), ArmHwWatch(at, len, 1) ? "armed" : "FAILED");
                  break;
                }
            }
            seen_before.clear();
            for (int i = 0; i < n; ++i) seen_before.insert(objs[i]);
            for (int i = 0; i < n; ++i) {
              const uint64_t o = objs[i];
              float x = 0, y = 0, sx = 0, sy = 0;
              uint64_t parent = 0, pvt = 0;
              uint8_t draw = 0;
              memcpy(&x, reinterpret_cast<const void*>(o + 0x14), 4);
              memcpy(&y, reinterpret_cast<const void*>(o + 0x24), 4);
              memcpy(&sx, reinterpret_cast<const void*>(o + 0x70), 4);
              memcpy(&sy, reinterpret_cast<const void*>(o + 0x74), 4);
              memcpy(&draw, reinterpret_cast<const void*>(o + 0xd1), 1);
              memcpy(&parent, reinterpret_cast<const void*>(o + 0x80), 8);
              if (parent && ReadableHere(reinterpret_cast<const void*>(parent), 8))
                memcpy(&pvt, reinterpret_cast<const void*>(parent), 8);
              float m00 = 0, m11 = 0;
              int32_t type = 0, w = 0, h = 0;
              memcpy(&m00, reinterpret_cast<const void*>(o + 0x8), 4);
              memcpy(&m11, reinterpret_cast<const void*>(o + 0x1c), 4);
              if (ReadableHere(reinterpret_cast<const void*>(o + 0x164), 4)) memcpy(&type, reinterpret_cast<const void*>(o + 0x164), 4);
              memcpy(&w, reinterpret_cast<const void*>(o + 0xb8), 4);
              memcpy(&h, reinterpret_cast<const void*>(o + 0xbc), 4);
              fprintf(stderr, "[script] vtfind %#llx: %#llx pos %.1f,%.1f scale %.3f,%.3f matrix %.3f,%.3f size %dx%d "
                      "type %d draw %u parent %#llx vt +%#llx\n",
                      static_cast<unsigned long long>(vt), static_cast<unsigned long long>(o), x, y, sx, sy, m00, m11,
                      w, h, type, draw, static_cast<unsigned long long>(parent),
                      static_cast<unsigned long long>(pvt ? pvt - ctx.image_base : 0));
              // Its children (element +0xe0 -> begin, end, as the UI dump reads them), one level.
              uint64_t list = 0, cb = 0, ce = 0;
              memcpy(&list, reinterpret_cast<const void*>(o + 0xe0), 8);
              if (list && ReadableHere(reinterpret_cast<const void*>(list), 16)) {
                memcpy(&cb, reinterpret_cast<const void*>(list), 8);
                memcpy(&ce, reinterpret_cast<const void*>(list + 8), 8);
              }
              for (uint64_t at = cb; cb && at < ce && at < cb + 8 * 16; at += 8) {
                uint64_t ch = 0, cvt = 0;
                memcpy(&ch, reinterpret_cast<const void*>(at), 8);
                if (!ch || !ReadableHere(reinterpret_cast<const void*>(ch), 0x80)) continue;
                memcpy(&cvt, reinterpret_cast<const void*>(ch), 8);
                const float* cm = reinterpret_cast<const float*>(ch + 8);
                fprintf(stderr, "[script]     child %#llx vt +%#llx pos %.1f,%.1f matrix %.3f,%.3f scale %.3f,%.3f flags %#x\n",
                        static_cast<unsigned long long>(ch), static_cast<unsigned long long>(cvt - ctx.image_base),
                        cm[3], cm[7], cm[0], cm[5], *reinterpret_cast<const float*>(ch + 0x70),
                        *reinterpret_cast<const float*>(ch + 0x74), *reinterpret_cast<const uint32_t*>(ch + 0xb0));
              }
            }
            fprintf(stderr, "[script] vtfind %#llx: %d objects\n", static_cast<unsigned long long>(vt), n);
            if (watch && n) {
              // "!watch@OFF" (hex) watches 8 bytes at that offset instead of x.
              const size_t atpos = a.find("!watch@");
              const uint64_t off = atpos != std::string::npos ? strtoull(a.c_str() + atpos + 7, nullptr, 16) : 0x14;
              uint64_t at[1] = {objs[0] + off};
              int len[1] = {atpos != std::string::npos ? 8 : 4};
              fprintf(stderr, "[script] vtfind watch on %#llx: %s\n", static_cast<unsigned long long>(at[0]),
                      ArmHwWatch(at, len, 1) ? "armed" : "FAILED");
            }
            return true;
          }
          if (a.rfind("arenawatch=", 0) == 0 && mgr) {
            // Hardware watch on a menu's element-block cursor (pool entry +8): whatever builds elements into
            // the menu (a store page switch, say) shows up with its call chain.
            const int id = atoi(a.c_str() + 11);
            uint64_t m = 0, e = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            if (m) memcpy(&e, reinterpret_cast<const void*>(m + 0x18), 8);
            uint64_t at[1] = {e + 8};
            int len[1] = {8};
            const bool ok = e && ArmHwWatch(at, len, 1);
            fprintf(stderr, "[script] arenawatch menu %d: entry %#llx cursor watch %s\n", id,
                    static_cast<unsigned long long>(e), ok ? "armed" : "FAILED");
            return true;
          }
#endif
#if defined(_WIN32)
          if (a.rfind("hwchain=", 0) == 0) {
            // hwchain=CHAIN:LEN -- a hardware read/write watch (up to 8 bytes) on the address a peek chain names,
            // e.g. hwchain=1adfb90/b8/84:4 is the town camera's zoom. Results as for ARC_HWWATCH (logsum --hw).
            std::string spec = a.substr(8);
            const size_t colon = spec.find(':');
            const int len = colon == std::string::npos ? 8 : atoi(spec.c_str() + colon + 1);
            const std::string chain = spec.substr(0, colon);
            uint64_t at = ctx.image_base;
            size_t pos = 0;
            bool first = true, ok = true;
            while (ok) {
              const size_t slash = chain.find('/', pos);
              const std::string step = chain.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
              if (!first) {
                uint64_t next = 0;
                ok = ReadableHere(reinterpret_cast<const void*>(at), 8);
                if (ok) memcpy(&next, reinterpret_cast<const void*>(at), 8);
                ok = ok && next;
                at = next;
              }
              at += strtoull(step.c_str(), nullptr, 16);
              first = false;
              if (slash == std::string::npos) break;
              pos = slash + 1;
            }
            uint64_t addr[1] = {at};
            int lens[1] = {len};
            ok = ok && ArmHwWatch(addr, lens, 1);
            fprintf(stderr, "[script] hwchain %s -> %#llx: %s\n", spec.c_str(), static_cast<unsigned long long>(at),
                    ok ? "armed" : "FAILED");
            return true;
          }
#endif
          if (a == "listeners") {
            // Button handlers (CODE-MAP "UI input"): every press goes through 0x127e3c0, which looks the button's
            // menu id up in a std::map whose root is at 0x1afa360 (0x1afa350 is its "not found" sentinel) -- node key +0x20,
            // handler +0x28 -- and falls back to the default handler in global 0x1afa340; it then calls the
            // handler's method +0x18 (handler, button, flag). Prints each handler with its vtable offset.
            auto rd = [](uint64_t at) {
              uint64_t v = 0;
              if (at && ReadableHere(reinterpret_cast<const void*>(at), 8)) memcpy(&v, reinterpret_cast<const void*>(at), 8);
              return v;
            };
            const uint64_t b = ctx.image_base;
            const uint64_t def = rd(b + 0x1afa340);
            fprintf(stderr, "[script] listeners: default handler %#llx vt +%#llx\n", static_cast<unsigned long long>(def),
                    static_cast<unsigned long long>(rd(def) ? rd(def) - b : 0));
            int visited = 0;  // a bounded walk: a wrong root once printed 288 MB of empty nodes
            std::function<void(uint64_t, int)> walk = [&](uint64_t n, int depth) {
              if (!n || depth > 32 || ++visited > 200) return;
              walk(rd(n), depth + 1);
              uint32_t key = 0;
              if (ReadableHere(reinterpret_cast<const void*>(n + 0x20), 4)) memcpy(&key, reinterpret_cast<const void*>(n + 0x20), 4);
              const uint64_t h = rd(n + 0x28);
              fprintf(stderr, "[script] listeners: menu %u -> handler %#llx vt +%#llx\n", key,
                      static_cast<unsigned long long>(h), static_cast<unsigned long long>(rd(h) ? rd(h) - b : 0));
              walk(rd(n + 8), depth + 1);
            };
            walk(rd(b + 0x1afa360), 0);  // the root, as 0x127e3c0 reads it ([0x1afa350 + 0x10])
            return true;
          }
          if (a.rfind("callfn=", 0) == 0) {
            // callfn=FN[:ARG[:ARG]] (tests, 2026-12-11): call a guest function and log x0. Each ARG is hex; a
            // leading @ makes it image base + value (a global's address), a leading * reads the pointer stored
            // at image base + value (a global object). Example: callfn=da9874:@1aeb9f8 is
            // Config_GetBool(CoppaEnabledNa). Only for functions that are safe to call on the game thread.
            std::vector<uint64_t> args;
            const char* p = a.c_str() + 7;
            char* end = nullptr;
            const uint64_t fn = strtoull(p, &end, 16);
            p = end;
            while (*p == ':' && args.size() < 4) {
              ++p;
              const char mode = (*p == '@' || *p == '*') ? *p++ : 0;
              uint64_t v = strtoull(p, &end, 16);
              p = end;
              if (mode == '@') v += ctx.image_base;
              if (mode == '*') memcpy(&v, reinterpret_cast<const void*>(ctx.image_base + v), 8);
              args.push_back(v);
            }
            ctx.sp = stack_top;
            memset(ctx.x, 0, sizeof(ctx.x));
            for (size_t k = 0; k < args.size(); ++k) ctx.x[k] = args[k];
            EntryCall c{};
            call_guest(ctx.image_base + fn, &c);
            fprintf(stderr, "[script] %s: rc %d, x0 = %#llx\n", a.c_str(), c.rc,
                    static_cast<unsigned long long>(ctx.x[0]));
            return true;
          }
          if (a.rfind("peek=", 0) == 0) {
            // peek=CHAIN[:LEN]: the same as --peek (ReportPeek), at this frame. CHAIN is image-offset/offset/...,
            // each "/" a pointer read; e.g. peek=1adfb90/b8/0:100 is the town camera object.
            ReportPeek(ctx.image_base, a.substr(5));
            fflush(stdout);
            return true;
          }
          if (a.rfind("menudump=", 0) == 0 && mgr) {
            // menudump=ID[:HEXOFF[:HEXLEN]] (tests, 2026-12-03, HUD fading): the menu object's bytes (default
            // 0..0x200) as 32-bit words, for diffing a menu between two frames; "watch" after it arms a hardware
            // watch on the 4 bytes at HEXOFF.
            int id = 0;
            unsigned off = 0, len = 0x200;
            sscanf(a.c_str() + 9, "%d:%x:%x", &id, &off, &len);
            // ID -1 = the menu manager itself; -2 = menu 2's provider (the HUD handler).
            uint64_t m = 0;
            if (id == -1) {
              m = mgr;
            } else if (id == -2) {
              uint64_t m2 = 0;
              memcpy(&m2, reinterpret_cast<const void*>(mgr + 0x80 + 2 * 8), 8);
              if (m2) memcpy(&m, reinterpret_cast<const void*>(m2 + 0x28), 8);
            } else {
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            }
            if (!m || !ReadableHere(reinterpret_cast<const void*>(m + off), len)) {
              fprintf(stderr, "[script] menudump %d: no menu\n", id);
              return true;
            }
            std::string line;
            char buf[48];
            for (unsigned i = 0; i < len; i += 4) {
              uint32_t w = 0;
              memcpy(&w, reinterpret_cast<const void*>(m + off + i), 4);
              snprintf(buf, sizeof buf, " %x=%08x", off + i, w);
              line += buf;
            }
            fprintf(stderr, "[menudump] frame %ld menu %d %#llx:%s\n", frames, id, static_cast<unsigned long long>(m),
                    line.c_str());
            if (a.find("watch") != std::string::npos) {
              const uint64_t at[1] = {m + off};
              const int wl[1] = {4};
              fprintf(stderr, "[script] menudump watch %#llx: %s\n", static_cast<unsigned long long>(at[0]),
                      ArmHwWatch(at, wl, 1) ? "armed" : "FAILED");
            }
            return true;
          }
          if (a.rfind("uipath=", 0) == 0 && mgr) {
            // uipath=MENU:HEXID (tests, 2026-12-03, mouse hits in scrolled lists): the chain of elements from menu
            // MENU's root down to the button with id HEXID (+0x90), each with its vtable as an image offset, its
            // transform (+0x8 a, +0x14 tx, +0x1c d, +0x24 ty), size (+0xb8, +0xbc) and words +0x28..+0x1a0.
            int id = 0;
            unsigned bid = 0;
            sscanf(a.c_str() + 7, "%d:%x", &id, &bid);
            uint64_t m = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            uint64_t root = 0;
            if (m) memcpy(&root, reinterpret_cast<const void*>(m + 0x10), 8);
            auto rd8 = [](uint64_t at) -> uint64_t {
              uint64_t v = 0;
              if (at && ReadableHere(reinterpret_cast<const void*>(at), 8)) memcpy(&v, reinterpret_cast<const void*>(at), 8);
              return v;
            };
            std::vector<uint64_t> path;
            int visited = 0;
            std::function<bool(uint64_t, int)> find = [&](uint64_t node, int depth) -> bool {
              if (!node || depth > 24 || ++visited > 6000 || !ReadableHere(reinterpret_cast<const void*>(node), 0x1a0)) return false;
              path.push_back(node);
              uint32_t nid = 0;
              memcpy(&nid, reinterpret_cast<const void*>(node + 0x90), 4);
              if (depth > 0 && nid == bid) return true;
              auto kids = [&](uint64_t list) -> bool {
                const uint64_t b = rd8(list), e = rd8(list + 8);
                if (!b || e < b || (e - b) % 8 || e - b > 8 * 2000) return false;
                for (uint64_t q = b; q < e; q += 8)
                  if (find(rd8(q), depth + 1)) return true;
                return false;
              };
              const uint64_t list = rd8(node + 0xe0);
              if (list && kids(list)) return true;
              const uint64_t holder = rd8(node + 0x138);
              if (holder && rd8(holder + 0xe0) && kids(rd8(holder + 0xe0))) return true;
              path.pop_back();
              return false;
            };
            if (!find(root, 0)) {
              fprintf(stderr, "[uipath] menu %d: no button %#x\n", id, bid);
              return true;
            }
            for (size_t k = 0; k < path.size(); ++k) {
              const uint64_t n = path[k];
              float f[8];
              memcpy(f, reinterpret_cast<const void*>(n + 0x8), 32);
              float ty = 0;
              memcpy(&ty, reinterpret_cast<const void*>(n + 0x24), 4);
              int32_t wh[2];
              memcpy(wh, reinterpret_cast<const void*>(n + 0xb8), 8);
              fprintf(stderr, "[uipath] %zu %#llx vt +%#llx a %.3f tx %.1f d %.3f ty %.1f size %dx%d drawn %d\n", k,
                      static_cast<unsigned long long>(n), static_cast<unsigned long long>(rd8(n) - ctx.image_base), f[0],
                      f[3], f[5], ty, wh[0], wh[1], *reinterpret_cast<const uint8_t*>(n + 0xd1));
              std::string line;
              char buf[40];
              for (unsigned o = 0x28; o < 0x1a0; o += 4) {
                uint32_t w = 0;
                memcpy(&w, reinterpret_cast<const void*>(n + o), 4);
                snprintf(buf, sizeof buf, " %x=%x", o, w);
                line += buf;
              }
              fprintf(stderr, "[uipath]   %s\n", line.c_str());
            }
            return true;
          }
          if (a.rfind("menuinfo=", 0) == 0 && mgr) {
            // A menu's object and its provider (+0x28, the screen's logic: button handlers, data), each with its
            // vtable as an image offset (tools\vtnames.py names the class).
            const int id = atoi(a.c_str() + 9);
            uint64_t m = 0, p = 0, mv = 0, pv = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            if (m) memcpy(&mv, reinterpret_cast<const void*>(m), 8);
            if (m) memcpy(&p, reinterpret_cast<const void*>(m + 0x28), 8);
            if (p && ReadableHere(reinterpret_cast<const void*>(p), 8)) memcpy(&pv, reinterpret_cast<const void*>(p), 8);
            fprintf(stderr, "[script] menuinfo %d: menu %#llx vt +%#llx, provider %#llx vt +%#llx\n", id,
                    static_cast<unsigned long long>(m), static_cast<unsigned long long>(mv ? mv - ctx.image_base : 0),
                    static_cast<unsigned long long>(p), static_cast<unsigned long long>(pv ? pv - ctx.image_base : 0));
            return true;
          }
          if (a.rfind("arena=", 0) == 0 && mgr) {
            // A menu's element block (MenuManager pool entry, the menu keeps it at +0x18): base +0, cursor +8,
            // capacity +0x10, remaining +0x18. Elements are taken from it without a bounds check (0x12807e4),
            // so remaining below zero means the menu has written past the block's end. The menu's own size
            // total (sizing pass, virtual method 7) is at menu +8.
            const int id = atoi(a.c_str() + 6);
            uint64_t m = 0, e = 0, f[4] = {}, need = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            if (m) memcpy(&e, reinterpret_cast<const void*>(m + 0x18), 8);
            if (m) memcpy(&need, reinterpret_cast<const void*>(m + 8), 8);
            if (e && ReadableHere(reinterpret_cast<const void*>(e), 32)) memcpy(f, reinterpret_cast<const void*>(e), 32);
            fprintf(stderr, "[script] arena menu %d (%#llx) frame %ld: block %#llx..%#llx capacity %lld, used %lld, "
                    "remaining %lld; sized total %lld\n", id, static_cast<unsigned long long>(m), arc::ShimFrameNumber(),
                    static_cast<unsigned long long>(f[0]), static_cast<unsigned long long>(f[0] + f[2]),
                    static_cast<long long>(f[2]), static_cast<long long>(f[1] - f[0]),
                    static_cast<long long>(f[3]), static_cast<long long>(need));
            return true;
          }
          if ((a.rfind("freewatch=", 0) == 0 || a.rfind("freecheck=", 0) == 0 || a.rfind("freearm=", 0) == 0) && mgr) {
            // A menu's cached layout tree (the resize crash walks one holding a freed child): the menu keeps
            // it at +0xb0; the list head is +0xb0+0x20 = menu +0xd0; a node has next at +0 and its item at
            // +0x18 (0x140965c). An item is a layout group: children vector begin/end at +0x10/+0x18, each
            // child's vtable slot 1 (0x141c5d4 / 0x141cac8 for groups) is called on it. freewatch arms every
            // node, group, child and vector storage for frees (tag = vtable offset; 1 = vector storage, 2 =
            // list node); freecheck walks the same tree and reports any pointer in it whose block was freed.
            // freearm: hardware write watches (ARC_HWWATCH's handler) on up to four blocks of the tree that sit
            // right after float data -- the resize crash is a vertex array overrunning into one of them.
            const bool arm = a[4] == 'a';
            const bool check = a[4] == 'c' || arm;
            const int id = atoi(a.c_str() + a.find('=') + 1);
            std::vector<uint64_t> arm_at;
            auto floaty = [](uint32_t v) {
              if (v == 0) return true;
              const int ex = static_cast<int>((v >> 23) & 0xff);
              return ex >= 127 - 4 && ex <= 127 + 16;  // |x| between 1/16 and 65536
            };
            const uint64_t base = ctx.image_base;
            uint64_t m = 0, node = 0;
            memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
            if (m) memcpy(&node, reinterpret_cast<const void*>(m + 0xd0), 8);
            int seen = 0, stale = 0;
            // First 8 bytes of each block at arm time (a vtable or a vector's first element): a block whose
            // first word changed without being freed was overwritten in place.
            static std::map<uint64_t, uint64_t> first_word;
            static std::set<uint64_t> reported;
            auto touch = [&](uint64_t p, uint64_t tag, const char* what, uint64_t parent, int index) {
              ++seen;
              uint64_t w = 0;
              const bool rd = ReadableHere(reinterpret_cast<const void*>(p), 32);
              if (rd) memcpy(&w, reinterpret_cast<const void*>(p), 8);
              if (!check) { arc::ShimWatchFree(p, tag); first_word[p] = w; return; }
              if (arm) {
                uint32_t before[4] = {};
                // p - 16 is this block's heap header; the block below ends just before it.
                if (ReadableHere(reinterpret_cast<const void*>(p - 32), 16)) {
                  memcpy(before, reinterpret_cast<const void*>(p - 32), 16);
                  int nz = 0;
                  bool all = true;
                  for (uint32_t v : before) { all = all && floaty(v); nz += v != 0; }
                  if (all && nz >= 2 && arm_at.size() < 4) {
                    arm_at.push_back(p);
                    fprintf(stderr, "[script] freearm menu %d: %s %#llx (tag %#llx) follows floats %08x %08x %08x %08x\n",
                            id, what, static_cast<unsigned long long>(p), static_cast<unsigned long long>(tag),
                            before[0], before[1], before[2], before[3]);
                  }
                }
                return;
              }
              auto fw = first_word.find(p);
              if (rd && fw != first_word.end() && fw->second != w && reported.insert(p).second) {
                ++stale;
                uint64_t q[4] = {};
                memcpy(q, reinterpret_cast<const void*>(p), 32);
                fprintf(stderr, "[script] freecheck menu %d: %s %#llx (tag %#llx) at index %d of %#llx OVERWRITTEN, "
                        "was %#llx, now %016llx %016llx %016llx %016llx\n", id, what, static_cast<unsigned long long>(p),
                        static_cast<unsigned long long>(tag), index, static_cast<unsigned long long>(parent),
                        static_cast<unsigned long long>(fw->second), static_cast<unsigned long long>(q[0]),
                        static_cast<unsigned long long>(q[1]), static_cast<unsigned long long>(q[2]),
                        static_cast<unsigned long long>(q[3]));
                // Where the float run starts (the overrunning buffer's first bytes, or the first word it wrote),
                // and who holds a pointer into it.
                {
                  uint64_t s = p;
                  while (p - s < 0x100000 && ReadableHere(reinterpret_cast<const void*>(s - 8), 8)) {
                    uint32_t h[2];
                    memcpy(h, reinterpret_cast<const void*>(s - 8), 8);
                    if (!floaty(h[0]) || !floaty(h[1]) || (h[0] == 0 && h[1] == 0)) break;
                    s -= 8;
                  }
                  uint64_t before[2] = {};
                  if (ReadableHere(reinterpret_cast<const void*>(s - 16), 16))
                    memcpy(before, reinterpret_cast<const void*>(s - 16), 16);
                  fprintf(stderr, "[owner] float run starts at %#llx (%#llx below the object); 16 bytes before it: "
                          "%016llx %016llx\n", static_cast<unsigned long long>(s), static_cast<unsigned long long>(p - s),
                          static_cast<unsigned long long>(before[0]), static_cast<unsigned long long>(before[1]));
#if defined(_WIN32)
                  ReportOwners(s - 0x40, p + 0x40, base);
#endif
                }
                // The bytes around it: an overrun from the block below shows as its tail running into this one.
                if (ReadableHere(reinterpret_cast<const void*>(p - 0x80), 0xc0)) {
                  for (int k = -0x80; k < 0x40; k += 0x10) {
                    uint64_t r[2];
                    memcpy(r, reinterpret_cast<const void*>(p + k), 16);
                    fprintf(stderr, "[script]    %+5d  %016llx %016llx\n", k, static_cast<unsigned long long>(r[0]),
                            static_cast<unsigned long long>(r[1]));
                  }
                }
              }
              const long f = arc::ShimFreedAt(p);
              if (f < 0) return;
              ++stale;
              fprintf(stderr, "[script] freecheck menu %d: %s %#llx (tag %#llx) at index %d of %#llx was freed at frame %ld\n",
                      id, what, static_cast<unsigned long long>(p), static_cast<unsigned long long>(tag), index,
                      static_cast<unsigned long long>(parent), f);
            };
            // Node kinds by their visit method (vtable slot 1): list nodes keep a child vector at +0x10/+0x18
            // (0x141c5d4, 0x141cac8, 0x141cec8); a pair node has children at +0x18 and +0x20 (0x141cf78).
            // Any other visit method is a leaf as far as this walk knows; its offset is printed once.
            static std::set<uint64_t> unknown_visit;
            std::function<void(uint64_t, int)> group;
            auto child = [&](uint64_t ch, uint64_t parent, int index, int depth) {
              if (!ch) return;
              uint64_t cvt = 0, slot1 = 0;
              const bool readable = ReadableHere(reinterpret_cast<const void*>(ch), 8);
              if (readable) memcpy(&cvt, reinterpret_cast<const void*>(ch), 8);
              touch(ch, cvt ? cvt - base : 0, "child", parent, index);
              if (!readable) return;
              if (cvt > base && ReadableHere(reinterpret_cast<const void*>(cvt + 8), 8))
                memcpy(&slot1, reinterpret_cast<const void*>(cvt + 8), 8);
              const uint64_t v = slot1 - base;
              if (v == 0x141c5d4 || v == 0x141cac8 || v == 0x141cec8 || v == 0x141cf78) {
                group(ch, depth + 1);
              } else if (unknown_visit.insert(v).second) {
                fprintf(stderr, "[script] free%s: leaf kind vt +%#llx visit +%#llx\n", check ? "check" : "watch",
                        static_cast<unsigned long long>(cvt - base), static_cast<unsigned long long>(v));
              }
            };
            group = [&](uint64_t g, int depth) {
              if (depth > 40 || !ReadableHere(reinterpret_cast<const void*>(g), 0x28)) return;
              uint64_t vt = 0, slot1 = 0, b = 0, e = 0;
              memcpy(&vt, reinterpret_cast<const void*>(g), 8);
              if (vt > base && ReadableHere(reinterpret_cast<const void*>(vt + 8), 8))
                memcpy(&slot1, reinterpret_cast<const void*>(vt + 8), 8);
              memcpy(&b, reinterpret_cast<const void*>(g + 0x10), 8);
              memcpy(&e, reinterpret_cast<const void*>(g + 0x18), 8);
              if (slot1 - base == 0x141cf78) {
                uint64_t r = 0;
                memcpy(&r, reinterpret_cast<const void*>(g + 0x20), 8);
                child(e, g, 0, depth);
                child(r, g, 1, depth);
                return;
              }
              if (b && e >= b && e - b < 0x8000 && ReadableHere(reinterpret_cast<const void*>(b), e - b + 8)) {
                if (e > b) touch(b, 1, "vector storage", g, -1);
                for (uint64_t at = b, i = 0; at < e; at += 8, ++i) {
                  uint64_t ch = 0;
                  memcpy(&ch, reinterpret_cast<const void*>(at), 8);
                  child(ch, g, static_cast<int>(i), depth);
                }
              }
            };
            for (int i = 0; node && i < 64 && ReadableHere(reinterpret_cast<const void*>(node), 0x20); ++i) {
              uint64_t item = 0, next = 0, ivt = 0;
              memcpy(&item, reinterpret_cast<const void*>(node + 0x18), 8);
              memcpy(&next, reinterpret_cast<const void*>(node), 8);
              touch(node, 2, "list node", m + 0xb0, i);
              if (item && ReadableHere(reinterpret_cast<const void*>(item), 8)) {
                memcpy(&ivt, reinterpret_cast<const void*>(item), 8);
                touch(item, ivt - base, "item", node, i);
                group(item, 0);
              }
              node = next;
            }
#if defined(_WIN32)
            if (arm && !arm_at.empty()) {
              int lens[4] = {8, 8, 8, 8};
              const bool ok = ArmHwWatch(arm_at.data(), lens, static_cast<int>(arm_at.size()));
              fprintf(stderr, "[script] freearm menu %d: %zu hardware watches %s\n", id, arm_at.size(),
                      ok ? "armed (guest thread)" : "FAILED to arm");
            }
#endif
            uint64_t head = 0;
            if (m) memcpy(&head, reinterpret_cast<const void*>(m + 0xd0), 8);
            fprintf(stderr, "[script] %s menu %d (%#llx, list head %#llx) frame %ld: %d blocks %s%s\n",
                    check ? "freecheck" : "freewatch", id, static_cast<unsigned long long>(m),
                    static_cast<unsigned long long>(head), arc::ShimFrameNumber(), seen,
                    check ? "checked, stale: " : "armed", check ? std::to_string(stale).c_str() : "");
            return true;
          }
          if (a == "menus") {
            fprintf(stderr, "[script] showing menus:");
            for (int id = 0; mgr && id <= 0x9a; ++id) {
              uint64_t m = 0;
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
              if (m && *reinterpret_cast<const uint8_t*>(m + 0xa5)) fprintf(stderr, " %d", id);
            }
            fprintf(stderr, "\n");
            return true;
          }
          if ((a.rfind("show=", 0) == 0 || a.rfind("hide=", 0) == 0) && mgr) {
            const int id = atoi(a.c_str() + 5);
            if (id < 0 || id > 0x9a) return false;
            bool ok;
            if (a[0] == 's') {
              ok = guest(ctx.image_base + 0x1292e70, {mgr, static_cast<uint64_t>(id), 0, 0, 0, 0});
            } else {
              uint64_t m = 0;
              memcpy(&m, reinterpret_cast<const void*>(mgr + 0x80 + id * 8), 8);
              ok = m && guest(ctx.image_base + 0x129439c, {mgr, m, static_cast<uint64_t>(id)});
            }
            fprintf(stderr, "[script] %s menu %d: %s\n", a[0] == 's' ? "show" : "hide", id, ok ? "done" : "FAILED");
            if (!ok) alive = false;
            return true;
          }
          return false;
        };
        note_menus();
        for (const WinStep& st : steps) {
          if (st.frame != frames + 1) continue;
          if (st.action.rfind("shot=", 0) == 0) pending_shot = st.action.substr(5);
          else if (!game_action(st.action) && !window.Apply(st.action))
            fprintf(stderr, "[window] script: unknown action '%s'\n", st.action.c_str());
        }
        // Escape = Android's Back key (local, 2026-11-30, Nick: Esc should drop out of menus and only then ask
        // to quit). The game does both itself: Back closes the open screen or popup, and in town it shows its
        // own "Quit Game -- Do you want to leave the game?" (eMenu_GenericConfirm, menu 14); YES leaves the
        // way the game does on a phone. Only once the town has loaded, so Escape on the title or loading
        // screens does nothing. YES itself is caught by QuitYesOverride (the dialog's own YES callback).
        for (int n = window.TakeBackRequests(); n > 0 && alive; --n) {
          if (video_on) {
            // During a video, as SimpsonsActivity.onBackPressed: skippable ends it, flag 2 passes Back to the game.
            if (video_flags & 1) video_end(true, "skipped by Back");
            else if (video_flags & 2) game_action("back");
            continue;
          }
          if (arc::ShimLoadCompleted()) game_action("back");
        }
      }
      // Slow frames (local, 2026-11-30): every frame whose render call takes longer than ARC_SLOW_FRAME_MS
      // (default 250) is logged with the game stage it happened in -- the stalls that freeze the loading donut.
      static const long slow_ms = [] {
        const char* s = getenv("ARC_SLOW_FRAME_MS");
        return s ? strtol(s, nullptr, 10) : 250L;
      }();
      arc::ShimNoteFrame(frames);
      SamplerOnFrame(frames);
#if defined(_WIN32)
      if (g_hw_all_n && frames % 5 == 0) ArmHwWatchOtherThreads();
      ReportHwWatch();  // new ARC_HWWATCH locations from the previous frame (nothing when not armed)
#endif
      // A fault in an input or script call this frame ends the run here. The render below used to overwrite
      // alive, so the game ran on from half-finished state (run crash1, 2026-12-04: 10 more frames).
      if (faulted) break;
      // With ARC_FN_CENSUS set, count guest function entries per frame and print the busiest after a slow frame.
      static const bool census = getenv("ARC_FN_CENSUS") != nullptr;
      if (census) arc_census_clear();
      const auto render_t0 = std::chrono::steady_clock::now();
      alive = call(render, {});
      const auto render_t1 = std::chrono::steady_clock::now();
      {
        const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now() - render_t0)
                                              .count());
        if (slow_ms > 0 && ms >= slow_ms) {
          char stage[64];
          arc::ShimCurrentStage(stage, sizeof stage);
          fprintf(stderr, "[slow] +%.1fs frame %ld took %ld ms in %s\n", arc::ShimSecondsSinceLaunch(), frames, ms,
                  stage);
          arc::ShimConsoleLine("  busy %.1fs in %s", ms / 1000.0, stage);
          if (census) {
            const char* top = getenv("ARC_FN_CENSUS_TOP");
            arc_census_report(top ? atoi(top) : 20);
          }
        }
      }
      // The guest thread gives the context up when it returns, so the present
      // -- and a capture, which is a GL call like any other -- has to take it.
      std::string err;
      const bool present_there = g_gl_on_guest && !video_on;
      if (g_gl_on_guest && video_on) {
        if (arc::GlQueueOn()) arc::GlLend([&] { window.ReleaseCurrent(); });
        else on_guest_thread([&] { window.ReleaseCurrent(); });
      }
      if (!present_there && !window.MakeCurrent(&err)) {
        // Silently skipping the present here is how a frame that rendered
        // perfectly still reaches nobody.
        static bool said = false;
        if (!said) {
          said = true;
          printf("  cannot take the GL context to present: %s\n", err.c_str());
        }
      } else {
        ++frames;
        g_frames_done.store(frames);
        // ARC_LEAK_UNTIL=<frame>: recycle freed memory again from here on.
        //
        // ARC_LEAK_FREE exists for a lifetime bug in the DLC mount walk, which
        // is over before the first frame -- but leaking for the whole run costs
        // about 875 MB a minute once a title is being played, and ten minutes
        // in the machine is paging and every frame takes long enough that input
        // looks dead. Naming a frame draws the line where the thing being
        // covered for has finished.
        static const char* const until_s = getenv("ARC_LEAK_UNTIL");
        static const long until = until_s ? strtol(until_s, nullptr, 0) : 0;
        static bool stopped = false;
        if (until > 0 && !stopped && frames >= until) {
          stopped = true;
          arc::ShimStopLeaking();
        }
        // ARC_FONT_FLAG_START=<0|1> (local, 2026-11-30): the starting value of the "custom font" flag, byte
        // +0x6e of the font settings object whose pointer is at libscorpio 0x1adea98 (chooser 0x9d965c:
        // 0 = helveticaneue, else comiccrazyrevised). The constructor starts it at 0. The game rebuilds its
        // fonts (0x9d55cc, 0x9d5738, ...) only when the server's CustomFontEnabled value differs from the
        // flag (0x7a2988) -- and the fonts must be rebuilt, because DLCTask unmounts and remounts
        // core/res-core after the first fonts were opened, which leaves the font file cache pointing into the
        // closed archive (reads return 0, FreeType gives no face, null read at 0x1427be4 when the Daily Task
        // menu opens). Server 1 rebuilds by itself; for server 0 (Helvetica, what MuMu shows) start at 1.
        // Set once, as soon as the object exists; the server's value overwrites it later.
        {
          static const char* const fs = getenv("ARC_FONT_FLAG_START");
          static bool done = fs == nullptr;
          if (!done) {
            const uint64_t obj = *reinterpret_cast<const uint64_t*>(ctx.image_base + 0x1adea98);
            if (obj) {
              *reinterpret_cast<uint8_t*>(obj + 0x6e) = static_cast<uint8_t>(atoi(fs) != 0);
              done = true;
              fprintf(stderr, "[boot] font flag set to %d at frame %ld\n", atoi(fs) != 0, frames);
            }
          }
        }
        // ARC_LEAK_AFTER_LOAD=<frames> (local, 2026-11-30): recycle again that many frames after the game
        // logs "Load Completed" -- the cutoff upstream wanted ("keys off the load being finished rather than
        // off a frame"), since a big town is still loading at frames where a small one has long finished.
        static const char* const after_s = getenv("ARC_LEAK_AFTER_LOAD");
        static const long after = after_s ? strtol(after_s, nullptr, 0) : -1;
        static long loaded_at = -1;
        if (after >= 0 && !stopped) {
          if (loaded_at < 0 && arc::ShimLoadCompleted()) loaded_at = frames;
          if (loaded_at >= 0 && frames >= loaded_at + after) {
            stopped = true;
            fprintf(stderr, "[boot] load completed at frame %ld; ending the leak at frame %ld\n", loaded_at,
                    frames);
            arc::ShimStopLeaking();
          }
        }
        // What the guest is doing *now*, on a timer.
        //
        // A title that is running but not progressing is the hardest state to
        // read: no fault, no trap, no stall -- the frames keep coming and the
        // log goes quiet, because whatever it is waiting for it is waiting
        // for silently. The frame ring already knows which guest functions
        // are being entered; printing it every few seconds turns "it sits at
        // the loading screen" into a list of addresses, which is a list of
        // functions. ARC_WATCH_FRAMES=<seconds>.
        {
          static const long every = [] {
            const char* v = getenv("ARC_WATCH_FRAMES");
            return v ? strtol(v, nullptr, 10) : 0;
          }();
          static auto last = std::chrono::steady_clock::now();
          if (every > 0) {
            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::seconds>(now - last)
                    .count() >= every) {
              last = now;
              printf("\nguest functions being entered, most recent first:\n");
              ReportFrames();
              // Cleared *after* reporting, so each dump is the interval just
              // gone rather than everything since the program started.
              arc_frame_clear();
              fflush(stdout);
            }
          }
        }
        const auto present_frame = [&] {
        // With a render scale, the game's frame is in the port's own target: copied down to the window first.
        arc::ShimGlTargetResolve(window.width(), window.height());
        // The playing cutscene over the game's frame (see video_end above), before any screenshot of the frame.
        if (video_on && alive) {
          bool fresh = false;
          if (!video.Update(&fresh)) {
            video_end(true, "finished");
          } else {
            if (video.frame()) window.DrawVideo(video.frame(), video.width(), video.height(), fresh);
            // ARC_VIDEO_PROBE=1 (test tooling, 2026-12-05): the brightness of a block in the middle of the window
            // after the video was drawn, each frame, with whether the frame was a new one. A frame that came out
            // black shows without a screenshot slowing the loop down.
            {
              static const bool probe = getenv("ARC_VIDEO_PROBE") != nullptr;
              static auto read = reinterpret_cast<void (*)(int, int, int, int, unsigned, unsigned, void*)>(
                  arc::ShimResolveGL("glReadPixels"));
              if (probe && read && video.frame()) {
                unsigned char px[16 * 16 * 3] = {};
                read(window.width() / 2 - 8, window.height() / 2 - 8, 16, 16, 0x1907, 0x1401, px);
                long sum = 0;
                for (unsigned char v : px) sum += v;
                fprintf(stderr, "[video] probe frame %ld: %s, brightness %ld\n", frames, fresh ? "new" : "repeat",
                        sum / static_cast<long>(sizeof px));
              }
            }
            if (!video_shown) {
              video_shown = true;
              fprintf(stderr, "[video] frame %ld: showing (%dx%d, %.1f s); videoVisibleCallback\n", frames,
                      video.width(), video.height(), video.duration());
              alive = call(video_visible_cb, {});
            }
          }
        }
        // The F1 settings panel over everything (runtime\settings_panel.cpp), before any screenshot of the frame.
        arc::SettingsPanelDraw(window.width(), window.height());
        if (shot && frames == (frame_limit ? frame_limit : 1))
          SaveFrame(shot, window.width(), window.height());
        if (!pending_shot.empty()) {
          SaveFrame(pending_shot.c_str(), window.width(), window.height());
          fprintf(stderr, "[window] frame %ld saved to %s (%dx%d)\n", frames, pending_shot.c_str(), window.width(),
                  window.height());
          pending_shot.clear();
        }
        const auto swap_t0 = std::chrono::steady_clock::now();
        window.Present();
        g_swap_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - swap_t0)
                         .count();
        arc::ShimGlTargetNext(window.width(), window.height(), video_on);
#if defined(_WIN32)
        // ARC_GL_FINISH=1 (local, 2026-11-30): glFinish after each present, to test whether the driver's 1 GB
        // pool growing at ~100 MB/min is upload copies it has not retired yet.
        {
          static const bool fin = getenv("ARC_GL_FINISH") != nullptr;
          static auto gl_finish = reinterpret_cast<void(WINAPI*)()>(
              GetProcAddress(GetModuleHandleA("opengl32.dll"), "glFinish"));
          if (fin && gl_finish) gl_finish();
        }
#endif
        };
        if (present_there && arc::GlQueueOn()) {
          // Nothing but the frame to show: queued, and the next frame starts. A screenshot and the settings panel use
          // what this thread holds, so for them it waits.
          if (pending_shot.empty() && !(shot && frames == (frame_limit ? frame_limit : 1)) && !arc::SettingsPanelOpen()) {
            arc::GlPostFrame([&window, ww = window.width(), wh = window.height()] {
              arc::ShimGlTargetResolve(ww, wh);
              const auto t0 = std::chrono::steady_clock::now();
              window.Present();
              g_swap_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0)
                               .count();
              arc::ShimGlTargetNext(ww, wh, false);
            });
          } else {
            arc::GlRun(present_frame);
          }
        } else if (present_there) {
          on_guest_thread(present_frame);
        } else {
          present_frame();
          window.ReleaseCurrent();
        }
        // ARC_MIN_FRAME_MS=n (test runs only, set by regress.ps1; 2026-12-16): a frame takes at least this long. The
        // test scripts act at frame numbers while the game's own events (rewards landing, the autosave, a video) take
        // real time, so every gain in speed broke tests that had nothing wrong.
        {
          static const int min_ms = [] { const char* e = getenv("ARC_MIN_FRAME_MS"); return e ? atoi(e) : 0; }();
          if (min_ms > 0) {
            static auto next = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            if (now < next) std::this_thread::sleep_until(next);
            next = std::chrono::steady_clock::now() + std::chrono::milliseconds(min_ms);
          }
        }
        // ARC_FRAME_TIMES=1: where a frame's time goes, averaged over 200 frames: the game's call, the buffer swap
        // within the present, the present with its hand-overs, and the rest (events, input, scripts).
        {
          static const bool times = getenv("ARC_FRAME_TIMES") != nullptr;
          static auto last = std::chrono::steady_clock::now();
          static long long call_us = 0, present_us = 0;
          const auto us = [](auto d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
          call_us += us(render_t1 - render_t0);
          present_us += us(std::chrono::steady_clock::now() - render_t1);
          if (frames % 200 == 0) {
            const auto now = std::chrono::steady_clock::now();
            const double all = us(now - last) / 200e3, c = call_us / 200e3, p = present_us / 200e3;
            if (times)
              fprintf(stderr, "[frame] to %ld: %.2f ms a frame: game %.2f, present %.2f (swap %.2f), rest %.2f (window events %.2f, "
                              "%.1f other calls into the game %.2f)\n",
                      frames, all, c, p, g_swap_us / 200e3, all - c - p, g_pump_us / 200e3,
                      g_calls / 200.0 - 1, g_calls_us / 200e3 - c);
            last = now;
            call_us = present_us = g_swap_us = g_pump_us = g_calls = g_calls_us = 0;
          }
        }
      }
      if (frame_limit && frames >= frame_limit) break;
      if (g_quit_requested) {
        printf("\nquit chosen in the game's Quit Game dialog\n");
        break;
      }
    }
    // Why the loop ended. Three things end it and they mean entirely
    // different problems: the window went away, the guest faulted on a call
    // we made, or the frame limit was reached. Ending silently made a title
    // that quit after eight seconds look exactly like one that was still
    // running and merely quiet -- which sent a whole investigation after the
    // wrong thing.
    if (getenv("ARC_HOOK_REPORT")) game::pc::ReportHooks(stderr);
    arc::GlRun([] {});  // what is still queued
    arc::ShimGlDrawCheckReport();
    arc::GlQueueReport(stderr);
    printf("\nstopped after %ld frames: %s\n", frames,
           faulted ? "a call into the guest faulted"
           : !alive ? "a step failed"
                  : (frame_limit && frames >= frame_limit)
                        ? "the frame limit was reached"
                        : "the window closed");
    fflush(stdout);
    // A step that failed is a call into the game that did not come back whole (the HUD handler on a resize, the store's
    // re-show, the keyboard, a mod's frame; 2026-12-18). It used to fall between the two exits: no save wait and exit
    // code 0, so the launcher showed nothing. It leaves as a fault does.
    if (!alive && !faulted) faulted = true;
    // Exit like a phone (local, 2026-11-30): leaving the app calls BGCoreJNIBridge.pause. Traced: on this build
    // pause does NOT save (0x145edc8 -> 0x13c9954 -> the game object's pause 0x9d8a30, which releases files);
    // the game saves right after each change instead ("Server save on thread!" ... "Server save Done!"). So:
    // call pause, and if a save is still in flight, wait for its Done (up to ARC_EXIT_SAVE_WAIT seconds,
    // default 20) so closing the window cannot cut it off half-sent. ARC_NO_SAVE_ON_EXIT skips all of it;
    // ARC_TRACE_EXIT=1 prints every guest function the pause call enters.
    // Flush first (local, 2026-11-30): the game uploads the town on its server-save timer (ServerSaveInterval,
    // the game's own default 10 s) and at the next launch it loads the SERVER copy -- its 10 s local saves are
    // not used. So a change made in the last few seconds before closing was lost. When the user closes the
    // window, it is hidden and the game keeps running (no drawing to screen) until one more "Server save Done!"
    // lands, at most ARC_EXIT_FLUSH_SECONDS (default 15); then it is paused as before.
    // ARC_EXIT_AS_CLOSE=1 (tests): a run that ends at its frame limit exits as if the window had been closed.
    const bool window_closed =
        alive && (!(frame_limit && frames >= frame_limit) || getenv("ARC_EXIT_AS_CLOSE") != nullptr);
    if (window_closed && arc::ShimLoadCompleted() && !getenv("ARC_NO_SAVE_ON_EXIT")) {
      const char* fs = getenv("ARC_EXIT_FLUSH_SECONDS");
      const long flush_s = fs ? strtol(fs, nullptr, 10) : 15;
      const long before = arc::ShimSavesDone();
      const int64_t sent0 = arc::ShimNetBytesSent(), recv0 = arc::ShimNetBytesReceived();
      window.Hide();
      arc::ShimAudioMute();
      // Save now rather than waiting for the timer (2026-12-01; see mods::SaveNow in mods\town.cpp). ARC_NO_EXIT_SAVE_NOW=1
      // goes back to only waiting.
      if (!getenv("ARC_NO_EXIT_SAVE_NOW") && !mods::SaveNow())
        fprintf(stderr, "[save] exit: no save could be asked for (land session not known, or its saving is not "
                        "armed); waiting in case the game saves by itself\n");
      fprintf(stderr, "[boot] exit: window hidden, sound muted; running until the next server save (up to %ld s)\n", flush_s);
      const auto t0 = std::chrono::steady_clock::now();
      while (alive && arc::ShimSavesDone() == before &&
             std::chrono::steady_clock::now() - t0 < std::chrono::seconds(flush_s)) {
        alive = call(render, {});
        std::string err;
        if (!g_gl_on_guest && window.MakeCurrent(&err)) window.ReleaseCurrent();
      }
      const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      if (arc::ShimSavesDone() > before)
        fprintf(stderr, "[boot] exit: server save done after %.1f s\n", took);
      else
        fprintf(stderr, "[boot] exit: no server save within %ld s\n", flush_s);
      // "Server save Done!" only means the save was handed to the network code (Nick's session 2026-12-01 23:39:
      // Done 0.1 s after the start, the connection to the server only just open, then the process ended -- the
      // upload never went out). Keep the game running until its sockets have sent and received since the save
      // began and then been quiet for ARC_EXIT_NET_QUIET_MS (default 1500), at most ARC_EXIT_UPLOAD_SECONDS
      // (default 30).
      if (alive && arc::ShimSavesDone() > before) {
        const char* qe = getenv("ARC_EXIT_NET_QUIET_MS");
        const int64_t quiet_ms = qe ? strtoll(qe, nullptr, 10) : 1500;
        const char* ue = getenv("ARC_EXIT_UPLOAD_SECONDS");
        const long up_s = ue ? strtol(ue, nullptr, 10) : 30;
        const auto u0 = std::chrono::steady_clock::now();
        bool settled = false;
        while (alive && std::chrono::steady_clock::now() - u0 < std::chrono::seconds(up_s)) {
          const bool exchanged = arc::ShimNetBytesSent() > sent0 && arc::ShimNetBytesReceived() > recv0;
          if (exchanged && arc::ShimMsSinceLaunch() - arc::ShimNetLastIoMs() >= quiet_ms) {
            settled = true;
            break;
          }
          alive = call(render, {});
          std::string err;
          if (!g_gl_on_guest && window.MakeCurrent(&err)) window.ReleaseCurrent();
        }
        const double ut = std::chrono::duration<double>(std::chrono::steady_clock::now() - u0).count();
        fprintf(stderr, "[save] exit: upload %s after %.1f s (sent %lld bytes, received %lld since the save began)\n",
                settled ? "answered" : "NOT confirmed", ut,
                static_cast<long long>(arc::ShimNetBytesSent() - sent0),
                static_cast<long long>(arc::ShimNetBytesReceived() - recv0));
      }
    }
    if (alive && arc::ShimLoadCompleted() && !getenv("ARC_NO_SAVE_ON_EXIT")) {
      const uint64_t pause_fn = g_image.Lookup((std::string(kBridge) + "pause").c_str());
      const char* w = getenv("ARC_EXIT_SAVE_WAIT");
      const long wait_s = w ? strtol(w, nullptr, 10) : 20;
      const bool trace_exit = getenv("ARC_TRACE_EXIT") != nullptr;
      if (trace_exit) arc_trace_force(1);
      // The rest of a phone's pause (2026-12-11). Android's BGActivity.processPaused calls, in this order:
      // ScorpioJNI.LifecyclePause and LifecycleStop (ScorpioJNI_Instance.onPause), BGCoreJNIBridge.pause, then
      // ScorpioJNI.LifecycleApplicationPause. The port called only BGCoreJNIBridge.pause. On a phone this is when
      // the game uploads the town and then gives back its whole-land token (deleteToken; seen in the MuMu capture
      // of 2026-12-01). Without that the server still holds the port's token, and the next start on another device
      // (or on the port after another device has played) asks "Your other device didn't save your Springfield"
      // (CODE-MAP section 2). ARC_EXIT_LIFECYCLE=0
      // goes back to the bridge pause alone.
      const char* el = getenv("ARC_EXIT_LIFECYCLE");
      const bool lifecycle = !(el && el[0] == '0');
      const char* kScorpio = "Java_com_ea_simpsons_ScorpioJNI_";
      auto call_named = [&](const char* name) {
        const uint64_t fn = g_image.Lookup((std::string(kScorpio) + name).c_str());
        const bool ok = fn && call(fn, {});
        fprintf(stderr, "[boot] exit: %s %s\n", name, !fn ? "not found" : ok ? "called" : "FAILED");
        return ok;
      };
      const int64_t lc_sent0 = arc::ShimNetBytesSent(), lc_recv0 = arc::ShimNetBytesReceived();
      if (lifecycle) {
        call_named("LifecyclePause");
        call_named("LifecycleStop");
      }
      const bool paused = pause_fn && call(pause_fn, {});
      if (lifecycle) call_named("LifecycleApplicationPause");
      if (trace_exit) arc_trace_force(0);
      // The upload and the token's return go out on the game's network thread; on a phone the process lives on
      // after a pause. Wait for the sockets to send, answer and go quiet (same rules as the upload wait above).
      if (lifecycle) {
        const char* qe = getenv("ARC_EXIT_NET_QUIET_MS");
        const int64_t quiet_ms = qe ? strtoll(qe, nullptr, 10) : 1500;
        const char* le = getenv("ARC_EXIT_LIFECYCLE_SECONDS");
        const long lc_s = le ? strtol(le, nullptr, 10) : 10;
        const auto l0 = std::chrono::steady_clock::now();
        bool settled = false;
        while (std::chrono::steady_clock::now() - l0 < std::chrono::seconds(lc_s)) {
          const bool exchanged = arc::ShimNetBytesSent() > lc_sent0 && arc::ShimNetBytesReceived() > lc_recv0;
          if (exchanged && arc::ShimMsSinceLaunch() - arc::ShimNetLastIoMs() >= quiet_ms) {
            settled = true;
            break;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        fprintf(stderr, "[boot] exit: after the pause calls the network %s within %.1f s (sent %lld, received %lld)\n",
                settled ? "went quiet" : "did NOT go quiet",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - l0).count(),
                static_cast<long long>(arc::ShimNetBytesSent() - lc_sent0),
                static_cast<long long>(arc::ShimNetBytesReceived() - lc_recv0));
      }
      const long started = arc::ShimSavesStarted();
      fprintf(stderr, "[boot] exit: pause %s; saves started %ld, done %ld\n", paused ? "called" : "FAILED",
              started, arc::ShimSavesDone());
#if defined(_WIN32)
      ReportHwWatch();
      ReportHwWatchCounts();
#endif
      const auto t0 = std::chrono::steady_clock::now();
      while (arc::ShimSavesDone() < started &&
             std::chrono::steady_clock::now() - t0 < std::chrono::seconds(wait_s))
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      if (arc::ShimSavesDone() < started)
        fprintf(stderr, "[boot] exit: a save was still in flight after %ld s\n", wait_s);
    }
    // Exit after a fault: see ExitAfterFault.
    if (faulted) {
      window.Hide();
      ExitAfterFault();
    }
  }
  // The normal exit leaves the same way: returning from main unmaps the game's memory while its threads still run, and
  // now and then one faulted there after everything was saved (runs hud9, tm-on, and mingw1 with the llvm-mingw build).
  fflush(stdout);
  fflush(stderr);
  _exit(0);
}

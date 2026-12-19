// The graphics calls on a thread of their own (2026-12-17).
//
// In a large town a third of the game's frame was the graphics driver: about 1,300 draws, each with two matrices and
// often its own texture and buffer. None of those calls gives the game an answer, so they need not be waited for. The
// game's call is written to a ring with a copy of whatever it points to; one thread, which owns the context, takes
// them out in order and makes them, and presents the frame. The game goes on with its next frame meanwhile, at most
// one frame ahead (GlPostFrame).
//
// A call that does give an answer (glGen*, glGet*, shaders), and any function not known here, is made on that thread
// too, and the caller waits: everything queued before it has been done by then, so it sees the same state as ever.
//
// The calls made are the ones shim_gl.cpp would have handed the game, so its checks and its own bookkeeping run on the
// GL thread, unchanged. What this file keeps for itself is what a copy needs: which vertex attributes read the game's
// memory (shadow below), and the unpack alignment.
//
// ARC_GL_THREAD=0: no thread, the calls are made where the game makes them, as before.

#include "gl_queue.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "shim.h"

#if defined(_WIN32) && defined(ARC_HAVE_SDL2)
#include <intrin.h>
#include <windows.h>

namespace arc {
namespace {

using Gl12 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                          uint64_t, uint64_t, uint64_t);

// --- what each function needs ------------------------------------------------------------------------------------
enum Kind : uint8_t {
  kAsk,  // wait for it: it answers, or it is not known here
  kPlain,
  kData,         // data_arg points to data_unit bytes times the count in count_arg (no count_arg: data_unit counts)
  kBindBuffer,   // the kinds from here on also keep the shadow
  kDeleteBuffers,
  kPointer,
  kArrayOn,
  kArrayOff,
  kPixelStore,
  kBufferData,
  kBufferSub,
  kTexImage,
  kTexSub,
  kDrawElements,
  kDrawArrays,
};
struct Known {
  const char* name;
  Kind kind;
  int8_t count_arg, data_arg;
  uint8_t data_unit;
};
const Known kKnown[] = {
    {"glUniformMatrix4fv", kData, 1, 3, 64},
    {"glUniformMatrix3fv", kData, 1, 3, 36},
    {"glUniformMatrix2fv", kData, 1, 3, 16},
    {"glUniform4fv", kData, 1, 2, 16},
    {"glUniform3fv", kData, 1, 2, 12},
    {"glUniform2fv", kData, 1, 2, 8},
    {"glUniform1fv", kData, 1, 2, 4},
    {"glUniform4iv", kData, 1, 2, 16},
    {"glUniform3iv", kData, 1, 2, 12},
    {"glUniform2iv", kData, 1, 2, 8},
    {"glUniform1iv", kData, 1, 2, 4},
    {"glDeleteTextures", kData, 0, 1, 4},
    {"glDeleteBuffers", kDeleteBuffers, 0, 1, 4},
    {"glBindBuffer", kBindBuffer, 0, 0, 0},
    {"glVertexAttribPointer", kPointer, 0, 0, 0},
    {"glEnableVertexAttribArray", kArrayOn, 0, 0, 0},
    {"glDisableVertexAttribArray", kArrayOff, 0, 0, 0},
    {"glPixelStorei", kPixelStore, 0, 0, 0},
    {"glBufferData", kBufferData, 0, 0, 0},
    {"glBufferSubData", kBufferSub, 0, 0, 0},
    {"glTexImage2D", kTexImage, 0, 0, 0},
    {"glTexSubImage2D", kTexSub, 0, 0, 0},
    {"glDrawElements", kDrawElements, 0, 0, 0},
    {"glDrawArrays", kDrawArrays, 0, 0, 0},
    {"glActiveTexture", kPlain, 0, 0, 0},
    {"glAttachShader", kPlain, 0, 0, 0},
    {"glBindFramebuffer", kPlain, 0, 0, 0},
    {"glBindRenderbuffer", kPlain, 0, 0, 0},
    {"glBindTexture", kPlain, 0, 0, 0},
    {"glBlendEquation", kPlain, 0, 0, 0},
    {"glBlendEquationSeparate", kPlain, 0, 0, 0},
    {"glBlendFunc", kPlain, 0, 0, 0},
    {"glBlendFuncSeparate", kPlain, 0, 0, 0},
    {"glClear", kPlain, 0, 0, 0},
    {"glClearStencil", kPlain, 0, 0, 0},
    {"glColorMask", kPlain, 0, 0, 0},
    {"glCullFace", kPlain, 0, 0, 0},
    {"glDeleteProgram", kPlain, 0, 0, 0},
    {"glDeleteShader", kPlain, 0, 0, 0},
    {"glDepthFunc", kPlain, 0, 0, 0},
    {"glDepthMask", kPlain, 0, 0, 0},
    {"glDisable", kPlain, 0, 0, 0},
    {"glEnable", kPlain, 0, 0, 0},
    {"glFlush", kPlain, 0, 0, 0},
    {"glFrontFace", kPlain, 0, 0, 0},
    {"glGenerateMipmap", kPlain, 0, 0, 0},
    {"glHint", kPlain, 0, 0, 0},
    {"glScissor", kPlain, 0, 0, 0},
    {"glStencilFunc", kPlain, 0, 0, 0},
    {"glStencilMask", kPlain, 0, 0, 0},
    {"glStencilOp", kPlain, 0, 0, 0},
    {"glTexParameteri", kPlain, 0, 0, 0},
    {"glUniform1i", kPlain, 0, 0, 0},
    {"glUniform2i", kPlain, 0, 0, 0},
    {"glUniform3i", kPlain, 0, 0, 0},
    {"glUniform4i", kPlain, 0, 0, 0},
    {"glUseProgram", kPlain, 0, 0, 0},
    {"glViewport", kPlain, 0, 0, 0},
};

struct Slot {
  Gl12 real = nullptr;
  Known how{};
  char name[40] = {};
  std::atomic<long> asked{0};
};
constexpr int kSlots = 96;
Slot g_slot[kSlots];
int g_slots = 0;
Gl12 g_bind_buffer = nullptr, g_pointer = nullptr;  // as the game would call them

// --- the ring ----------------------------------------------------------------------------------------------------
// One writer at a time (the guest thread, or the main thread while the guest thread rests) and one reader. Positions
// only grow; a position modulo the size is the place. A command never runs over the end: the rest is skipped.
enum Op : uint16_t { kCall, kCtx, kDraw, kSkip, kFunction, kAnswer };
struct Head {
  uint32_t bytes;  // of the whole command
  uint16_t op;
  uint16_t slot;
  uint64_t more;  // kCall: which argument points into the command (below 12), at kCallBytes
};
constexpr size_t kRing = size_t{64} << 20;
constexpr size_t kMost = kRing / 4;                        // a longer call waits instead
constexpr size_t kCallBytes = sizeof(Head) + 10 * 8;       // ten arguments: one more than any function here takes
static_assert(kCallBytes % 16 == 0);
unsigned char* g_ring = nullptr;
std::atomic<uint64_t> g_head{0}, g_tail{0};  // written and published; read and done
uint64_t g_write = 0;                        // the writer's own, ahead of g_head
int g_unpublished = 0;
std::atomic<bool> g_asleep{false};
HANDLE g_wake = nullptr;

std::atomic<bool> g_on{false}, g_lent{false};
thread_local bool t_here = false;
thread_local void (*t_wait)(void*) = nullptr;
std::function<void()> g_make_current;
bool g_need_current = true;  // the GL thread's own
uint32_t g_there_array = 0;  // the GL thread's own: the array buffer bound, as the game's calls left it

long long g_calls = 0, g_bytes = 0, g_answers = 0, g_full = 0, g_raw_draws = 0, g_frame_waits = 0;
long long g_answer_us = 0, g_frame_wait_us = 0;

int64_t NowUs() {
  static const int64_t f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x.QuadPart; }();
  LARGE_INTEGER x;
  QueryPerformanceCounter(&x);
  return x.QuadPart / f * 1000000 + x.QuadPart % f * 1000000 / f;
}

void Publish() {
  g_unpublished = 0;
  if (g_head.load(std::memory_order_relaxed) == g_write) return;
  g_head.store(g_write, std::memory_order_seq_cst);
  if (g_asleep.load(std::memory_order_seq_cst)) SetEvent(g_wake);
}

// Room for one command of n bytes, filled in by the caller and then passed on with Done.
unsigned char* Room(size_t n) {
  const size_t at = static_cast<size_t>(g_write % kRing);
  const size_t skip = at + n > kRing ? kRing - at : 0;
  const auto full = [&] { return g_write + skip + n - g_tail.load(std::memory_order_acquire) > kRing; };
  if (full()) {
    ++g_full;
    Publish();
    for (int i = 0; full(); ++i) {
      if (i < 200) _mm_pause();
      else Sleep(i < 400 ? 0 : 1);
    }
  }
  if (skip) {
    // Places are multiples of 16, and so is what is left before the end: there is room for a head.
    Head h{static_cast<uint32_t>(skip), kSkip, 0, 0};
    memcpy(g_ring + at, &h, sizeof h);
    g_write += skip;
  }
  return g_ring + g_write % kRing;
}

void Done(size_t n) {
  g_write += n;
  ++g_calls;
  g_bytes += static_cast<long long>(n);
  if (++g_unpublished >= 48 || n > 65536) Publish();
}

constexpr size_t Up16(size_t n) { return (n + 15) & ~size_t{15}; }

void PutCall(int k, const uint64_t* a, int data_arg = 15, const void* data = nullptr, size_t size = 0) {
  const size_t n = kCallBytes + Up16(size);
  unsigned char* p = Room(n);
  const Head h{static_cast<uint32_t>(n), kCall, static_cast<uint16_t>(k), static_cast<uint64_t>(data_arg)};
  memcpy(p, &h, sizeof h);
  memcpy(p + sizeof h, a, 10 * 8);
  if (size) memcpy(p + kCallBytes, data, size);
  Done(n);
}

// --- waiting for an answer ---------------------------------------------------------------------------------------
struct Answer {
  const std::function<void()>* fn;
  std::atomic<int> done{0};  // 1: done; 2: done, and the GL thread no longer touches this
  HANDLE event;
};
HANDLE ThreadEvent() {
  thread_local HANDLE e = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  return e;
}
void WaitEvent(HANDLE e) {
  if (t_wait) t_wait(e);
  else WaitForSingleObject(e, INFINITE);
}

void RunThere(const std::function<void()>& fn) {
  const int64_t t0 = NowUs();
  Answer w;
  w.fn = &fn;
  w.event = ThreadEvent();
  unsigned char* p = Room(32);
  const Head h{32, kAnswer, 0, reinterpret_cast<uint64_t>(&w)};
  memcpy(p, &h, sizeof h);
  Done(32);
  Publish();
  // The event is always set, and always taken: it belongs to this thread and must be clean for the next time.
  do WaitEvent(w.event);
  while (!w.done.load(std::memory_order_acquire));
  ++g_answers;
  g_answer_us += NowUs() - t0;
}

// --- the shadow: what a draw reads from the game's memory ----------------------------------------------------------
struct Attribute {
  bool on = false;
  uint32_t size = 0, type = 0, norm = 0, stride = 0, buffer = 0;
  uint64_t at = 0;
};
Attribute g_attribute[17];  // by the game's own index
uint32_t g_array = 0, g_element = 0;
int g_unpack = 4;
// What is in each index buffer: a sprite's vertices are in the game's memory while its indices are in a buffer, and how
// far the vertices go is the highest index the draw uses.
std::unordered_map<uint32_t, std::vector<unsigned char>> g_indices;
int g_picture_w = 0, g_picture_h = 0;  // ShimGlNextAtlasPicture, for the size of a blank's copy

size_t TypeSize(uint32_t t) {
  return t == 0x1400 || t == 0x1401 ? 1 : t == 0x1402 || t == 0x1403 ? 2 : 4;
}
// Bytes of one pixel, 0 if the format is not known here.
size_t PixelSize(uint32_t format, uint32_t type) {
  if (type == 0x8033 || type == 0x8034 || type == 0x8363) return 2;
  if (type != 0x1401) return 0;
  switch (format) {
    case 0x1908: case 0x80E1: return 4;  // RGBA, BGRA
    case 0x1907: return 3;
    case 0x190A: return 2;  // luminance and alpha
    case 0x1906: case 0x1909: return 1;
    default: return 0;
  }
}
// What GL reads for a w x h picture; SIZE_MAX if the format is not known here.
size_t PictureBytes(int w, int h, uint32_t format, uint32_t type) {
  if (w <= 0 || h <= 0) return 0;
  const size_t px = PixelSize(format, type);
  if (!px) return SIZE_MAX;
  const size_t row = (px * w + g_unpack - 1) / g_unpack * g_unpack;
  return row * (h - 1) + px * w;
}

// A draw with the sources of its vertex attributes: each either in the command or where the game has it.
struct DrawAttribute {
  uint32_t index, size, type, norm, stride;
  uint32_t copied;  // offset in the command, 0: at
  uint64_t at;
};
struct DrawCommand {
  Head h;
  uint64_t a[4];
  uint32_t index_copy, n;  // offset of the indices in the command, 0: as given
  DrawAttribute attribute[16];
};

void MakeDraw(const DrawCommand& d, const unsigned char* base) {
  const uint32_t array = g_there_array;
  if (d.n && array) g_bind_buffer(0x8892, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  for (uint32_t i = 0; i < d.n; ++i) {
    const DrawAttribute& x = d.attribute[i];
    g_pointer(x.index, x.size, x.type, x.norm, x.stride, x.copied ? reinterpret_cast<uint64_t>(base + x.copied) : x.at,
              0, 0, 0, 0, 0, 0);
  }
  if (d.n && array) g_bind_buffer(0x8892, array, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  g_slot[d.h.slot].real(d.a[0], d.a[1], d.a[2],
                        d.index_copy ? reinterpret_cast<uint64_t>(base + d.index_copy) : d.a[3], 0, 0, 0, 0, 0, 0, 0, 0);
}

void Draw(int k, const uint64_t* a, bool elements) {
  const int count = static_cast<int>(a[elements ? 1 : 2]);
  const bool own_indices = elements && g_element == 0 && a[3] >= 0x10000;
  DrawCommand d;
  d.n = 0;
  d.index_copy = 0;
  memcpy(d.a, a, sizeof d.a);
  for (uint32_t i = 0; i < 17 && d.n < 16; ++i) {
    const Attribute& x = g_attribute[i];
    if (x.on && x.buffer == 0 && x.at >= 0x10000)
      d.attribute[d.n++] = {i, x.size, x.type, x.norm, x.stride, 0, x.at};
  }
  if (count <= 0 || (!d.n && !own_indices)) return PutCall(k, a);
  // The memory the draw reads: up to the highest vertex its indices name.
  bool copy = true;
  size_t index_bytes = 0;
  uint64_t highest = 0;
  if (elements) {
    const uint32_t type = static_cast<uint32_t>(a[2]);
    index_bytes = TypeSize(type) * count;
    const unsigned char* from = nullptr;
    if (own_indices) {
      if (TouchReadable(a[3], a[3] + index_bytes - 1)) from = reinterpret_cast<const unsigned char*>(a[3]);
    } else if (g_element) {
      const auto it = g_indices.find(g_element);
      if (it != g_indices.end() && a[3] + index_bytes <= it->second.size()) from = it->second.data() + a[3];
    }
    const auto most = [&](auto unit) {
      decltype(unit) m = 0, x;
      for (int i = 0; i < count; ++i) memcpy(&x, from + i * sizeof x, sizeof x), m = x > m ? x : m;
      return static_cast<uint64_t>(m);
    };
    if (!from) copy = false;
    else if (type == 0x1403) highest = most(uint16_t{});
    else if (type == 0x1401) highest = most(uint8_t{});
    else if (type == 0x1405) highest = most(uint32_t{});
    else copy = false;
  } else {
    const int first = static_cast<int>(a[1]);
    highest = static_cast<uint64_t>((first > 0 ? first : 0)) + count - 1;
  }
  const size_t start = Up16(offsetof(DrawCommand, attribute) + d.n * sizeof(DrawAttribute));
  size_t total = start + (own_indices ? Up16(index_bytes) : 0);
  uint64_t lo = ~0ull, hi = 0;  // of all attributes together: they are nearly always fields of one vertex
  uint64_t end[16];
  size_t each = 0;
  if (copy && d.n) {
    for (uint32_t i = 0; i < d.n; ++i) {
      const DrawAttribute& x = d.attribute[i];
      const uint64_t elem = static_cast<uint64_t>(x.size) * TypeSize(x.type), step = x.stride ? x.stride : elem;
      end[i] = x.at + step * highest + elem;
      if (!TouchReadable(x.at, end[i] - 1)) copy = false;
      lo = std::min(lo, x.at), hi = std::max(hi, end[i]);
      each += Up16(static_cast<size_t>(end[i] - x.at));
    }
    total += std::min<uint64_t>(each, Up16(hi - lo));
  }
  if (!copy || total > kMost) {
    // Memory that cannot be read to the end, or more than a command holds: made while the game waits, from where the
    // game has it. The checks in shim_gl.cpp decide what becomes of it.
    ++g_raw_draws;
    d.h = {0, kDraw, static_cast<uint16_t>(k), 0};
    return RunThere([&] { MakeDraw(d, nullptr); });
  }
  unsigned char* p = Room(total);
  d.h = {static_cast<uint32_t>(total), kDraw, static_cast<uint16_t>(k), 0};
  size_t at = start;
  if (own_indices) {
    d.index_copy = static_cast<uint32_t>(at);
    memcpy(p + at, reinterpret_cast<const void*>(a[3]), index_bytes);
    at += Up16(index_bytes);
  }
  if (d.n && Up16(hi - lo) <= each) {
    memcpy(p + at, reinterpret_cast<const void*>(lo), static_cast<size_t>(hi - lo));
    for (uint32_t i = 0; i < d.n; ++i)
      d.attribute[i].copied = static_cast<uint32_t>(at + (d.attribute[i].at - lo));
  } else {
    for (uint32_t i = 0; i < d.n; ++i) {
      const size_t n = static_cast<size_t>(end[i] - d.attribute[i].at);
      memcpy(p + at, reinterpret_cast<const void*>(d.attribute[i].at), n);
      d.attribute[i].copied = static_cast<uint32_t>(at);
      at += Up16(n);
    }
  }
  memcpy(p, &d, offsetof(DrawCommand, attribute) + d.n * sizeof(DrawAttribute));
  Done(total);
}

uint64_t Ask(int k, const uint64_t* a) {
  ++g_slot[k].asked;
  uint64_t r = 0;
  RunThere([&] { r = g_slot[k].real(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]); });
  return r;
}

uint64_t Route(int k, const uint64_t* a) {
  Slot& s = g_slot[k];
  if (!g_on.load(std::memory_order_relaxed) || t_here || g_lent.load(std::memory_order_relaxed))
    return s.real(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
  const auto u32 = [&](int i) { return static_cast<uint32_t>(a[i]); };
  switch (s.how.kind) {
    case kPlain:
      PutCall(k, a);
      return 0;
    case kData: {
      const int n = static_cast<int>(a[s.how.count_arg]);
      const uint64_t at = a[s.how.data_arg];
      if (n <= 0 || !at) PutCall(k, a);
      else PutCall(k, a, s.how.data_arg, reinterpret_cast<const void*>(at), size_t{s.how.data_unit} * n);
      return 0;
    }
    case kBindBuffer:
      if (u32(0) == 0x8892) g_array = u32(1);
      if (u32(0) == 0x8893) g_element = u32(1);
      PutCall(k, a);
      return 0;
    case kDeleteBuffers: {
      const int n = static_cast<int>(a[0]);
      const uint32_t* id = reinterpret_cast<const uint32_t*>(a[1]);
      for (int i = 0; id && i < n; ++i) {
        if (id[i] && g_array == id[i]) g_array = 0;
        if (id[i] && g_element == id[i]) g_element = 0;
        g_indices.erase(id[i]);
      }
      if (n > 0 && id) PutCall(k, a, 1, id, size_t{4} * n);
      return 0;
    }
    case kPointer:
      if (u32(0) < 17) {
        g_attribute[u32(0)] = {g_attribute[u32(0)].on, u32(1), u32(2), u32(3) & 0xff, u32(4), g_array, a[5]};
        // From the game's memory: set at each draw that reads it, to the copy that goes with the draw.
        if (g_array == 0 && a[5] >= 0x10000) return 0;
      }
      PutCall(k, a);
      return 0;
    case kArrayOn:
    case kArrayOff:
      if (u32(0) < 17) g_attribute[u32(0)].on = s.how.kind == kArrayOn;
      PutCall(k, a);
      return 0;
    case kPixelStore:
      if (u32(0) == 0x0CF5 /* GL_UNPACK_ALIGNMENT */ && u32(1) >= 1 && u32(1) <= 8) g_unpack = static_cast<int>(u32(1));
      PutCall(k, a);
      return 0;
    case kBufferData: {
      if (u32(0) == 0x8893 && g_element) {
        const unsigned char* from = reinterpret_cast<const unsigned char*>(a[2]);
        std::vector<unsigned char>& to = g_indices[g_element];
        if (from) to.assign(from, from + a[1]);
        else to.assign(a[1], 0);
      }
      if (!a[2]) PutCall(k, a);
      else if (a[1] > kMost - kCallBytes) return Ask(k, a);
      else PutCall(k, a, 2, reinterpret_cast<const void*>(a[2]), static_cast<size_t>(a[1]));
      return 0;
    }
    case kBufferSub: {
      if (u32(0) == 0x8893 && g_element && a[3]) {
        std::vector<unsigned char>& to = g_indices[g_element];
        if (a[1] + a[2] <= to.size()) memcpy(to.data() + a[1], reinterpret_cast<const void*>(a[3]), a[2]);
      }
      if (!a[3] || a[2] > kMost - kCallBytes) return Ask(k, a);
      PutCall(k, a, 3, reinterpret_cast<const void*>(a[3]), static_cast<size_t>(a[2]));
      return 0;
    }
    case kTexImage: {
      if (!a[8]) {
        PutCall(k, a);
        return 0;
      }
      const size_t n = PictureBytes(static_cast<int>(a[3]), static_cast<int>(a[4]), u32(6), u32(7));
      if (n > kMost - kCallBytes) return Ask(k, a);
      PutCall(k, a, 8, reinterpret_cast<const void*>(a[8]), n);
      return 0;
    }
    case kTexSub: {
      const int w = static_cast<int>(a[4]), h = static_cast<int>(a[5]);
      size_t n = PictureBytes(w, h, u32(6), u32(7));
      if (g_picture_w > 0 && w == g_picture_w && h == g_picture_h) {
        g_picture_w = 0;
      } else if (g_picture_w > 0 && w >= g_picture_w && h >= g_picture_h) {
        // The blank under an atlas picture: shim_gl.cpp uses two strips beside the picture, read from its start.
        constexpr int kEdge = 4;
        const int right = std::min(w - g_picture_w, kEdge), below = std::min(h - g_picture_h, kEdge);
        n = std::max(PictureBytes(right, g_picture_h, u32(6), u32(7)),
                     PictureBytes(g_picture_w + right, below, u32(6), u32(7)));
      }
      if (!a[8] || n > kMost - kCallBytes) return Ask(k, a);
      PutCall(k, a, 8, reinterpret_cast<const void*>(a[8]), n);
      return 0;
    }
    case kDrawElements:
      Draw(k, a, true);
      return 0;
    case kDrawArrays:
      Draw(k, a, false);
      return 0;
    case kAsk:
      break;
  }
  return Ask(k, a);
}

template <int K>
uint64_t Thunk(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h,
               uint64_t i, uint64_t j, uint64_t k, uint64_t l) {
  const uint64_t v[12] = {a, b, c, d, e, f, g, h, i, j, k, l};
  return Route(K, v);
}
template <int... K>
const Gl12* Thunks(std::integer_sequence<int, K...>) {
  static const Gl12 t[] = {Thunk<K>...};
  return t;
}

// --- the thread --------------------------------------------------------------------------------------------------
struct CtxCall {
  Head h;  // more: the function
  uint64_t x[2];
  float s[4];
};
HANDLE g_frame_done = nullptr;
std::atomic<int> g_frames_out{0};

void Make(unsigned char* p) {
  Head h;
  memcpy(&h, p, sizeof h);
  if (g_need_current && h.op != kSkip) {
    g_need_current = false;
    g_make_current();
  }
  switch (h.op) {
    case kCall: {
      uint64_t a[10];
      memcpy(a, p + sizeof h, sizeof a);
      if (h.more < 10) a[h.more] = reinterpret_cast<uint64_t>(p + kCallBytes);
      Slot& s = g_slot[h.slot];
      if (s.how.kind == kBindBuffer && static_cast<uint32_t>(a[0]) == 0x8892) g_there_array = static_cast<uint32_t>(a[1]);
      if (s.how.kind == kDeleteBuffers) {
        const uint32_t* id = reinterpret_cast<const uint32_t*>(a[1]);
        for (int i = 0; i < static_cast<int>(a[0]); ++i)
          if (id[i] && id[i] == g_there_array) g_there_array = 0;
      }
      s.real(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], 0, 0);
      break;
    }
    case kCtx: {
      CtxCall x;
      memcpy(&x, p, sizeof x);
      Arm64Ctx c;
      memset(&c, 0, sizeof c);
      c.x[0] = x.x[0], c.x[1] = x.x[1];
      for (int i = 0; i < 4; ++i) c.q[i].f32[0] = x.s[i];
      reinterpret_cast<ArcCtxFn>(x.h.more)(&c);
      break;
    }
    case kDraw:
      MakeDraw(*reinterpret_cast<const DrawCommand*>(p), p);
      break;
    case kFunction: {
      auto* fn = reinterpret_cast<std::function<void()>*>(h.more);
      (*fn)();
      delete fn;
      g_frames_out.fetch_sub(1, std::memory_order_seq_cst);
      SetEvent(g_frame_done);
      break;
    }
    case kAnswer: {
      Answer* w = reinterpret_cast<Answer*>(h.more);
      const HANDLE e = w->event;
      (*w->fn)();
      w->done.store(1, std::memory_order_release);
      SetEvent(e);
      break;
    }
    default: break;
  }
}

int (*g_fault_filter)(void*) = nullptr;
void (*g_fault_then)() = nullptr;

// The loop is a function of its own: the guard in Thread covers calls made inside __try, not code written there.
__declspec(noinline) void Loop() {
  uint64_t at = 0;
  for (;;) {
    uint64_t head = g_head.load(std::memory_order_acquire);
    if (head == at) {
      for (int i = 0; i < 2000 && head == at; ++i) {
        _mm_pause();
        head = g_head.load(std::memory_order_acquire);
      }
      if (head == at) {
        g_asleep.store(true, std::memory_order_seq_cst);
        if (g_head.load(std::memory_order_seq_cst) == at) WaitForSingleObject(g_wake, INFINITE);
        g_asleep.store(false, std::memory_order_seq_cst);
        continue;
      }
    }
    while (at != head) {
      unsigned char* p = g_ring + at % kRing;
      uint32_t bytes;
      memcpy(&bytes, p, sizeof bytes);
      Make(p);
      at += bytes;
      g_tail.store(at, std::memory_order_release);
    }
  }
}

int FaultFilterHere(void* ep) { return g_fault_filter ? g_fault_filter(ep) : 0 /* EXCEPTION_CONTINUE_SEARCH */; }

DWORD WINAPI Thread(void*) {
  t_here = true;
  __try {
    Loop();
  } __except (FaultFilterHere(GetExceptionInformation())) {
    if (g_fault_then) g_fault_then();
  }
  return 0;
}

bool Wanted() {
  static const bool on = [] {
    const char* e = getenv("ARC_GL_THREAD");
    if (e && *e == '0') return false;
    // These look at the game's call stack, or name its frame, at the moment of a draw.
    for (const char* v : {"ARC_GL_SKIP_TEX", "ARC_GL_TRACE_FRAME", "ARC_GL_WHO", "ARC_GL_VERTS", "ARC_GL_CENSUS",
                          "ARC_GL_BUILDER", "ARC_THREAD_PER_CALL", "ARC_GL_HANDOVER", "ARC_GL_STREAM"})
      if (const char* s = getenv(v); s && *s && *s != '0') return false;  // set to 0 is off, as everywhere else
    return true;
  }();
  return on;
}

}  // namespace

uint64_t GlQueueWrap(const char* name, uint64_t real) {
  if (!real || !Wanted()) return real;
  static const Gl12* const thunks = Thunks(std::make_integer_sequence<int, kSlots>{});
  for (int i = 0; i < g_slots; ++i)
    if (strcmp(g_slot[i].name, name) == 0) return reinterpret_cast<uint64_t>(thunks[i]);
  if (g_slots >= kSlots || strlen(name) >= sizeof g_slot[0].name) {
    fprintf(stderr, "[glq] no place for %s: the calls stay on the game's thread\n", name);
    return real;
  }
  Slot& s = g_slot[g_slots];
  s.real = reinterpret_cast<Gl12>(real);
  strcpy(s.name, name);
  s.how = {name, kAsk, 0, 0, 0};
  for (const Known& k : kKnown)
    if (strcmp(k.name, name) == 0) s.how = k;
  if (s.how.kind == kBindBuffer) g_bind_buffer = s.real;
  if (s.how.kind == kPointer) g_pointer = s.real;
  return reinterpret_cast<uint64_t>(thunks[g_slots++]);
}

bool GlQueueCtx(ArcCtxFn fn, Arm64Ctx* c) {
  if (!g_on.load(std::memory_order_relaxed) || t_here || g_lent.load(std::memory_order_relaxed)) return false;
  CtxCall x;
  static_assert(sizeof(CtxCall) % 16 == 0);
  x.h = {sizeof x, kCtx, 0, reinterpret_cast<uint64_t>(fn)};
  x.x[0] = c->x[0], x.x[1] = c->x[1];
  for (int i = 0; i < 4; ++i) x.s[i] = c->q[i].f32[0];
  memcpy(Room(sizeof x), &x, sizeof x);
  Done(sizeof x);
  return true;
}

void GlQueueNextPicture(int w, int h) { g_picture_w = w, g_picture_h = h; }

void GlQueueStart(std::function<void()> make_current) {
  if (g_on || !Wanted()) return;
  if (!g_bind_buffer || !g_pointer) {
    fprintf(stderr, "[glq] glBindBuffer or glVertexAttribPointer not bound: the calls stay on the game's thread\n");
    return;
  }
  g_ring = static_cast<unsigned char*>(VirtualAlloc(nullptr, kRing, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  g_frame_done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
  if (!g_ring || !g_wake || !g_frame_done) return;
  g_make_current = std::move(make_current);
  const HANDLE t = CreateThread(nullptr, 8u << 20, Thread, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (!t) return;
  SetThreadDescription(t, L"graphics calls");
  CloseHandle(t);
  g_on = true;
  fprintf(stderr, "[glq] graphics calls on their own thread\n");
}

bool GlQueueOn() { return g_on.load(std::memory_order_relaxed); }
bool GlQueueHere() { return t_here; }

void GlRun(const std::function<void()>& fn) {
  if (!g_on || t_here || g_lent) fn();
  else RunThere(fn);
}

void GlPostFrame(std::function<void()> fn) {
  const int64_t t0 = NowUs();
  bool waited = false;
  while (g_frames_out.load(std::memory_order_seq_cst) >= 1) {
    waited = true;
    WaitEvent(g_frame_done);
  }
  if (waited) ++g_frame_waits, g_frame_wait_us += NowUs() - t0;
  g_frames_out.fetch_add(1, std::memory_order_seq_cst);
  unsigned char* p = Room(32);
  const Head h{32, kFunction, 0, reinterpret_cast<uint64_t>(new std::function<void()>(std::move(fn)))};
  memcpy(p, &h, sizeof h);
  Done(32);
  Publish();
}

void GlLend(const std::function<void()>& release) {
  if (!g_on || g_lent) return;
  RunThere([&] {
    release();
    g_need_current = true;
  });
  g_lent = true;
}
void GlTakeBack() { g_lent = false; }

void GlQueueWaitWith(void (*wait)(void*)) { t_wait = wait; }

void GlQueueOnFault(int (*filter)(void*), void (*then)()) {
  g_fault_filter = filter;
  g_fault_then = then;
}

void GlQueueReport(FILE* out) {
  if (!g_on) return;
  fprintf(out,
          "[glq] %lld calls queued (%lld MB), ring full %lld times; %lld waits for an answer (%lld ms), %lld of them draws "
          "from memory not copied; %lld waits for the frame before (%lld ms)\n",
          g_calls, g_bytes >> 20, g_full, g_answers, g_answer_us / 1000, g_raw_draws, g_frame_waits,
          g_frame_wait_us / 1000);
  for (int i = 0; i < g_slots; ++i)
    if (const long n = g_slot[i].asked.load()) fprintf(out, "[glq]   waited for %s: %ld\n", g_slot[i].name, n);
}

}  // namespace arc

#else

namespace arc {
uint64_t GlQueueWrap(const char*, uint64_t real) { return real; }
bool GlQueueCtx(ArcCtxFn, Arm64Ctx*) { return false; }
void GlQueueNextPicture(int, int) {}
void GlQueueStart(std::function<void()>) {}
bool GlQueueOn() { return false; }
bool GlQueueHere() { return false; }
void GlRun(const std::function<void()>& fn) { fn(); }
void GlPostFrame(std::function<void()> fn) { fn(); }
void GlLend(const std::function<void()>&) {}
void GlTakeBack() {}
void GlQueueWaitWith(void (*)(void*)) {}
void GlQueueOnFault(int (*)(void*), void (*)()) {}
void GlQueueReport(FILE*) {}
}  // namespace arc

#endif

// textpool_src.cpp -- the game's text pools without re-reading their files for every new key (local, 2026-12-06,
// load step 3; docs\LOAD-ANALYSIS-2026-12-05.md, finding 3).
//
// How a text pool answers a key (pool class: lookup 0x142e980 in vtable slot +0x10, vtable 0x1a54c58):
//
//   1. its map at pool +8 (0x1430fdc): every text already read;
//   2. else the search 0x142eb4c(pool, &key): for each source in the vector at pool +0x30 .. +0x38 (a source: key
//      prefix at +0, separator flag +0x40, mode int at +0x30, file stream at +0x38) whose prefix matches, the key
//      is split into a section and an entry name, and 0x142f378(pool, stream, section, entry, mode) reads the file.
//
// The file (a .sbtp in the scripts package) is a list of sections (name length byte, name, big-endian entry count),
// each followed by its entries (key length byte, key, big-endian value length, value). 0x142f378 seeks its stream
// to 0 and reads it 4 KB at a time from the start, every time:
//   mode 0  to the section, then to the asked entry; only that entry goes in the map. A missing key is not
//           remembered.
//   mode 1  the whole section goes in the map, and the section on the pool's "already read" list (+0x68), so a
//           later search of it returns at once.
//   mode 2  as 1, plus a list of the section's keys (+0x48).
// The stream is a zip entry (vtable 0x1a50530): read 0x13e4194, seek 0x13e4410, remaining 0x13e4168. Position at
// +0x18; open flag +0x2c; the zip entry at +0xb8 (data offset +0x10, method +0x14, compressed size +0x1c, size
// +0x20); the archive at +0xb0. Seeking back to 0 restarts inflate, and each read seeks the archive file and
// inflates again: every search inflates the file from its start up to the section it wants.
//
// Measured 2026-12-06 (hidden runs, the quests load of the test town): the core pool's 5 sources are mode 0; 1,130
// searches in 3.1 to 3.6 s, about 680 MB inflated. 148 of them are quest names (one section per quest, each asked
// once) at 20 to 40 ms each, 2.8 s together.
//
// The change (ARC_TEXT_CACHE, default on; 0 off): the stream of each text source is inflated once, with the game's
// own read, into a copy kept here (10 files, 10.4 MB, 40 ms); after that every read of that stream is served from
// the copy and only its position (+0x18) moves, as the game's read moves it. Seek, "remaining" and end-of-file read
// that position, so they agree. The game's search, parser and map inserts run unchanged, in the game's own modes;
// only the repeated inflating is gone. Measured: searches 3.06 s -> 0.30 s, the load frames 18.5 s -> 14.7 s, the
// same text for every one of 16,926 lookups (trace hash equal with the change on and off).
//
// Tried and dropped: switching mode-0 sources to mode 1 (whole sections). Same answers, but with the copies it
// saved nothing measurable (0.29 s against 0.30 s) and it keeps whole sections in memory. A first version that
// remembered missing keys saved about 0.1 s: the cost was in keys that were found, not in missing ones.
//
// Tests: ARC_TEXT_TRACE=1 hashes every pool lookup (key and text) in order, so two runs can be compared
// ("[text-trace] N lookups, hash H"). ARC_TEXT_SEARCH_LOG=1 logs every search with its key and time.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kSearch = 0x142eb4c;    // (pool, &key string) -> the text, or 0 when no source has the key
constexpr uint64_t kLookup = 0x142e980;    // (pool, key char*, flags) -> the text (the pool's vtable slot +0x10)
constexpr uint64_t kZipRead = 0x13e4194;   // (stream, buffer, count) -> bytes read
constexpr uint64_t kZipSeek = 0x13e4410;   // (stream, position)
constexpr uint64_t kZipVtable = 0x1a50530;

// ---- settings and totals --------------------------------------------------------------------------------------------
// ARC_TEXT_CACHE: unset or 1 on; 0 off; check: copies made, every read still the game's, and compared with the copy.
bool CacheOn() {
  static const bool on = !SettingOff("ARC_TEXT_CACHE");
  return on;
}
bool CheckMode() {
  static const bool check = SettingIs("ARC_TEXT_CACHE", 'c');
  return check;
}
struct Stats {
  long searches = 0, cached_files = 0, served = 0, refused = 0, checked = 0, different = 0;
  double search_ms = 0, fill_ms = 0;
  uint64_t cached_bytes = 0, served_bytes = 0, checked_bytes = 0;
};

std::mutex g_lock;
Stats g_stats;
long g_last_call_frame = 0;

// ---- the stream copies ----------------------------------------------------------------------------------------------
// What a copy belongs to: the stream's archive and zip entry, and the entry's own fields, checked on every read, so
// a stream freed and another made at the same address is never served the wrong file.
struct Identity {
  uint64_t archive = 0, entry = 0;
  uint32_t offset = 0, csize = 0, size = 0;
  uint16_t method = 0;
  bool operator==(const Identity& o) const {
    return archive == o.archive && entry == o.entry && offset == o.offset && csize == o.csize && size == o.size &&
           method == o.method;
  }
};

struct Copy {
  Identity id;
  bool filled = false, failed = false;
  std::vector<uint8_t> bytes;
};

std::unordered_map<uint64_t, Copy> g_copies;  // by stream; only text-source streams are put here
thread_local bool t_filling = false;          // the hook's own reads while filling a copy go to the game's read

bool ReadIdentity(uint64_t stream, Identity* id) {
  if (!stream || !Readable(stream, 0xc0) || Ptr(stream) != At(kZipVtable)) return false;
  const uint64_t entry = Ptr(stream + 0xb8);
  if (!entry || !Readable(entry, 0x24)) return false;
  id->archive = Ptr(stream + 0xb0);
  id->entry = entry;
  id->offset = Get<uint32_t>(entry + 0x10);
  id->method = Get<uint16_t>(entry + 0x14);
  id->csize = Get<uint32_t>(entry + 0x1c);
  id->size = Get<uint32_t>(entry + 0x20);
  return true;
}

// A text source's stream: remembered, to be copied at its first read from the start.
void Register(uint64_t stream) {
  Identity id;
  if (!ReadIdentity(stream, &id)) return;
  Copy& c = g_copies[stream];
  if (!(c.id == id)) {
    c = Copy();
    c.id = id;
  }
}

// The whole entry, read with the game's own read from the start, then the stream put back at the start (the game's
// seek restarts inflate there). Called at a read from position 0, the way every search begins.
void Fill(uint64_t stream, Copy& c) {
  const auto t0 = std::chrono::steady_clock::now();
  c.bytes.resize(c.id.size);
  uint64_t got = 0;
  t_filling = true;
  while (got < c.id.size) {
    const uint64_t want = std::min<uint64_t>(0x10000, c.id.size - got);
    const uint64_t n = Call(kZipRead, {stream, Addr(c.bytes.data() + got), want}).x0;
    if (n == 0 || n > want) break;
    got += n;
  }
  Call(kZipSeek, {stream, 0});
  t_filling = false;
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (got != c.id.size || Get<uint64_t>(stream + 0x18) != 0) {
    c.failed = true;
    c.bytes.clear();
    Log("[textpool-src] stream %#llx: copy FAILED (%llu of %u bytes, position after %llu); the game's reads stay\n",
        static_cast<unsigned long long>(stream), static_cast<unsigned long long>(got), c.id.size,
        static_cast<unsigned long long>(Get<uint64_t>(stream + 0x18)));
    return;
  }
  c.filled = true;
  ++g_stats.cached_files;
  g_stats.cached_bytes += got;
  g_stats.fill_ms += ms;
  Log("[textpool-src] stream %#llx: %u bytes inflated once in %.1f ms (%u compressed)\n",
      static_cast<unsigned long long>(stream), c.id.size, ms, c.id.csize);
}

void ZipReadHook(Hooked& h) {
  const uint64_t stream = h.X(0);
  if (t_filling) return h.Original();
  std::unique_lock<std::mutex> g(g_lock);
  auto it = g_copies.find(stream);
  if (it == g_copies.end()) {
    g.unlock();
    return h.Original();
  }
  Copy& c = it->second;
  // The identity again, read straight from the fields: this stream passed the full check (Readable) when it was
  // registered, and Readable is a VirtualQuery that is slow on the game's big heap (run tp-on, 2026-12-06: three per
  // read made served reads about 0.14 ms each, seven times the game's own inflate).
  const uint64_t entry = Ref<uint64_t>(stream + 0xb8);
  const bool same = Ref<uint64_t>(stream) == At(kZipVtable) && entry == c.id.entry &&
                    Ref<uint64_t>(stream + 0xb0) == c.id.archive && Ref<uint32_t>(entry + 0x10) == c.id.offset &&
                    Ref<uint16_t>(entry + 0x14) == c.id.method && Ref<uint32_t>(entry + 0x1c) == c.id.csize &&
                    Ref<uint32_t>(entry + 0x20) == c.id.size;
  if (!same || !Ref<uint8_t>(stream + 0x2c)) {
    ++g_stats.refused;
    g_copies.erase(it);  // not the stream it was, or closed: the game's read, and no copy from now on
    g.unlock();
    return h.Original();
  }
  if (c.failed) {
    g.unlock();
    return h.Original();
  }
  uint64_t pos = Ref<uint64_t>(stream + 0x18);
  if (!c.filled) {
    if (pos != 0) {  // copies start at a read from the start; until then the game reads
      g.unlock();
      return h.Original();
    }
    Fill(stream, c);
    if (!c.filled) {
      g.unlock();
      return h.Original();
    }
    pos = 0;
  }
  // What 0x13e4194 does, from the copy: up to "count" bytes from the position, the position moved on, the game's
  // running total of bytes read (global 0x1aff2b0) moved on; after a short read with nothing left, a 0 after the
  // bytes.
  const uint64_t dst = h.X(1), count = h.X(2);
  const uint64_t left = pos < c.bytes.size() ? c.bytes.size() - pos : 0;
  const uint64_t n = std::min<uint64_t>(count, left);
  if (n && !dst) {
    g.unlock();
    return h.Original();
  }
  if (CheckMode()) {
    // The game's own read (its inflate), then what it gave compared with the copy at the same position.
    g.unlock();
    h.Original();
    const uint64_t got = h.X(0), after = Ref<uint64_t>(stream + 0x18);
    const bool ok = got == n && after == pos + n &&
                    (n == 0 || std::memcmp(reinterpret_cast<const void*>(dst), c.bytes.data() + pos, n) == 0) &&
                    (!(n < count && left - n == 0) || Ref<uint8_t>(dst + n) == 0);
    g.lock();
    ++g_stats.checked;
    g_stats.checked_bytes += got;
    if (!ok && ++g_stats.different <= 20)
      Log("[textpool-src] DIFFERENT read of stream %#llx at %llu: the game read %llu (position after %llu), the copy "
          "has %llu\n",
          static_cast<unsigned long long>(stream), static_cast<unsigned long long>(pos),
          static_cast<unsigned long long>(got), static_cast<unsigned long long>(after),
          static_cast<unsigned long long>(n));
    return;
  }
  // The buffer is the caller's, as for the game's read (which writes it without a check either).
  if (n) std::memcpy(reinterpret_cast<void*>(dst), c.bytes.data() + pos, n);
  Ref<uint64_t>(stream + 0x18) = pos + n;
  Ref<uint64_t>(At(0x1aff2b0)) += n;
  if (n < count && left - n == 0) Ref<uint8_t>(dst + n) = 0;
  ++g_stats.served;
  g_stats.served_bytes += n;
  h.SetX(0, n);
}

// ---- the search: its sources' streams registered for copies ---------------------------------------------------------
std::string KeyText(uint64_t s) {  // the game's string: pointer at +0; the short form keeps its length at +8
  std::string key;
  if (s && Readable(s, 0x18)) {
    const uint64_t p = Ptr(s);
    const uint64_t e = p == s + 9 ? s + 9 + Get<uint8_t>(s + 8) : Ptr(s + 8);
    if (p && e >= p && e - p < 4096 && (e == p || Readable(p, e - p)))
      key.assign(reinterpret_cast<const char*>(p), e - p);
  }
  return key;
}

void SearchHook(Hooked& h) {
  const uint64_t pool = h.X(0);
  static const bool each = SettingIs("ARC_TEXT_SEARCH_LOG", '1');
  const std::string key = each ? KeyText(h.X(1)) : std::string();
  if (CacheOn() && pool && Readable(pool + 0x30, 0x10)) {
    const uint64_t b = Ptr(pool + 0x30), e = Ptr(pool + 0x38);
    std::lock_guard<std::mutex> g(g_lock);
    for (uint64_t at = b; b && at < e && e - b < 8 * 256; at += 8) {
      const uint64_t source = Ptr(at);
      if (!source || !Readable(source + 0x38, 8)) continue;
      const uint64_t stream = Ptr(source + 0x38);
      if (!g_copies.count(stream)) Register(stream);  // a known one is checked again at every read
    }
  }
  const auto t0 = std::chrono::steady_clock::now();
  h.Original();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::lock_guard<std::mutex> g(g_lock);
  ++g_stats.searches;
  g_stats.search_ms += ms;
  g_last_call_frame = FrameNumber();
  if (each)
    Log("[textpool-src] search %ld: \"%.60s\" %s in %.1f ms\n", g_stats.searches, key.c_str(),
        h.X(0) ? "found" : "not found", ms);
}

void Report() {
  Log("[textpool-src] %ld searches in %.0f ms; %ld files copied (%llu bytes, %.0f ms), %ld reads served from copies "
      "(%llu bytes), %ld refused\n",
      g_stats.searches, g_stats.search_ms, g_stats.cached_files,
      static_cast<unsigned long long>(g_stats.cached_bytes), g_stats.fill_ms, g_stats.served,
      static_cast<unsigned long long>(g_stats.served_bytes), g_stats.refused);
  if (CheckMode())
    Log("[textpool-src] check: %ld reads by the game compared with the copies (%llu bytes), %ld different\n",
        g_stats.checked, static_cast<unsigned long long>(g_stats.checked_bytes), g_stats.different);
}

// ---- the trace for comparing runs -----------------------------------------------------------------------------------
struct Trace {
  long lookups = 0, empty = 0;
  uint64_t hash = 1469598103934665603ull;  // FNV-1a over key, 0, text, 0 of every lookup in order
};
Trace g_trace;

void Mix(const char* s) {
  for (; *s; ++s) g_trace.hash = (g_trace.hash ^ static_cast<uint8_t>(*s)) * 1099511628211ull;
  g_trace.hash = (g_trace.hash ^ 0) * 1099511628211ull;
}

void LookupTraceHook(Hooked& h) {
  const uint64_t key = h.X(1);
  h.Original();
  const uint64_t text = h.X(0);
  std::lock_guard<std::mutex> g(g_lock);
  ++g_trace.lookups;
  Mix(key && Readable(key, 1) ? reinterpret_cast<const char*>(key) : "?");
  if (text && Readable(text, 1)) {
    Mix(reinterpret_cast<const char*>(text));
  } else {
    ++g_trace.empty;
    Mix("(none)");
  }
  g_last_call_frame = FrameNumber();
}

}  // namespace

// Totals once the searches have gone quiet for a second (the end of a load), so every run reports them.
void TextPoolFrame() {
  static const bool trace = SettingIs("ARC_TEXT_TRACE", '1');
  static long reported = -1;
  std::lock_guard<std::mutex> g(g_lock);
  const long seen = g_stats.searches + g_trace.lookups;
  if (seen != reported && FrameNumber() - g_last_call_frame > 60) {
    Report();
    if (trace)
      Log("[text-trace] %ld lookups (%ld without a text), hash %016llx\n", g_trace.lookups, g_trace.empty,
          static_cast<unsigned long long>(g_trace.hash));
    reported = seen;
  }
}

void InstallTextPool() {
  Log("[textpool-src] text pools: stream copies %s\n", CacheOn() ? "on" : "off");
  Hook(kSearch, SearchHook);
  if (CacheOn()) Hook(kZipRead, ZipReadHook);
  if (SettingIs("ARC_TEXT_TRACE", '1')) Hook(kLookup, LookupTraceHook);
}

}  // namespace mods::detail

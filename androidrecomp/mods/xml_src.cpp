// xml_src.cpp -- the XML attribute lookup from source (local, 2026-12-06, load step 4; docs\LOAD-ANALYSIS-2026-12-05.md).
//
// The game reads its XML with TinyXML-2. Load 1 (settings and the XML script programs, interpreter 0xe5fbdc) asks
// elements for attributes 11.7 million times; in the sampled load that lookup and what it calls were 29 percent of
// the frame. Most of that was not the work itself but its cost as lifted code: every attribute name visited is a
// call to StrPair::GetStr and a call out to the imported strncmp, and each of those calls goes through the
// recompiler's entry bookkeeping and, for strncmp, the import dispatcher (28 million strncmp calls in one frame).
//
// The game's routines (decompiles in _deps\decomp\xml1):
//
//   0xda31e0  XMLElement::Attribute(element, name, value): for each attribute (first at element +0x60, next at
//             attribute +0x38) take its name with GetStr(attribute +8); stop at the first that is the same pointer
//             as name or compares equal with strncmp(n, name, 0x7fffffff). None: 0. With value == 0 the answer is
//             GetStr(attribute +0x20); otherwise that, only when the value is the same pointer or equal, else 0.
//   0xd9fa8c  StrPair::GetStr(pair): flags at +0 (0x100 "still to finish", 1 entities, 2 newlines, 4 collapse
//             whitespace, 0x200 kept), start at +8, end at +0x10. When 0x100 is set it writes the end 0, decodes
//             in place, and keeps only flag 0x200. Either way the answer is the start.
//
// The rewrite walks the list in host code with the C library's strcmp (strncmp with that length is strcmp for
// equality). A name or value that still has 0x100 set is finished by the game's own GetStr, once, exactly where the
// game would have done it; after that it is a plain string. The answer and every write to the game's memory are the
// game's own.
//
// ARC_SRC_XML: unset or 1 from source; 0 off (no hook: the game's own code); check: both, the answers compared.

#include <atomic>
#include <cstdint>
#include <cstring>

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kAttribute = 0xda31e0;  // (element, name, value) -> the value text, or 0
constexpr uint64_t kGetStr = 0xd9fa8c;     // (pair) -> the text, finished on first use

struct Stats {
  std::atomic<long> calls{0}, finished{0}, checked{0}, different{0};
};
Stats g_xml;
std::atomic<long> g_xml_last_frame{0};

// The text of a StrPair, finished by the game's own GetStr if it has not been yet.
const char* Text(uint64_t pair) {
  if (Ref<uint32_t>(pair) & 0x100) {
    g_xml.finished.fetch_add(1, std::memory_order_relaxed);
    Call(kGetStr, {pair});
  }
  return reinterpret_cast<const char*>(Ref<uint64_t>(pair + 8));
}

bool Same(const char* a, const char* b) { return a == b || std::strcmp(a, b) == 0; }

// XMLElement::Attribute, as the game's 0xda31e0 does it.
uint64_t Attribute(uint64_t element, const char* name, const char* value) {
  for (uint64_t a = Ref<uint64_t>(element + 0x60); a; a = Ref<uint64_t>(a + 0x38)) {
    if (!Same(Text(a + 8), name)) continue;
    const char* v = Text(a + 0x20);
    if (value && !Same(v, value)) return 0;
    return Addr(v);
  }
  return 0;
}

bool CheckMode() {
  static const bool check = SettingIs("ARC_SRC_XML", 'c');
  return check;
}

void AttributeHook(Hooked& h) {
  g_xml.calls.fetch_add(1, std::memory_order_relaxed);
  const uint64_t element = h.X(0);
  const char* name = reinterpret_cast<const char*>(h.X(1));
  const char* value = reinterpret_cast<const char*>(h.X(2));
  const uint64_t mine = Attribute(element, name, value);
  if (CheckMode()) {
    h.Original();
    g_xml.checked.fetch_add(1, std::memory_order_relaxed);
    if (h.X(0) != mine) {
      const long n = g_xml.different.fetch_add(1, std::memory_order_relaxed);
      if (n < 20)
        Log("[xml-src] DIFFERENT: element %#llx name \"%.40s\": game %#llx, source %#llx\n",
            static_cast<unsigned long long>(element), name, static_cast<unsigned long long>(h.X(0)),
            static_cast<unsigned long long>(mine));
    }
  } else {
    h.SetX(0, mine);
  }
  g_xml_last_frame.store(FrameNumber(), std::memory_order_relaxed);
}

}  // namespace

// Totals once the lookups have gone quiet for a second (the end of a load), so every run reports them.
void XmlFrame() {
  static long reported = -1;
  const long calls = g_xml.calls.load();
  if (calls != reported && FrameNumber() - g_xml_last_frame.load() > 60) {
    Log("[xml-src] %ld attribute lookups from source; %ld names or values finished by the game's GetStr\n", calls,
        g_xml.finished.load());
    if (CheckMode())
      Log("[xml-src] check: %ld answers compared with the game's, %ld different\n", g_xml.checked.load(),
          g_xml.different.load());
    reported = calls;
  }
}

void InstallXml() {
  if (SettingOff("ARC_SRC_XML")) {
    Log("[xml-src] attribute lookup: the game's own (ARC_SRC_XML=0)\n");
    return;
  }
  Log("[xml-src] attribute lookup: from source%s\n", CheckMode() ? ", checked against the game's" : "");
  Hook(kAttribute, AttributeHook);
}

}  // namespace mods::detail

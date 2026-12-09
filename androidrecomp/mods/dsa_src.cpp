// dsa_src.cpp -- the big-number step of the signature check before the title, in native code (local, 2026-12-06,
// load step 7).
//
// Before the title the game checks a signed string: 0x7236b0 takes the SHA-1 of the string and calls the game's
// OpenSSL DSA_verify (0x158d9b8), whose work is BN_mod_exp2_mont (0x158ce18): rr = a1^p1 * a2^p2 mod m (g^u1 * y^u2
// mod p). As lifted ARM code that one call was about 0.65 s, 63 percent of the frame before the title (sampled run,
// testruns\load-sample-report-now.txt: the word loops 0x1573620 and 0x1574000 at the top).
//
// Here the same number is computed natively (Montgomery multiplication on 64-bit words) and written into rr with the
// game's own BN_bin2bn (0x156cb74). DSA_verify, the signature parsing and every check around it stay the game's.
// Anything unusual (a negative number, an even or zero modulus, a base not below the modulus) goes to the game's
// routine unchanged.
//
// BIGNUM (OpenSSL 1.1): words pointer +0, top (words used) int +8, dmax +0xc, neg int +0x10, flags +0x14.
// ARC_SRC_DSA: unset or 1 native; 0 off (the game's own); check: both, the results compared.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "game.h"
#include "mods_internal.h"

namespace mods::detail {

using namespace game;

namespace {

constexpr uint64_t kModExp2 = 0x158ce18;  // (rr, a1, p1, a2, p2, m, ctx, mont) -> 1 on success
constexpr uint64_t kBin2Bn = 0x156cb74;   // (bytes, length, bn) -> bn

using Words = std::vector<uint64_t>;  // little-endian 64-bit words
constexpr size_t kMaxWords = 64;      // moduli up to 4096 bits

// a * b + c + d, as (high, low).
inline uint64_t MulAdd(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t* high) {
#if defined(__SIZEOF_INT128__)
  const unsigned __int128 r = static_cast<unsigned __int128>(a) * b + c + d;
  *high = static_cast<uint64_t>(r >> 64);
  return static_cast<uint64_t>(r);
#else
  uint64_t hi;
  uint64_t lo = _umul128(a, b, &hi);
  lo += c;
  hi += lo < c;
  lo += d;
  hi += lo < d;
  *high = hi;
  return lo;
#endif
}

struct Num {
  bool ok = false;
  Words w;
};

Num Read(uint64_t bn) {
  Num n;
  if (!bn) return n;
  const uint64_t d = Ref<uint64_t>(bn);
  const int top = Ref<int32_t>(bn + 8);
  const int neg = Ref<int32_t>(bn + 0x10);
  if (top < 0 || top > 512 || neg || (top && !d)) return n;
  n.w.assign(top, 0);
  for (int i = 0; i < top; ++i) n.w[i] = Ref<uint64_t>(d + 8ull * i);
  while (!n.w.empty() && !n.w.back()) n.w.pop_back();
  n.ok = true;
  return n;
}

// a >= b, both n words.
bool AtLeast(const Words& a, const Words& b) {
  for (size_t i = a.size(); i-- > 0;)
    if (a[i] != b[i]) return a[i] > b[i];
  return true;
}

void SubInPlace(Words& a, const Words& b) {
  uint64_t borrow = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    const uint64_t x = a[i], y = b[i];
    const uint64_t d = x - y - borrow;
    borrow = (x < y) || (x - y < borrow) ? 1 : 0;
    a[i] = d;
  }
}

struct Mont {
  Words m;
  size_t n = 0;
  uint64_t inv = 0;  // -m^-1 mod 2^64

  explicit Mont(const Words& modulus) : m(modulus), n(modulus.size()) {
    uint64_t x = m[0];  // Newton: x = m0^-1 mod 2^64 (m0 is its own inverse mod 8; each step doubles the bits)
    for (int i = 0; i < 6; ++i) x *= 2 - m[0] * x;
    inv = ~x + 1;
  }

  // r = a * b * R^-1 mod m (CIOS), a and b below m; r may be a or b. n is at most kMaxWords.
  void Mul(const uint64_t* a, const uint64_t* b, uint64_t* r) const {
    uint64_t t[kMaxWords + 2] = {};
    for (size_t i = 0; i < n; ++i) {
      uint64_t c = 0;
      for (size_t j = 0; j < n; ++j) t[j] = MulAdd(a[j], b[i], t[j], c, &c);
      uint64_t s = t[n] + c;
      t[n + 1] += s < c;
      t[n] = s;
      const uint64_t q = t[0] * inv;
      MulAdd(q, m[0], t[0], 0, &c);
      for (size_t j = 1; j < n; ++j) t[j - 1] = MulAdd(q, m[j], t[j], c, &c);
      s = t[n] + c;
      const uint64_t carry = s < c;
      t[n - 1] = s;
      t[n] = t[n + 1] + carry;
      t[n + 1] = 0;
    }
    bool sub = t[n] != 0;
    if (!sub) {
      sub = true;  // t >= m?
      for (size_t i = n; i-- > 0;)
        if (t[i] != m[i]) {
          sub = t[i] > m[i];
          break;
        }
    }
    if (sub) {
      uint64_t borrow = 0;
      for (size_t i = 0; i < n; ++i) {
        const uint64_t x = t[i], y = m[i];
        t[i] = x - y - borrow;
        borrow = (x < y) || (x - y < borrow) ? 1 : 0;
      }
    }
    for (size_t i = 0; i < n; ++i) r[i] = t[i];
  }
  Words Mul(const Words& a, const Words& b) const {
    Words r(n, 0);
    Mul(a.data(), b.data(), r.data());
    return r;
  }

  // R^2 mod m, by doubling 1 (2 * 64 * n) times.
  Words R2() const {
    Words x(n, 0);
    x[0] = 1;
    if (n == 1 && m[0] == 1) return Words(1, 0);
    for (size_t k = 0; k < 2 * 64 * n; ++k) {
      const uint64_t top = x[n - 1] >> 63;
      for (size_t i = n; i-- > 1;) x[i] = (x[i] << 1) | (x[i - 1] >> 63);
      x[0] <<= 1;
      if (top || AtLeast(x, m)) SubInPlace(x, m);
    }
    return x;
  }
};

Words Pad(Words w, size_t n) {
  w.resize(n, 0);
  return w;
}

size_t Bits(const Words& e) {
  for (size_t i = e.size(); i-- > 0;)
    if (e[i])
      for (int b = 63; b >= 0; --b)
        if ((e[i] >> b) & 1) return i * 64 + b + 1;
  return 0;
}
bool Bit(const Words& e, size_t k) { return k / 64 < e.size() && ((e[k / 64] >> (k % 64)) & 1); }

// The modulus and its Montgomery constants, kept from the last call: the game checks many signatures with one key.
struct Setup {
  Words m;
  Mont* mt = nullptr;
  Words r2, one;
};
std::mutex g_setup_lock;
Setup g_setup;
std::atomic<long> g_setups{0};

// rr = a1^p1 * a2^p2 mod m as big-endian bytes; false when the inputs are outside what this handles. Both powers in
// one pass (Shamir): square once per bit, multiply by x1, x2 or x1*x2 as the two exponent bits say.
bool ModExp2(uint64_t a1b, uint64_t p1b, uint64_t a2b, uint64_t p2b, uint64_t mb, std::vector<uint8_t>* out) {
  const Num a1 = Read(a1b), p1 = Read(p1b), a2 = Read(a2b), p2 = Read(p2b), m = Read(mb);
  if (!a1.ok || !p1.ok || !a2.ok || !p2.ok || !m.ok || m.w.empty() || !(m.w[0] & 1)) return false;
  const size_t n = m.w.size();
  if (n > kMaxWords || a1.w.size() > n || a2.w.size() > n) return false;
  const Words x1 = Pad(a1.w, n), x2 = Pad(a2.w, n);
  if (AtLeast(x1, m.w) || AtLeast(x2, m.w)) return false;
  Mont* mt;
  Words r2, one;
  {
    std::lock_guard<std::mutex> g(g_setup_lock);
    if (!g_setup.mt || g_setup.m != m.w) {
      g_setup.m = m.w;
      g_setup.mt = new Mont(m.w);
      g_setup.r2 = g_setup.mt->R2();
      Words unit(n, 0);
      unit[0] = 1;
      g_setup.one = g_setup.mt->Mul(g_setup.r2, unit);  // R mod m
      g_setups.fetch_add(1);
    }
    mt = g_setup.mt;  // only replaced when the modulus changes; the game checks one signature at a time
    r2 = g_setup.r2;
    one = g_setup.one;
  }
  const Words y1 = mt->Mul(x1, r2), y2 = mt->Mul(x2, r2);
  const Words y12 = mt->Mul(y1, y2);
  Words acc = one;
  for (size_t k = std::max(Bits(p1.w), Bits(p2.w)); k-- > 0;) {
    mt->Mul(acc.data(), acc.data(), acc.data());
    const bool b1 = Bit(p1.w, k), b2 = Bit(p2.w, k);
    if (b1 || b2) mt->Mul(acc.data(), (b1 && b2 ? y12 : b1 ? y1 : y2).data(), acc.data());
  }
  Words unit(n, 0);
  unit[0] = 1;
  const Words r = mt->Mul(acc, unit);  // out of Montgomery form
  out->clear();
  for (size_t i = n; i-- > 0;)
    for (int b = 56; b >= 0; b -= 8) out->push_back(static_cast<uint8_t>(r[i] >> b));
  return true;
}

std::vector<uint8_t> BigEndian(uint64_t bn) {  // the game's result, for the check
  const Num v = Read(bn);
  std::vector<uint8_t> out;
  for (size_t i = v.w.size(); i-- > 0;)
    for (int b = 56; b >= 0; b -= 8) out.push_back(static_cast<uint8_t>(v.w[i] >> b));
  return out;
}

std::vector<uint8_t> Trim(std::vector<uint8_t> v) {
  size_t k = 0;
  while (k < v.size() && !v[k]) ++k;
  return std::vector<uint8_t>(v.begin() + k, v.end());
}

int Mode() {
  static const int mode = SettingOff("ARC_SRC_DSA") ? 0 : SettingIs("ARC_SRC_DSA", 'c') ? 2 : 1;
  return mode;
}

// Running totals, logged at the 1st, 100th and 1000th call and every 1000 after.
struct Totals {
  long calls = 0, checked = 0, different = 0, outside = 0;
  double native_ms = 0, game_ms = 0;
};
std::mutex g_totals_lock;
Totals g_totals;

void Report(const Totals& t) {
  Log("[dsa-src] %ld calls, native %.1f ms in all%s; %ld outside the native version; modulus set up %ld times\n",
      t.calls, t.native_ms, Mode() == 2 ? " (check)" : "", t.outside, g_setups.load());
  if (Mode() == 2)
    Log("[dsa-src] check: %ld compared, the game's %.1f ms in all, %ld different\n", t.checked, t.game_ms,
        t.different);
}

void ModExp2Hook(Hooked& h) {
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t rr = h.X(0);
  std::vector<uint8_t> mine;
  const bool done = ModExp2(h.X(1), h.X(2), h.X(3), h.X(4), h.X(5), &mine);
  const double native_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  bool same = true;
  double game_ms = 0;
  if (!done) {
    h.Original();
  } else if (Mode() == 2) {
    const auto t1 = std::chrono::steady_clock::now();
    h.Original();
    game_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    same = h.X(0) == 1 && Trim(BigEndian(rr)) == Trim(mine);
  } else {
    Call(kBin2Bn, {Addr(mine.data()), mine.size(), rr});
    h.SetX(0, 1);
  }
  std::lock_guard<std::mutex> g(g_totals_lock);
  Totals& t = g_totals;
  ++t.calls;
  if (!done) ++t.outside;
  else t.native_ms += native_ms;
  if (done && Mode() == 2) {
    ++t.checked;
    t.game_ms += game_ms;
    if (!same && ++t.different <= 20) Log("[dsa-src] check: call %ld DIFFERENT\n", t.calls);
  }
  if (t.calls == 1 || t.calls == 100 || t.calls % 1000 == 0) Report(t);
}

}  // namespace

void InstallDsa() {
  if (Mode() == 0) {
    Log("[dsa-src] signature check: the game's own (ARC_SRC_DSA=0)\n");
    return;
  }
  Hook(kModExp2, ModExp2Hook);
}

}  // namespace mods::detail

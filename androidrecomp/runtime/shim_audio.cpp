// OpenAL, answered with XAudio2 (local, 2026-11-30).
//
// The game imports thirty-three OpenAL functions. The OpenAL that ships in the APK is ARM code that talks to
// OpenSL ES, and it took the run down when it was lifted; the shim used to answer "no device", which is
// honest and silent. This is the device instead: the same thirty-three names, implemented on XAudio2, which
// every Windows 10/11 machine has. The game and the host share one address space, so buffer data and output
// pointers are used directly.
//
// Scope is what the game uses and no more: PCM buffers (8/16-bit, mono/stereo), sources with gain, pitch and
// looping, buffer queues for streamed music, play/pause/stop/rewind, the queries a streaming loop polls
// (state, processed, queued). Positional calls are accepted and ignored -- the game is 2D, and it only sets
// the listener and sources to the origin.
//
// Every function takes the guest register file (a context native), because several take or return floats,
// which the integer bridge the other shims use cannot carry. ARC_NO_AUDIO=1 leaves the old silent stubs in
// place; ARC_TRACE_AUDIO=1 logs the first calls of each kind.
#if defined(_WIN32)
#include <windows.h>
#include <xaudio2.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "arm64_context.h"
#include "shim.h"

namespace arc {
namespace {

#if defined(_WIN32)
constexpr int kAlBuffer = 0x1009;
constexpr int kAlLooping = 0x1007;
constexpr int kAlGain = 0x100A;
constexpr int kAlPitch = 0x1003;
constexpr int kAlPosition = 0x1004;
constexpr int kAlDirection = 0x1005;
constexpr int kAlVelocity = 0x1006;
constexpr int kAlSourceState = 0x1010;
constexpr int kAlInitial = 0x1011;
constexpr int kAlPlaying = 0x1012;
constexpr int kAlPaused = 0x1013;
constexpr int kAlStopped = 0x1014;
constexpr int kAlBuffersQueued = 0x1015;
constexpr int kAlBuffersProcessed = 0x1016;
constexpr int kAlSecOffset = 0x1024;
constexpr int kAlSampleOffset = 0x1025;
constexpr int kAlSourceType = 0x1027;
constexpr int kAlStatic = 0x1028;
constexpr int kAlStreaming = 0x1029;
constexpr int kAlUndetermined = 0x1030;

using Data = std::shared_ptr<std::vector<uint8_t>>;

struct Buffer {
  int channels = 1;
  int bits = 16;
  int freq = 22050;
  Data data;
};

struct Queued {
  unsigned id = 0;
  Data data;  // held so XAudio2 can keep reading after the game deletes or refills the buffer
  int channels = 1, bits = 16, freq = 22050;
};

struct Source {
  IXAudio2SourceVoice* voice = nullptr;
  int v_channels = 0, v_bits = 0, v_freq = 0;
  float gain = 1.0f;
  float pitch = 1.0f;
  bool looping = false;
  bool is_static = false;
  unsigned static_buffer = 0;
  std::deque<Queued> queue;
  size_t submitted = 0;  // entries from the front of queue handed to the voice since the last flush
  int state = kAlInitial;
  // Every other attribute the game sets, kept so it reads back what it wrote (local, 2026-11-30). The game's
  // own sound code depends on it: its gain setter (0x13ed310) applies a volume only if AL_SOURCE_RELATIVE reads
  // back 1, and its positional path (0x13ed4bc) computes (d^2 - ref^2) / (max^2 - ref^2) from the reference and
  // max distances it set earlier. Answering 0 for those made every category volume a no-op and the music's gain
  // 0/0 = NaN -- silence. Unset values answer OpenAL's own defaults (see FloatDefault / IntDefault).
  std::map<int, float> f;
  std::map<int, int> i;
  float v3[3][3] = {};  // AL_POSITION, AL_VELOCITY, AL_DIRECTION
};

constexpr int kAlSourceRelative = 0x202;
constexpr int kAlRefDistance = 0x1020;
constexpr int kAlRolloff = 0x1021;
constexpr int kAlMaxDistance = 0x1023;
constexpr int kAlMinGain = 0x100d;
constexpr int kAlMaxGain = 0x100e;
constexpr int kAlConeInner = 0x1001;
constexpr int kAlConeOuter = 0x1002;
constexpr int kAlConeOuterGain = 0x1022;

float FloatDefault(int param) {
  switch (param) {
    case kAlRefDistance: return 1.0f;
    case kAlRolloff: return 1.0f;
    case kAlMaxDistance: return 3.402823466e38f;  // FLT_MAX
    case kAlMaxGain: return 1.0f;
    case kAlConeInner: return 360.0f;
    case kAlConeOuter: return 360.0f;
    case kAlConeOuterGain: return 0.0f;
    default: return 0.0f;  // AL_MIN_GAIN and the rest
  }
}

int Vec3Index(int param) {
  return param == 0x1004 ? 0 : param == 0x1006 ? 1 : param == 0x1005 ? 2 : -1;
}

std::mutex g_mu;
IXAudio2* g_xa = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
bool g_tried = false;
std::map<unsigned, Buffer> g_buffers;
std::map<unsigned, Source> g_sources;
std::atomic<unsigned> g_next{1};
float g_listener_gain = 1.0f;
bool g_muted = false;  // set by ShimAudioMute; the game's own listener gain changes no longer reach the output
int g_device_token = 0, g_context_token = 0;
bool g_context_current = false;

bool Tracing() {
  static const bool on = getenv("ARC_TRACE_AUDIO") != nullptr;
  return on;
}
void Trace(const char* what, unsigned a, long long b) {
  if (!Tracing()) return;
  static std::map<std::string, int> seen;
  int& n = seen[what];
  if (n++ < 12) fprintf(stderr, "[audio] %s %u %lld\n", what, a, b);
}

bool Start() {
  if (g_xa) return true;
  if (g_tried) return false;
  g_tried = true;
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // RPC_E_CHANGED_MODE is fine: COM is up either way
  if (FAILED(XAudio2Create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
    fprintf(stderr, "[audio] XAudio2Create failed; no sound\n");
    g_xa = nullptr;
    return false;
  }
  if (FAILED(g_xa->CreateMasteringVoice(&g_master))) {
    fprintf(stderr, "[audio] no output device; no sound\n");
    g_xa->Release();
    g_xa = nullptr;
    return false;
  }
  fprintf(stderr, "[audio] XAudio2 started\n");
  // ARC_AUDIO_SILENT=1 (local, 2026-11-30): the whole audio path runs -- voices, streaming, XAudio2's thread --
  // but the output volume is 0. Test runs use it, so they are silent without leaving audio out of what is tested
  // (ARC_NO_AUDIO removes the path entirely).
  {
    const char* s = getenv("ARC_AUDIO_SILENT");
    if (s && *s && *s != '0') {
      g_muted = true;
      g_master->SetVolume(0.0f);
      fprintf(stderr, "[audio] silent: output volume 0 (ARC_AUDIO_SILENT)\n");
    }
  }
  // At process exit the static tables below (sources, buffers and the sample data they share) are destroyed,
  // while XAudio2's worker thread may still be reading that data for a playing voice: an access violation
  // after the last frame (seen 2026-11-30, exit 0xC0000005). Stop the engine first. atexit handlers registered
  // here run before the destructors of statics constructed earlier, which these are.
  atexit([] {
    if (g_xa) g_xa->StopEngine();
  });
  return true;
}

void ApplyVolume(Source& s) {
  if (s.voice) s.voice->SetVolume(s.gain);
}
void ApplyPitch(Source& s) {
  if (s.voice) s.voice->SetFrequencyRatio(s.pitch < 0.25f ? 0.25f : s.pitch > 4.0f ? 4.0f : s.pitch);
}

bool EnsureVoice(Source& s, int channels, int bits, int freq) {
  if (!g_xa) return false;
  if (s.voice && s.v_channels == channels && s.v_bits == bits && s.v_freq == freq) return true;
  if (s.voice) {
    s.voice->DestroyVoice();
    s.voice = nullptr;
  }
  WAVEFORMATEX wf{};
  wf.wFormatTag = WAVE_FORMAT_PCM;
  wf.nChannels = static_cast<WORD>(channels);
  wf.nSamplesPerSec = static_cast<DWORD>(freq);
  wf.wBitsPerSample = static_cast<WORD>(bits);
  wf.nBlockAlign = static_cast<WORD>(channels * bits / 8);
  wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
  const HRESULT made = g_xa->CreateSourceVoice(&s.voice, &wf, 0, 4.0f);
  if (Tracing()) {
    static int left = 40;
    if (left-- > 0)
      fprintf(stderr, "[audio] voice %d ch %d bit %d Hz -> %#lx\n", channels, bits, freq,
              static_cast<unsigned long>(made));
  }
  if (FAILED(made)) {
    s.voice = nullptr;
    return false;
  }
  s.v_channels = channels;
  s.v_bits = bits;
  s.v_freq = freq;
  ApplyVolume(s);
  ApplyPitch(s);
  return true;
}

void SubmitOne(Source& s, const Queued& q) {
  static const uint8_t kSilence[4] = {};
  XAUDIO2_BUFFER b{};
  if (q.data && !q.data->empty()) {
    b.AudioBytes = static_cast<UINT32>(q.data->size());
    b.pAudioData = q.data->data();
  } else {
    b.AudioBytes = static_cast<UINT32>(q.channels * q.bits / 8);
    b.pAudioData = kSilence;
  }
  if (s.is_static && s.looping) b.LoopCount = XAUDIO2_LOOP_INFINITE;
  s.voice->SubmitSourceBuffer(&b);
}

UINT32 VoiceQueued(Source& s) {
  if (!s.voice) return 0;
  XAUDIO2_VOICE_STATE st{};
  s.voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
  return st.BuffersQueued;
}

size_t Processed(Source& s) {
  if (s.state == kAlStopped) return s.queue.size();
  const UINT32 left = VoiceQueued(s);
  return s.submitted > left ? s.submitted - left : 0;
}

// A playing source whose voice has run dry is stopped, as OpenAL reports it.
void Refresh(Source& s) {
  if (s.state == kAlPlaying && s.voice && !(s.is_static && s.looping) && VoiceQueued(s) == 0)
    s.state = kAlStopped;
}

void Flush(Source& s) {
  if (s.voice) {
    s.voice->Stop();
    s.voice->FlushSourceBuffers();
  }
  s.submitted = 0;
}

void Play(Source& s) {
  if (s.state == kAlPaused && s.voice) {
    s.voice->Start();
    s.state = kAlPlaying;
    return;
  }
  Flush(s);
  if (s.queue.empty()) {
    s.state = kAlStopped;
    return;
  }
  const Queued& first = s.queue.front();
  if (!EnsureVoice(s, first.channels, first.bits, first.freq)) {
    s.state = kAlStopped;
    return;
  }
  for (const Queued& q : s.queue) {
    if (q.channels != s.v_channels || q.bits != s.v_bits || q.freq != s.v_freq) break;
    SubmitOne(s, q);
    ++s.submitted;
  }
  s.voice->Start();
  s.state = kAlPlaying;
}

Queued MakeQueued(unsigned id) {
  Queued q;
  q.id = id;
  auto it = g_buffers.find(id);
  if (it != g_buffers.end()) {
    q.data = it->second.data;
    q.channels = it->second.channels;
    q.bits = it->second.bits;
    q.freq = it->second.freq;
  }
  return q;
}

template <typename T>
T* Ptr(Arm64Ctx* c, int n) {
  return reinterpret_cast<T*>(static_cast<uintptr_t>(c->x[n]));
}
float F(Arm64Ctx* c, int n) { return ARC_S_R(c, n); }
void Ret(Arm64Ctx* c, uint64_t v) { c->x[0] = v; }

// --- ALC -------------------------------------------------------------------------------------------------
void AlcOpenDevice(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  Ret(c, Start() ? reinterpret_cast<uint64_t>(&g_device_token) : 0);
}
void AlcCloseDevice(Arm64Ctx* c) { Ret(c, 1); }
void AlcCreateContext(Arm64Ctx* c) { Ret(c, c->x[0] ? reinterpret_cast<uint64_t>(&g_context_token) : 0); }
void AlcMakeContextCurrent(Arm64Ctx* c) {
  g_context_current = c->x[0] != 0;
  Ret(c, 1);
}
void AlcGetCurrentContext(Arm64Ctx* c) {
  Ret(c, g_context_current ? reinterpret_cast<uint64_t>(&g_context_token) : 0);
}
void AlcGetContextsDevice(Arm64Ctx* c) { Ret(c, reinterpret_cast<uint64_t>(&g_device_token)); }
void AlcDestroyContext(Arm64Ctx*) {}
void AlcProcessContext(Arm64Ctx*) {}
void AlcSuspendContext(Arm64Ctx*) {}
void AlcGetError(Arm64Ctx* c) { Ret(c, 0); }
void AlcGetString(Arm64Ctx* c) { Ret(c, reinterpret_cast<uint64_t>("")); }
void AlGetError(Arm64Ctx* c) { Ret(c, 0); }
void AlGetString(Arm64Ctx* c) { Ret(c, reinterpret_cast<uint64_t>("")); }
void AlDistanceModel(Arm64Ctx*) {}

// --- buffers ---------------------------------------------------------------------------------------------
void AlGenBuffers(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int n = static_cast<int>(c->x[0]);
  unsigned* out = Ptr<unsigned>(c, 1);
  for (int i = 0; out && i < n; ++i) {
    out[i] = g_next++;
    g_buffers[out[i]];
  }
}
void AlDeleteBuffers(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int n = static_cast<int>(c->x[0]);
  const unsigned* ids = Ptr<const unsigned>(c, 1);
  for (int i = 0; ids && i < n; ++i) g_buffers.erase(ids[i]);
}
void AlBufferData(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const unsigned id = static_cast<unsigned>(c->x[0]);
  const int format = static_cast<int>(c->x[1]);
  const uint8_t* data = Ptr<const uint8_t>(c, 2);
  const int size = static_cast<int>(c->x[3]);
  const int freq = static_cast<int>(c->x[4]);
  Buffer& b = g_buffers[id];
  b.channels = (format == 0x1102 || format == 0x1103) ? 2 : 1;
  b.bits = (format == 0x1100 || format == 0x1102) ? 8 : 16;
  b.freq = freq > 0 ? freq : 22050;
  b.data = std::make_shared<std::vector<uint8_t>>();
  if (data && size > 0) b.data->assign(data, data + size);
  if (Tracing()) {
    // Loudest sample, so all-silent data (a decoder that produced zeros) shows up in the trace.
    int peak = 0;
    if (b.bits == 16)
      for (int k = 0; k + 1 < size; k += 2) {
        const int s = static_cast<int16_t>(data[k] | (data[k + 1] << 8));
        peak = std::max(peak, s < 0 ? -s : s);
      }
    else
      for (int k = 0; k < size; ++k) peak = std::max(peak, std::abs(static_cast<int>(data[k]) - 128));
    static int left = 40;
    if (left-- > 0)
      fprintf(stderr, "[audio] alBufferData id %u format %#x %d Hz %d bytes peak %d\n", id, format, freq, size, peak);
  }
}

// --- sources ---------------------------------------------------------------------------------------------
void AlGenSources(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int n = static_cast<int>(c->x[0]);
  unsigned* out = Ptr<unsigned>(c, 1);
  for (int i = 0; out && i < n; ++i) {
    out[i] = g_next++;
    g_sources[out[i]];
  }
  Trace("alGenSources", n, 0);
}
void AlDeleteSources(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int n = static_cast<int>(c->x[0]);
  const unsigned* ids = Ptr<const unsigned>(c, 1);
  for (int i = 0; ids && i < n; ++i) {
    auto it = g_sources.find(ids[i]);
    if (it == g_sources.end()) continue;
    if (it->second.voice) it->second.voice->DestroyVoice();
    g_sources.erase(it);
  }
}
void AlSourcef(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  const int param = static_cast<int>(c->x[1]);
  const float v = F(c, 0);
  if (Tracing()) {
    static int left = 40;
    if (left-- > 0) fprintf(stderr, "[audio] alSourcef source %u param %#x value %g\n", it->first, param, v);
  }
  // Every change of a source's gain, uncapped (only changes, so it stays short): finds where a NaN first appears.
  if (param == kAlGain && Tracing() && !(v == it->second.gain)) {
    static int changes = 400;
    if (changes-- > 0)
      fprintf(stderr, "[audio] gain change source %u: %g -> %g\n", it->first, it->second.gain, v);
  }
  if (param == kAlGain) {
    // A NaN or negative gain is not a volume: OpenAL rejects it (AL_INVALID_VALUE) and keeps the old one.
    if (!(v >= 0.0f)) return;
    it->second.gain = v;
    ApplyVolume(it->second);
  } else if (param == kAlPitch) {
    it->second.pitch = v;
    ApplyPitch(it->second);
  } else {
    it->second.f[param] = v;
  }
}
void AlSource3f(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  const int k = Vec3Index(static_cast<int>(c->x[1]));
  if (k < 0) return;
  it->second.v3[k][0] = F(c, 0);
  it->second.v3[k][1] = ARC_S_R(c, 1);
  it->second.v3[k][2] = ARC_S_R(c, 2);
}
void AlSourcei(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Source& s = it->second;
  const int param = static_cast<int>(c->x[1]);
  const int v = static_cast<int>(c->x[2]);
  if (param == kAlLooping) {
    s.looping = v != 0;
  } else if (param == kAlBuffer) {
    Flush(s);
    s.queue.clear();
    s.state = kAlInitial;
    s.static_buffer = static_cast<unsigned>(v);
    s.is_static = v != 0;
    if (v) s.queue.push_back(MakeQueued(static_cast<unsigned>(v)));
  } else {
    s.i[param] = v;  // AL_SOURCE_RELATIVE and the rest: read back by alGetSourcei
  }
}
void AlGetSourcef(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  float* out = Ptr<float>(c, 2);
  if (!out) return;
  *out = 0.0f;
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  const int param = static_cast<int>(c->x[1]);
  Source& s = it->second;
  if (param == kAlGain) *out = s.gain;
  else if (param == kAlPitch) *out = s.pitch;
  else if ((param == kAlSecOffset || param == kAlSampleOffset) && s.voice && s.v_freq) {
    XAUDIO2_VOICE_STATE st{};
    s.voice->GetState(&st);
    *out = param == kAlSecOffset ? static_cast<float>(st.SamplesPlayed) / s.v_freq
                                 : static_cast<float>(st.SamplesPlayed);
  } else {
    auto f = s.f.find(param);
    *out = f != s.f.end() ? f->second : FloatDefault(param);
  }
}
void AlGetSourcefv(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  float* out = Ptr<float>(c, 2);
  if (!out) return;
  const int param = static_cast<int>(c->x[1]);
  const int k = Vec3Index(param);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (k >= 0) {
    for (int n = 0; n < 3; ++n) out[n] = it != g_sources.end() ? it->second.v3[k][n] : 0.0f;
    return;
  }
  // A single-value attribute asked for through the vector form.
  if (it == g_sources.end()) { out[0] = FloatDefault(param); return; }
  auto f = it->second.f.find(param);
  out[0] = param == kAlGain ? it->second.gain
         : param == kAlPitch ? it->second.pitch
         : f != it->second.f.end() ? f->second : FloatDefault(param);
}
void AlGetSourcei(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  int* out = Ptr<int>(c, 2);
  if (!out) return;
  const int param = static_cast<int>(c->x[1]);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) {
    *out = param == kAlSourceState ? kAlStopped : 0;
    return;
  }
  Source& s = it->second;
  Refresh(s);
  switch (param) {
    case kAlSourceState: *out = s.state; break;
    case kAlBuffersProcessed: *out = static_cast<int>(Processed(s)); break;
    case kAlBuffersQueued: *out = static_cast<int>(s.queue.size()); break;
    case kAlBuffer: *out = static_cast<int>(s.static_buffer); break;
    case kAlLooping: *out = s.looping ? 1 : 0; break;
    case kAlSourceType:
      *out = s.queue.empty() ? kAlUndetermined : s.is_static ? kAlStatic : kAlStreaming;
      break;
    default: {
      auto v = s.i.find(param);
      *out = v != s.i.end() ? v->second : 0;  // AL_SOURCE_RELATIVE defaults to AL_FALSE
    }
  }
}
void AlSourcePlay(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Play(it->second);
  Trace("alSourcePlay", it->first, static_cast<long long>(it->second.queue.size()));
}
void AlSourcePause(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Refresh(it->second);
  if (it->second.state == kAlPlaying) {
    if (it->second.voice) it->second.voice->Stop();
    it->second.state = kAlPaused;
  }
}
void AlSourceStop(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Flush(it->second);
  it->second.state = kAlStopped;
}
void AlSourceRewind(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Flush(it->second);
  it->second.state = kAlInitial;
}
void AlSourceQueueBuffers(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Source& s = it->second;
  const int n = static_cast<int>(c->x[1]);
  const unsigned* ids = Ptr<const unsigned>(c, 2);
  if (s.is_static) {
    s.queue.clear();
    s.is_static = false;
    s.static_buffer = 0;
  }
  for (int i = 0; ids && i < n; ++i) {
    s.queue.push_back(MakeQueued(ids[i]));
    Refresh(s);
    if (s.state == kAlPlaying && s.voice && s.queue.back().channels == s.v_channels &&
        s.queue.back().bits == s.v_bits && s.queue.back().freq == s.v_freq) {
      SubmitOne(s, s.queue.back());
      ++s.submitted;
    }
  }
  Trace("alSourceQueueBuffers", it->first, n);
}
void AlSourceUnqueueBuffers(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  auto it = g_sources.find(static_cast<unsigned>(c->x[0]));
  if (it == g_sources.end()) return;
  Source& s = it->second;
  Refresh(s);
  const int n = static_cast<int>(c->x[1]);
  unsigned* out = Ptr<unsigned>(c, 2);
  size_t can = Processed(s);
  const bool stopped = s.state == kAlStopped;
  for (int i = 0; i < n && !s.queue.empty() && can > 0; ++i, --can) {
    if (out) out[i] = s.queue.front().id;
    s.queue.pop_front();
    if (!stopped && s.submitted > 0) --s.submitted;
  }
  if (stopped) s.submitted = 0;
}

// --- listener --------------------------------------------------------------------------------------------
void AlListenerf(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  if (static_cast<int>(c->x[0]) == kAlGain) {
    g_listener_gain = F(c, 0);
    if (g_master && !g_muted) g_master->SetVolume(g_listener_gain);
  }
  if (Tracing()) {
    static int left = 40;
    if (left-- > 0)
      fprintf(stderr, "[audio] alListenerf param %#x value %g\n", static_cast<int>(c->x[0]), F(c, 0));
  }
}
// Listener position / velocity, stored so they read back (the game's positional gain uses the distance).
float g_listener_v3[3][3] = {};
void AlListener3f(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int k = Vec3Index(static_cast<int>(c->x[0]));
  if (k < 0) return;
  g_listener_v3[k][0] = F(c, 0);
  g_listener_v3[k][1] = ARC_S_R(c, 1);
  g_listener_v3[k][2] = ARC_S_R(c, 2);
}
void AlListenerfv(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int k = Vec3Index(static_cast<int>(c->x[0]));
  const float* in = Ptr<const float>(c, 1);
  if (k < 0 || !in) return;
  for (int n = 0; n < 3; ++n) g_listener_v3[k][n] = in[n];
}
void AlGetListener3f(Arm64Ctx* c) {
  std::lock_guard<std::mutex> held(g_mu);
  const int k = Vec3Index(static_cast<int>(c->x[0]));
  for (int n = 0; n < 3; ++n)
    if (float* p = Ptr<float>(c, n + 1)) *p = k >= 0 ? g_listener_v3[k][n] : 0.0f;
}

struct Entry {
  const char* name;
  ArcCtxFn fn;
};
const Entry kTable[] = {
    {"alcOpenDevice", &AlcOpenDevice},
    {"alcCloseDevice", &AlcCloseDevice},
    {"alcCreateContext", &AlcCreateContext},
    {"alcMakeContextCurrent", &AlcMakeContextCurrent},
    {"alcGetCurrentContext", &AlcGetCurrentContext},
    {"alcGetContextsDevice", &AlcGetContextsDevice},
    {"alcDestroyContext", &AlcDestroyContext},
    {"alcProcessContext", &AlcProcessContext},
    {"alcSuspendContext", &AlcSuspendContext},
    {"alcGetError", &AlcGetError},
    {"alcGetString", &AlcGetString},
    {"alGetError", &AlGetError},
    {"alGetString", &AlGetString},
    {"alDistanceModel", &AlDistanceModel},
    {"alGenBuffers", &AlGenBuffers},
    {"alDeleteBuffers", &AlDeleteBuffers},
    {"alBufferData", &AlBufferData},
    {"alGenSources", &AlGenSources},
    {"alDeleteSources", &AlDeleteSources},
    {"alSourcef", &AlSourcef},
    {"alSource3f", &AlSource3f},
    {"alSourcei", &AlSourcei},
    {"alGetSourcef", &AlGetSourcef},
    {"alGetSourcefv", &AlGetSourcefv},
    {"alGetSourcei", &AlGetSourcei},
    {"alSourcePlay", &AlSourcePlay},
    {"alSourcePause", &AlSourcePause},
    {"alSourceStop", &AlSourceStop},
    {"alSourceRewind", &AlSourceRewind},
    {"alSourceQueueBuffers", &AlSourceQueueBuffers},
    {"alSourceUnqueueBuffers", &AlSourceUnqueueBuffers},
    {"alListenerf", &AlListenerf},
    {"alListener3f", &AlListener3f},
    {"alListenerfv", &AlListenerfv},
    {"alGetListener3f", &AlGetListener3f},
};
#endif

}  // namespace

// One line per source that has a voice (local, 2026-11-30), for the 10-second telemetry: the gain the game set,
// its state, buffers queued, and the voice's actual volume -- so "is the music audible" is read, not inferred.
void ShimAudioReport(FILE* out) {
#if defined(_WIN32)
  std::lock_guard<std::mutex> held(g_mu);
  float master = -1.0f;
  if (g_master) g_master->GetVolume(&master);
  fprintf(out, "[audio] master %g (muted %d), %zu sources\n", master, g_muted ? 1 : 0, g_sources.size());
  for (auto& kv : g_sources) {
    Source& s = kv.second;
    if (!s.voice) continue;
    Refresh(s);
    float vol = -1.0f;
    s.voice->GetVolume(&vol);
    fprintf(out, "[audio]   source %u gain %g voice %g state %#x queued %zu\n", kv.first, s.gain, vol, s.state,
            s.queue.size());
  }
#else
  (void)out;
#endif
}

// Silence everything (local, 2026-11-30): the window is hidden on close while the game runs on for its last
// server save, and that should be inaudible as well as invisible.
void ShimAudioMute() {
#if defined(_WIN32)
  std::lock_guard<std::mutex> held(g_mu);
  g_muted = true;
  if (g_master) g_master->SetVolume(0.0f);
#endif
}

uint64_t ShimResolveAudio(const char* name) {
#if defined(_WIN32)
  {
    const char* off = getenv("ARC_NO_AUDIO");  // 1 = silent (test runs set it); 0 or unset = sound
    if (off && *off && *off != '0') return 0;
  }
  if (name[0] != 'a' || name[1] != 'l') return 0;
  for (const Entry& e : kTable) {
    if (strcmp(e.name, name) != 0) continue;
    const uint64_t at = reinterpret_cast<uint64_t>(e.fn);
    arc_register_ctx_native(at, e.name, e.fn);
    return at;
  }
#else
  (void)name;
#endif
  return 0;
}

}  // namespace arc

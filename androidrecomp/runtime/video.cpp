// Cutscene video playback (local, 2026-12-02). See video.h.
#include "video.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <xaudio2.h>
#endif

namespace arc {

#if defined(_WIN32)
namespace {

template <class T>
void Drop(T*& p) {
  if (p) {
    p->Release();
    p = nullptr;
  }
}

std::wstring Wide(const std::string& s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring w(n > 0 ? n : 1, L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  if (!w.empty() && w.back() == L'\0') w.pop_back();
  return w;
}

bool StartMediaFoundation() {
  static bool started = false;
  if (started) return true;
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // S_FALSE / RPC_E_CHANGED_MODE are fine: MF only needs COM up
  if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
  started = true;
  return true;
}

}  // namespace

struct VideoPlayer::Impl {
  IMFSourceReader* video = nullptr;
  IXAudio2* xa = nullptr;
  IXAudio2MasteringVoice* master = nullptr;
  IXAudio2SourceVoice* voice = nullptr;
  std::vector<uint8_t> pcm;  // the whole sound track, 16-bit PCM; held while the voice plays it
  uint32_t rate = 0, channels = 0;
  bool video_ended = false;
  IMFSample* next = nullptr;  // the decoded frame read ahead, shown once the clock reaches next_ts
  LONGLONG next_ts = 0;       // 100 ns units
  bool started = false;
  std::chrono::steady_clock::time_point t0;
  // The clock once the sound no longer moves it (position()): it goes on from clock_at with the time since clock_t.
  bool free_running = false;
  double clock_at = 0;
  std::chrono::steady_clock::time_point clock_t;
  // Where the picture is inside the decoded frame (the decoder may pad 720 to 736 rows).
  int ox = 0, oy = 0, fw = 0, fh = 0;
  LONG stride = 0;

  ~Impl() { Close(); }
  void Close() {
    if (voice) {
      voice->Stop(0);
      voice->FlushSourceBuffers();
      voice->DestroyVoice();
      voice = nullptr;
    }
    if (master) {
      master->DestroyVoice();
      master = nullptr;
    }
    Drop(xa);
    Drop(next);
    Drop(video);
  }
};

VideoPlayer::VideoPlayer() : impl_(new Impl) {}
VideoPlayer::~VideoPlayer() { Stop(); }

bool VideoPlayer::Open(const std::string& path, std::string* err) {
  Stop();
  impl_.reset(new Impl);
  Impl& m = *impl_;
  auto fail = [&](const char* what, HRESULT hr) {
    if (err) {
      char buf[160];
      snprintf(buf, sizeof buf, "%s (0x%08lx)", what, static_cast<unsigned long>(hr));
      *err = buf;
    }
    m.Close();
    return false;
  };
  if (!StartMediaFoundation()) return fail("Media Foundation did not start", E_FAIL);
  const std::wstring wpath = Wide(path);

  // The picture: decoded and converted to 32-bit RGB by the source reader's own video processor.
  IMFAttributes* attrs = nullptr;
  HRESULT hr = MFCreateAttributes(&attrs, 1);
  if (SUCCEEDED(hr)) hr = attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromURL(wpath.c_str(), attrs, &m.video);
  Drop(attrs);
  if (FAILED(hr)) return fail("cannot open the file", hr);
  m.video->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  hr = m.video->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
  if (FAILED(hr)) return fail("no video stream", hr);
  IMFMediaType* want = nullptr;
  hr = MFCreateMediaType(&want);
  if (SUCCEEDED(hr)) hr = want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  if (SUCCEEDED(hr)) hr = want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (SUCCEEDED(hr))
    hr = m.video->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, want);
  Drop(want);
  if (FAILED(hr)) return fail("no RGB32 output for the video", hr);
  IMFMediaType* cur = nullptr;
  hr = m.video->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur);
  if (FAILED(hr)) return fail("no video media type", hr);
  UINT32 w = 0, h = 0;
  MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
  m.stride = static_cast<LONG>(MFGetAttributeUINT32(cur, MF_MT_DEFAULT_STRIDE, w * 4));
  MFVideoArea area{};
  UINT32 got = 0;
  if (SUCCEEDED(cur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof area, &got)) &&
      got == sizeof area && area.Area.cx > 0 && area.Area.cy > 0) {
    m.ox = area.OffsetX.value;
    m.oy = area.OffsetY.value;
    m.fw = area.Area.cx;
    m.fh = area.Area.cy;
  } else {
    m.fw = static_cast<int>(w);
    m.fh = static_cast<int>(h);
  }
  Drop(cur);
  if (m.fw <= 0 || m.fh <= 0 || m.ox + m.fw > static_cast<int>(w) || m.oy + m.fh > static_cast<int>(h))
    return fail("bad video frame size", E_FAIL);
  width_ = m.fw;
  height_ = m.fh;
  frame_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
  PROPVARIANT var;
  PropVariantInit(&var);
  if (SUCCEEDED(m.video->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION,
                                                  &var)))
    duration_ = static_cast<double>(var.uhVal.QuadPart) / 1e7;
  PropVariantClear(&var);

  // The sound: decoded in full up front (70 s of mono 48 kHz is under 7 MB) on a second reader, played by an
  // XAudio2 voice of its own. A file without sound plays to the wall clock.
  IMFSourceReader* audio = nullptr;
  if (SUCCEEDED(MFCreateSourceReaderFromURL(wpath.c_str(), nullptr, &audio))) {
    audio->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    IMFMediaType* pcm_type = nullptr;
    bool ok = SUCCEEDED(audio->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE)) &&
              SUCCEEDED(MFCreateMediaType(&pcm_type)) &&
              SUCCEEDED(pcm_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
              SUCCEEDED(pcm_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) &&
              SUCCEEDED(pcm_type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) &&
              SUCCEEDED(audio->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr,
                                                   pcm_type));
    Drop(pcm_type);
    IMFMediaType* acur = nullptr;
    if (ok && SUCCEEDED(audio->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &acur))) {
      m.rate = MFGetAttributeUINT32(acur, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
      m.channels = MFGetAttributeUINT32(acur, MF_MT_AUDIO_NUM_CHANNELS, 0);
      Drop(acur);
    }
    while (ok && m.rate && m.channels) {
      DWORD flags = 0;
      IMFSample* s = nullptr;
      if (FAILED(audio->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags,
                                   nullptr, &s)))
        break;
      if (s) {
        IMFMediaBuffer* b = nullptr;
        if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
          BYTE* p = nullptr;
          DWORD len = 0;
          if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
            m.pcm.insert(m.pcm.end(), p, p + len);
            b->Unlock();
          }
          Drop(b);
        }
        Drop(s);
      }
      if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) break;
    }
    Drop(audio);
  }
  if (!m.pcm.empty() && SUCCEEDED(XAudio2Create(&m.xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) &&
      SUCCEEDED(m.xa->CreateMasteringVoice(&m.master))) {
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = static_cast<WORD>(m.channels);
    wf.nSamplesPerSec = m.rate;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = static_cast<WORD>(m.channels * 2);
    wf.nAvgBytesPerSec = m.rate * wf.nBlockAlign;
    if (SUCCEEDED(m.xa->CreateSourceVoice(&m.voice, &wf))) {
      XAUDIO2_BUFFER b{};
      b.Flags = XAUDIO2_END_OF_STREAM;
      b.AudioBytes = static_cast<UINT32>(m.pcm.size());
      b.pAudioData = m.pcm.data();
      if (FAILED(m.voice->SubmitSourceBuffer(&b))) {
        m.voice->DestroyVoice();
        m.voice = nullptr;
      }
    }
    // Tests are silent (ARC_AUDIO_SILENT=1, as for the game's own sound); ARC_VIDEO_VOLUME scales it otherwise.
    float volume = 1.0f;
    if (const char* v = getenv("ARC_VIDEO_VOLUME")) volume = static_cast<float>(atof(v));
    if (const char* s = getenv("ARC_AUDIO_SILENT"); s && *s == '1') volume = 0.0f;
    m.master->SetVolume(volume);
  }
  fprintf(stderr, "[video] opened %s: %dx%d, %.1f s, sound %s (%u Hz, %u ch, %zu bytes)\n", path.c_str(), width_,
          height_, duration_, m.voice ? "yes" : "none", m.rate, m.channels, m.pcm.size());
  return true;
}

double VideoPlayer::position() const {
  Impl& m = *impl_;
  if (!m.started) return 0;
  const auto now = std::chrono::steady_clock::now();
  if (!m.voice || !m.rate) return std::chrono::duration<double>(now - m.t0).count();
  // The sound is the clock while it plays. XAudio2 sets SamplesPlayed back to 0 at the end of the sound, so on a slow PC
  // the pictures still waiting then never came up and the last one stayed for good (a player's report, 2026-12-16).
  // From there, or when the sound device stops for a second, the clock goes on by itself.
  if (!m.free_running) {
    XAUDIO2_VOICE_STATE st{};
    m.voice->GetState(&st);
    const double at = static_cast<double>(st.SamplesPlayed) / m.rate;
    if (st.BuffersQueued == 0) {
      m.free_running = true;
      m.clock_at = static_cast<double>(m.pcm.size()) / (2.0 * m.channels * m.rate);
      m.clock_t = now;
    } else if (at > m.clock_at || m.clock_t.time_since_epoch().count() == 0) {
      m.clock_at = at;
      m.clock_t = now;
      return at;
    } else if (now - m.clock_t > std::chrono::seconds(1)) {
      m.free_running = true;
      fprintf(stderr, "[video] the sound stands still at %.2f s; the picture goes on without it\n", m.clock_at);
    } else {
      return m.clock_at;
    }
  }
  return m.clock_at + std::chrono::duration<double>(now - m.clock_t).count();
}

bool VideoPlayer::Update(bool* fresh) {
  Impl& m = *impl_;
  if (fresh) *fresh = false;
  if (!m.video) return false;
  if (!m.started) {
    m.started = true;
    m.t0 = std::chrono::steady_clock::now();
    if (m.voice) m.voice->Start(0);
  }
  const double pos = position();
  const bool first = !m.next && m.next_ts == 0;
  for (int guard = 0; !m.video_ended && guard < 240; ++guard) {
    if (!m.next) {
      DWORD flags = 0;
      LONGLONG ts = 0;
      IMFSample* s = nullptr;
      const HRESULT hr = m.video->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr,
                                             &flags, &ts, &s);
      if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
        Drop(s);
        m.video_ended = true;
        break;
      }
      if (!s) continue;  // a stream tick or format note; read on
      m.next = s;
      m.next_ts = ts;
    }
    // The first frame is shown at once; later ones when the clock reaches them.
    if (!(first && guard == 0) && static_cast<double>(m.next_ts) / 1e7 > pos) break;
    IMFMediaBuffer* b = nullptr;
    if (SUCCEEDED(m.next->ConvertToContiguousBuffer(&b))) {
      IMF2DBuffer* b2 = nullptr;
      BYTE* scan0 = nullptr;
      LONG pitch = 0;
      bool locked2d = false;
      BYTE* p = nullptr;
      DWORD len = 0;
      if (SUCCEEDED(b->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
        locked2d = true;
      } else if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
        pitch = m.stride;
        scan0 = pitch < 0 ? p + static_cast<size_t>(-pitch) * (m.oy + m.fh - 1) : p;  // bottom-up: top row last
      }
      if (scan0) {
        for (int y = 0; y < m.fh; ++y)
          memcpy(&frame_[static_cast<size_t>(y) * m.fw * 4], scan0 + static_cast<ptrdiff_t>(pitch) * (m.oy + y) + m.ox * 4,
                 static_cast<size_t>(m.fw) * 4);
        if (fresh) *fresh = true;
      }
      if (locked2d) b2->Unlock2D();
      else if (p) b->Unlock();
      Drop(b2);
      Drop(b);
    }
    Drop(m.next);
  }
  if (!m.video_ended) return true;
  // The picture has ended: done once the sound has too (or a second after the picture without it).
  if (m.voice) {
    XAUDIO2_VOICE_STATE st{};
    m.voice->GetState(&st);
    if (st.BuffersQueued > 0 && pos < duration_ + 1.0) return true;
  }
  return false;
}

void VideoPlayer::Stop() {
  if (impl_) impl_->Close();
}

#else  // not Windows: no player; Open fails and the game is told the video ended.

struct VideoPlayer::Impl {};
VideoPlayer::VideoPlayer() : impl_(new Impl) {}
VideoPlayer::~VideoPlayer() = default;
bool VideoPlayer::Open(const std::string&, std::string* err) {
  if (err) *err = "no video player on this platform";
  return false;
}
bool VideoPlayer::Update(bool*) { return false; }
void VideoPlayer::Stop() {}
double VideoPlayer::position() const { return 0; }

#endif

}  // namespace arc

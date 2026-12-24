#include "window.h"
#include "settings_panel.h"
#include "shim.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(ARC_HAVE_SDL2)
#include <SDL.h>
#include <SDL_syswm.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#endif

namespace arc {

#if defined(ARC_HAVE_SDL2)

namespace {
// How far one wheel notch drags, and how far one frame of that drag moves.
// The ratio is the number of frames a notch takes to play out: four, which is
// slow enough that the engine sees a drag rather than a jump, and quick enough
// that a list does not feel like it is being winched.
constexpr int kWheelNotch = 120;
constexpr int kWheelStep = 30;
// The pinch: fingers start this far either side of the cursor, each notch moves each finger this far, at most
// this far per frame, and they never come closer than the minimum (local, 2026-11-30).
constexpr int kPinchStart = 150;
constexpr int kPinchNotch = 60;
constexpr int kPinchStep = 15;
constexpr int kPinchMinHalf = 40;

// The window state file (ARC_WINDOW_STATE, local 2026-12-01), never for a hidden test window.
const char* WindowStatePath() {
  const char* p = getenv("ARC_WINDOW_STATE");
  const char* h = getenv("ARC_HIDDEN_WINDOW");
  if (!p || !*p || (h && *h && *h != '0')) return nullptr;
  return p;
}
#if defined(_WIN32)
HWND NativeWindow(void* w) {
  if (!w) return nullptr;
  SDL_SysWMinfo info;
  SDL_VERSION(&info.version);
  return SDL_GetWindowWMInfo(static_cast<SDL_Window*>(w), &info) ? info.info.win.window : nullptr;
}

// Aspect lock (local, 2026-12-03, Nick: "constrain the window resizing to proper aspect ratio"). The inside of the
// window keeps the monitor's shape (16:9 on a 2560x1440 screen) while its edges or corners are dragged: Windows'
// own WM_SIZING, where the dragged rectangle can be corrected before it is used. SDL2 has no aspect setting (SDL3
// added one), so SDL's window procedure is wrapped. ARC_WINDOW_ASPECT=W:H picks another shape, 0 turns it off.
// Maximize, Windows snapping and fullscreen are left alone: they fill the space they are given.
WNDPROC g_sdl_proc = nullptr;

double WindowAspect(HWND hwnd) {
  if (const char* e = getenv("ARC_WINDOW_ASPECT"); e && *e) {
    double a = 0, b = 0;
    if (sscanf(e, "%lf:%lf", &a, &b) == 2 && a > 0 && b > 0) return a / b;
    return 0;  // "0", "off" or anything else: no lock
  }
  MONITORINFO mi{};
  mi.cbSize = sizeof mi;
  if (!GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return 16.0 / 9.0;
  const int w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
  return w > 0 && h > 0 ? static_cast<double>(w) / h : 16.0 / 9.0;
}

// The frame's thickness around the inside: window rectangle minus client rectangle, both read now.
void FrameSize(HWND hwnd, int* fw, int* fh) {
  RECT wr, cr;
  GetWindowRect(hwnd, &wr);
  GetClientRect(hwnd, &cr);
  *fw = (wr.right - wr.left) - (cr.right - cr.left);
  *fh = (wr.bottom - wr.top) - (cr.bottom - cr.top);
}

LRESULT CALLBACK AspectWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_SIZING) {
    const double aspect = WindowAspect(hwnd);
    if (aspect > 0) {
      RECT* r = reinterpret_cast<RECT*>(lp);
      int fw, fh;
      FrameSize(hwnd, &fw, &fh);
      const int cw = (r->right - r->left) - fw, ch = (r->bottom - r->top) - fh;
      switch (wp) {
        case WMSZ_TOP:
        case WMSZ_BOTTOM:  // the height was dragged: the width follows, growing to the right
          r->right = r->left + fw + static_cast<int>(ch * aspect + 0.5);
          break;
        case WMSZ_LEFT:
        case WMSZ_RIGHT:  // the width was dragged: the height follows, growing downward
          r->bottom = r->top + fh + static_cast<int>(cw / aspect + 0.5);
          break;
        default: {  // a corner: the side that changed more (as a share of its size now) leads
          RECT now;
          GetClientRect(hwnd, &now);
          const int ow = std::max(1, static_cast<int>(now.right)), oh = std::max(1, static_cast<int>(now.bottom));
          const bool by_width = std::abs(cw - ow) * oh >= std::abs(ch - oh) * ow;
          const int nw = by_width ? cw : static_cast<int>(ch * aspect + 0.5);
          const int nh = by_width ? static_cast<int>(cw / aspect + 0.5) : ch;
          if (wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - fw - nw;
          else r->right = r->left + fw + nw;
          if (wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - fh - nh;
          else r->bottom = r->top + fh + nh;
        }
      }
      // SDL's own handler still sees the corrected rectangle.
      CallWindowProcA(g_sdl_proc, hwnd, msg, wp, lp);
      return TRUE;
    }
  }
  return CallWindowProcA(g_sdl_proc, hwnd, msg, wp, lp);
}

void InstallAspectLock(HWND hwnd) {
  if (!hwnd || g_sdl_proc) return;
  g_sdl_proc = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&AspectWindowProc)));
  const double a = WindowAspect(hwnd);
  if (a > 0) fprintf(stderr, "[window] aspect lock %.4f (resizing keeps the inside at this shape)\n", a);
  else fprintf(stderr, "[window] aspect lock off (ARC_WINDOW_ASPECT)\n");
}
#endif
}  // namespace

void Window::StartTextEntry(const std::string& initial) {
  text_ = initial;
  text_active_ = true;
  text_changed_ = false;
  text_ended_ = false;
  SDL_StartTextInput();
  fprintf(stderr, "[keyboard] +%.1fs text entry on (type, Backspace, Ctrl+V; Enter or Escape ends it)\n",
          ShimSecondsSinceLaunch());
  fflush(stderr);
}

void Window::EndTextEntry() {
  if (!text_active_) return;
  text_active_ = false;
  text_ended_ = true;
  SDL_StopTextInput();
  fprintf(stderr, "[keyboard] +%.1fs text entry off (%zu characters)\n", ShimSecondsSinceLaunch(), text_.size());
  fflush(stderr);
}

void Window::EndPinch() {
  if (!pinch_active_) return;
  pinch_active_ = false;
  pinch_pending_ = 0;
  const int lx = pinch_cx_ - pinch_half_, rx = pinch_cx_ + pinch_half_;
  Pointer up1{Pointer::Up, rx, pinch_cy_, rx, pinch_cy_};
  up1.id = 1;
  pointers_.push_back(up1);
  pointers_.push_back({Pointer::Up, lx, pinch_cy_, lx, pinch_cy_});
}

// The picker dialog (local, 2026-12-11). Modeless, so the game keeps running behind it (the frame loop's event pump
// dispatches its messages, as it does the game window's); the game window is disabled while it is open, which makes
// it modal the way Android's dialog is. One at a time.
struct PickerAccess {
  static void Finish(Window* w, int index) { w->FinishPicker(index); }
};
#if defined(_WIN32)
namespace {
Window* g_picker_owner = nullptr;
HWND g_picker_list = nullptr, g_picker_game = nullptr;
HFONT g_picker_font = nullptr;
WNDPROC g_picker_list_proc = nullptr;
constexpr int kPickerOk = 1, kPickerList = 2;

void PickerChoose() {
  if (!g_picker_owner || !g_picker_list) return;
  const LRESULT sel = SendMessageW(g_picker_list, LB_GETCURSEL, 0, 0);
  PickerAccess::Finish(g_picker_owner, sel == LB_ERR ? -1 : static_cast<int>(sel));
}

LRESULT CALLBACK PickerListProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
    PickerChoose();
    return 0;
  }
  if (msg == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
  return CallWindowProcW(g_picker_list_proc, hwnd, msg, wp, lp);
}

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_COMMAND:
      if ((LOWORD(wp) == kPickerOk && HIWORD(wp) == BN_CLICKED) ||
          (LOWORD(wp) == kPickerList && HIWORD(wp) == LBN_DBLCLK)) {
        PickerChoose();
        return 0;
      }
      break;
    case WM_CLOSE:  // the close box: Android's cancel, which also passes the picker's value
      PickerChoose();
      return 0;
    case WM_ACTIVATE:
      if (LOWORD(wp) != WA_INACTIVE && g_picker_list) SetFocus(g_picker_list);
      return 0;
    case WM_CTLCOLORSTATIC:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return std::wstring();
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n > 0 ? n : 0, L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
  return w;
}
}  // namespace
#endif

void Window::StartPicker(const std::string& title, const std::vector<std::string>& choices, int chosen) {
  if (picker_open_) FinishPicker(-1);  // (a second request replaces the first, which answers with its selection)
  if (text_active_) EndTextEntry();
  picker_open_ = true;
  picker_done_ = false;
  picker_result_ = chosen;
  const int n = static_cast<int>(choices.size());
  if (chosen < 0 || chosen >= n) chosen = n > 0 ? 0 : -1;
  picker_result_ = chosen < 0 ? 0 : chosen;
  const char* hidden = getenv("ARC_HIDDEN_WINDOW");
  const bool test = hidden && *hidden && *hidden != '0';
  fprintf(stderr, "[picker] +%.1fs open: %d choices, %d selected%s\n", ShimSecondsSinceLaunch(), n, chosen,
          test ? " (hidden test window: no dialog, a pick= step answers)" : "");
  fflush(stderr);
#if defined(_WIN32)
  if (test || n == 0) {
    if (n == 0) FinishPicker(-1);
    return;
  }
  HWND game = NativeWindow(window_);
  static bool registered = false;
  HINSTANCE inst = GetModuleHandleW(nullptr);
  if (!registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = PickerProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"ArcPicker";
    wc.hIcon = game ? reinterpret_cast<HICON>(GetClassLongPtrW(game, GCLP_HICON)) : nullptr;
    registered = RegisterClassExW(&wc) != 0;
  }
  // Size: a readable list at the game window's scale (1 at 1080 lines high), at least the normal Windows size.
  RECT gr{0, 0, 1920, 1080};
  if (game) GetWindowRect(game, &gr);
  const double scale = std::max(1.0, (gr.bottom - gr.top) / 1080.0);
  const int font_px = static_cast<int>(26 * scale), pad = static_cast<int>(12 * scale);
  const int list_w = static_cast<int>(320 * scale), list_h = font_px * 9 + 4;
  const int ok_h = static_cast<int>(font_px * 1.6), ok_w = static_cast<int>(120 * scale);
  RECT r{0, 0, list_w + 2 * pad, list_h + ok_h + 3 * pad};
  const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
  AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
  const int w = r.right - r.left, h = r.bottom - r.top;
  const int x = (gr.left + gr.right - w) / 2, y = (gr.top + gr.bottom - h) / 2;
  // (Create Account's Month and Year pass an empty title.)
  HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ArcPicker", title.empty() ? L"Choose" : Wide(title).c_str(),
                             style, x, y, w, h, game,
                             nullptr, inst, nullptr);
  if (!dlg) {
    fprintf(stderr, "[picker] the dialog could not be made (error %lu): the default is chosen\n", GetLastError());
    FinishPicker(-1);
    return;
  }
  if (g_picker_font) DeleteObject(g_picker_font);
  g_picker_font = CreateFontW(-font_px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  g_picker_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                  WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                                  pad, pad, list_w, list_h, dlg, reinterpret_cast<HMENU>(kPickerList), inst, nullptr);
  HWND ok = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                            pad + list_w - ok_w, 2 * pad + list_h, ok_w, ok_h, dlg,
                            reinterpret_cast<HMENU>(kPickerOk), inst, nullptr);
  SendMessageW(g_picker_list, WM_SETFONT, reinterpret_cast<WPARAM>(g_picker_font), TRUE);
  SendMessageW(ok, WM_SETFONT, reinterpret_cast<WPARAM>(g_picker_font), TRUE);
  SendMessageW(g_picker_list, LB_SETITEMHEIGHT, 0, static_cast<LPARAM>(font_px * 1.3));
  for (const std::string& c : choices) SendMessageW(g_picker_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Wide(c).c_str()));
  SendMessageW(g_picker_list, LB_SETCURSEL, chosen, 0);
  SendMessageW(g_picker_list, LB_SETTOPINDEX, std::max(0, chosen - 4), 0);
  g_picker_list_proc = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrW(g_picker_list, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&PickerListProc)));
  g_picker_owner = this;
  g_picker_game = game;
  picker_hwnd_ = dlg;
  if (game) EnableWindow(game, FALSE);
  ShowWindow(dlg, SW_SHOW);
  SetForegroundWindow(dlg);
  SetFocus(g_picker_list);
#else
  FinishPicker(-1);
#endif
}

void Window::PickerAnswer(int index) {
  if (picker_open_) FinishPicker(index);
}

void Window::FinishPicker(int index) {
  if (!picker_open_) return;
  picker_open_ = false;
  if (index >= 0) picker_result_ = index;
  picker_done_ = true;
#if defined(_WIN32)
  if (picker_hwnd_) {
    if (g_picker_game) EnableWindow(g_picker_game, TRUE);
    HWND dlg = static_cast<HWND>(picker_hwnd_);
    picker_hwnd_ = nullptr;
    g_picker_owner = nullptr;
    g_picker_list = nullptr;
    DestroyWindow(dlg);
    if (g_picker_game) SetForegroundWindow(g_picker_game);
    g_picker_game = nullptr;
  }
#endif
  fprintf(stderr, "[picker] +%.1fs chosen: index %d\n", ShimSecondsSinceLaunch(), picker_result_);
  fflush(stderr);
}

Window::~Window() { Close(); }

bool Window::Open(const char* title, int width, int height, std::string* err,
                  int major, int minor) {
  // The click that brings the window back into focus counts as a click (local, 2026-12-02, Nick: "when the game loses
  // focus and i click back into the window the first click does not register"). SDL drops it by default; his log
  // showed no mouse press after each "focus gained" for the click that caused it.
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
  // The window is drawn at the screen's own pixels whatever Windows' scale setting (GitHub issue 3, 2026-12-19, a
  // 4K television: everything large and blurred, the Sizes at 50 no help). Without this Windows tells the game the
  // screen is smaller by its scale (3840 wide at 300 percent: 1280), the game draws that small picture and Windows
  // stretches it. At 100 percent nothing changes. ARC_DPI_AWARE=0 leaves it as it was.
  if (const char* e = getenv("ARC_DPI_AWARE"); !e || *e != '0') SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    if (err) *err = SDL_GetError();
    return false;
  }

  if (major) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
  }

  // The engine speaks GLES2 (plus a fixed-function GLESv1_CM tail). Desktop GL
  // exports most of those entry points under identical names, so a compatibility
  // context resolves them directly and avoids dragging in ANGLE. If the ES1
  // calls turn out not to resolve, this is the line to revisit.
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                      SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

  // ARC_HIDDEN_WINDOW=1 (local, 2026-11-30): a test run that never appears on the desktop. The window is
  // created hidden, given no taskbar button and no activation, moved left of the whole virtual desktop, and
  // only then shown -- shown, because a window that was never shown may not get its frames drawn, and the
  // screenshots read them back. DWM composes it like any other window, so it renders normally.
  static const bool hidden = [] {
    const char* e = getenv("ARC_HIDDEN_WINDOW");
    return e && *e && *e != '0';
  }();
  // ARC_WINDOW_TITLE (local, 2026-12-01): the title bar and taskbar text; unset, the caller's name.
  if (const char* t = getenv("ARC_WINDOW_TITLE"); t && *t) title = t;
  SDL_Window* w = SDL_CreateWindow(
      title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, width, height,
      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (hidden ? SDL_WINDOW_HIDDEN : 0));
  if (!w) {
    if (err) *err = SDL_GetError();
    return false;
  }
  {
    float dpi = 0.0f;
    int lw = 0, lh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(w, &lw, &lh);
    SDL_GL_GetDrawableSize(w, &pw, &ph);
    const int at = SDL_GetWindowDisplayIndex(w);
    if (at >= 0 && SDL_GetDisplayDPI(at, nullptr, &dpi, nullptr) == 0)
      fprintf(stderr, "[window] the screen's scale is %.0f percent; the window asked for %dx%d and draws %dx%d\n",
              dpi / 96.0f * 100.0f, lw, lh, pw, ph);
  }
#if defined(_WIN32)
  if (hidden) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(w, &info)) {
      if (err) *err = std::string("ARC_HIDDEN_WINDOW: no native handle: ") + SDL_GetError();
      SDL_DestroyWindow(w);
      return false;  // never fall back to a visible window
    }
    HWND hwnd = info.info.win.window;
    LONG_PTR ex = GetWindowLongPtrA(hwnd, GWL_EXSTYLE);
    ex = (ex & ~static_cast<LONG_PTR>(WS_EX_APPWINDOW)) | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    SetWindowLongPtrA(hwnd, GWL_EXSTYLE, ex);
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN) - width - 4000;
    const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    SetWindowPos(hwnd, HWND_BOTTOM, left, top, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    fprintf(stderr, "[window] hidden test window at %d,%d (off the desktop, no taskbar button)\n", left, top);
  }
  // ARC_WINDOW_ICON (local, 2026-12-01): a .ico file for the title bar, taskbar and Alt+Tab. The port carries no
  // game art of its own, so the file is made from the player's APK (tstorecomp tools\make_icon.py). A missing or
  // unreadable file leaves SDL's default icon and says so in the log.
  InstallAspectLock(NativeWindow(w));
  if (const char* ico = getenv("ARC_WINDOW_ICON"); ico && *ico) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(w, &info)) {
      HWND hwnd = info.info.win.window;
      HICON icon_big = static_cast<HICON>(LoadImageA(nullptr, ico, IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                                GetSystemMetrics(SM_CYICON), LR_LOADFROMFILE));
      HICON icon_small = static_cast<HICON>(LoadImageA(nullptr, ico, IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                                  GetSystemMetrics(SM_CYSMICON), LR_LOADFROMFILE));
      if (icon_big) SendMessageA(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big));
      if (icon_small) SendMessageA(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small));
      // The window class's icons too (2026-12-03): Windows 11's taskbar kept a generic icon with only WM_SETICON
      // (Nick). The class is SDL's own and holds this one window. The exe's built-in icon (ARC_EXE_ICON in
      // CMakeLists.txt) gives the class the same icon from the start; this covers a build without it.
      if (icon_big) SetClassLongPtrA(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(icon_big));
      if (icon_small) SetClassLongPtrA(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(icon_small));
      fprintf(stderr, "[window] icon %s: %s\n", ico, (icon_big && icon_small) ? "set" : "could not be loaded");
    }
  }
#endif

  SDL_GLContext ctx = SDL_GL_CreateContext(w);
  if (!ctx) {
    if (err) *err = SDL_GetError();
    SDL_DestroyWindow(w);
    return false;
  }

  window_ = w;
  context_ = ctx;
  if (!hidden) LoadWindowState();  // fullscreen / size / place from the last session (ARC_WINDOW_STATE)
  SDL_GL_GetDrawableSize(w, &width_, &height_);
  return true;
}

bool Window::MakeCurrent(std::string* err) {
  if (!window_ || !context_) {
    if (err) *err = "no window";
    return false;
  }
  if (SDL_GL_MakeCurrent(static_cast<SDL_Window*>(window_),
                         static_cast<SDL_GLContext>(context_)) != 0) {
    if (err) *err = SDL_GetError();
    return false;
  }
  return true;
}

bool Window::IsCurrent() const { return context_ && SDL_GL_GetCurrentContext() == context_; }

void Window::ReleaseCurrent() {
  if (window_)
    SDL_GL_MakeCurrent(static_cast<SDL_Window*>(window_), nullptr);
}

bool Window::PumpEvents() {
  SDL_Event e;
  bool open = true;
  while (SDL_PollEvent(&e)) {
    // The F1 settings panel (local, 2026-12-03): F1 opens it; while it is open it takes the mouse and keyboard and
    // the game sees none of it. A button the game was holding is released first, as when focus is lost.
    if (SettingsPanelEvent(&e, width_, height_)) {
      if (SettingsPanelOpen() && down_) {
        down_ = false;
        pointers_.push_back({Pointer::Up, last_x_, last_y_, last_x_, last_y_, 0, true, down_right_});
        fprintf(stderr, "[window] settings panel opened with a button held: released at %d,%d\n", last_x_, last_y_);
      }
      continue;
    }
    switch (e.type) {
      case SDL_QUIT:
        open = false;
        break;
      case SDL_WINDOWEVENT:
        // Local, 2026-11-30: every window state change goes to the log, so a crash or glitch after a maximize,
        // minimize or focus change can be lined up with what the window did.
        {
          const char* what = nullptr;
          switch (e.window.event) {
            case SDL_WINDOWEVENT_SHOWN: what = "shown"; break;
            case SDL_WINDOWEVENT_HIDDEN: what = "hidden"; break;
            case SDL_WINDOWEVENT_MINIMIZED: what = "minimized"; break;
            case SDL_WINDOWEVENT_MAXIMIZED: what = "maximized"; break;
            case SDL_WINDOWEVENT_RESTORED: what = "restored"; break;
            case SDL_WINDOWEVENT_FOCUS_GAINED: what = "focus gained"; break;
            case SDL_WINDOWEVENT_FOCUS_LOST: what = "focus lost"; break;
            case SDL_WINDOWEVENT_RESIZED: what = "resized"; break;
            case SDL_WINDOWEVENT_SIZE_CHANGED: what = "size changed"; break;
            case SDL_WINDOWEVENT_MOVED: what = "moved"; break;
            default: break;
          }
          if (what) {
            fprintf(stderr, "[window] +%.1fs %s %d %d\n", ShimSecondsSinceLaunch(), what, e.window.data1,
                    e.window.data2);
            fflush(stderr);
          }
        }
        if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
          SDL_GL_GetDrawableSize(static_cast<SDL_Window*>(window_), &width_,
                                 &height_);
          resized_ = true;
        } else if (e.window.event == SDL_WINDOWEVENT_CLOSE) {
          open = false;
        } else if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST && down_) {
          // A button held when focus goes (alt-tab, a click elsewhere) never sends its release to this window; end
          // the press here so the game is not left holding a finger (local, 2026-12-02: a press with no release
          // before "focus lost" in Nick's log).
          down_ = false;
          pointers_.push_back({Pointer::Up, last_x_, last_y_, last_x_, last_y_, 0, true, down_right_});
          fprintf(stderr, "[window] focus lost with a button held: released at %d,%d\n", last_x_, last_y_);
        }
        break;
      case SDL_TEXTINPUT:
        // Typed text while the game's keyboard is up (local, 2026-12-01), UTF-8.
        if (text_active_) {
          text_ += e.text.text;
          text_changed_ = true;
        }
        break;
      case SDL_KEYDOWN:
        // While the game's keyboard is up: Backspace deletes a character (a whole UTF-8 sequence), Ctrl+V pastes,
        // Enter ends entry, Escape ends it too and is not sent as Back.
        if (text_active_) {
          const SDL_Keycode k = e.key.keysym.sym;
          if (k == SDLK_BACKSPACE && !text_.empty()) {
            size_t n = text_.size() - 1;
            while (n > 0 && (static_cast<unsigned char>(text_[n]) & 0xC0) == 0x80) --n;
            text_.erase(n);
            text_changed_ = true;
          } else if (k == SDLK_v && (e.key.keysym.mod & KMOD_CTRL)) {
            if (char* clip = SDL_GetClipboardText()) {
              for (const char* p = clip; *p; ++p)
                if (*p != '\r' && *p != '\n') text_ += *p;
              SDL_free(clip);
              text_changed_ = true;
            }
          } else if ((k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_ESCAPE) && !e.key.repeat) {
            EndTextEntry();
          }
          if (k == SDLK_ESCAPE || k == SDLK_BACKSPACE || k == SDLK_RETURN || k == SDLK_KP_ENTER) break;
        }
        // Escape is Android's Back key (local, 2026-11-30): the host sends it to the game, which closes the
        // open screen or popup and, in town, asks "Do you want to leave the game?" itself. ARC_ESC_QUITS=1
        // keeps the old behaviour (Escape closes the window at once).
        if (e.key.keysym.sym == SDLK_ESCAPE && !e.key.repeat) {
          static const bool esc_quits = [] {
            const char* q = getenv("ARC_ESC_QUITS");
            return q && *q == '1';
          }();
          if (esc_quits) open = false;
          else ++back_requests_;
        }
        // F11 toggles borderless fullscreen (local, 2026-12-01, Nick): SDL's FULLSCREEN_DESKTOP covers the monitor
        // at its own resolution without a mode change; the size change that follows reaches the game the same way
        // as a window resize (SDL_WINDOWEVENT_SIZE_CHANGED below), and F11 again puts the window back as it was.
        if (e.key.keysym.sym == SDLK_F11 && !e.key.repeat) {
          SDL_Window* w = static_cast<SDL_Window*>(window_);
          const bool full = (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN_DESKTOP;
#if defined(_WIN32)
          // Going fullscreen: keep the windowed placement for the window state file (SaveWindowState).
          if (!full) {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof wp;
            if (HWND hw = NativeWindow(window_); hw && GetWindowPlacement(hw, &wp)) {
              pre_full_[0] = wp.rcNormalPosition.left;
              pre_full_[1] = wp.rcNormalPosition.top;
              pre_full_[2] = wp.rcNormalPosition.right;
              pre_full_[3] = wp.rcNormalPosition.bottom;
              pre_full_[4] = wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0;
              have_pre_full_ = true;
            }
          }
#endif
          const int rc = SDL_SetWindowFullscreen(w, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
          fprintf(stderr, "[window] +%.1fs F11: %s%s\n", ShimSecondsSinceLaunch(),
                  full ? "windowed" : "borderless fullscreen", rc == 0 ? "" : " (SDL refused)");
          fflush(stderr);
        }
        break;
      case SDL_MOUSEBUTTONDOWN:
        // A click ends text entry, as a tap away from the field hides Android's keyboard; the text already went
        // to the game. A tap on a field makes the game ask for the keyboard again.
        if (text_active_) EndTextEntry();
        // Left, or right (local, 2026-12-02: with ARC_MOUSE_UI a right drag pans the town; the host decides). One
        // button at a time: the engine tracks one finger.
        if ((e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) && !down_) {
          // A real press arriving mid-wheel-drag has to end that drag first.
          // The engine tracks one finger: two presses with no release between
          // them leave it holding something forever, and the next tap goes
          // nowhere -- which looks exactly like input having died.
          if (wheel_active_) {
            wheel_active_ = false;
            wheel_pending_ = 0;
            pointers_.push_back({Pointer::Up, wheel_x_, wheel_y_, last_x_,
                                 last_y_});
          }
          EndPinch();  // the same for a pinch: both synthetic fingers up first
          last_x_ = e.button.x;
          last_y_ = e.button.y;
          down_ = true;
          down_right_ = e.button.button == SDL_BUTTON_RIGHT;
          pointers_.push_back({Pointer::Down, last_x_, last_y_, last_x_,
                               last_y_, 0, true, down_right_});
        }
        break;
      case SDL_MOUSEBUTTONUP:
        if (down_ && e.button.button == (down_right_ ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT)) {
          down_ = false;
          pointers_.push_back({Pointer::Up, e.button.x, e.button.y, last_x_,
                               last_y_, 0, true, down_right_});
          last_x_ = e.button.x;
          last_y_ = e.button.y;
        }
        break;
      case SDL_MOUSEMOTION:
        // Only while held. A drag is the gesture the engine has an entry
        // point for; a hovering cursor is not an event Android can produce,
        // and feeding one in makes a tap out of every pass over the window.
        if (down_) {
          // Coalesced, because the host makes one guest call per queued
          // pointer and a guest call is not cheap. A mouse reporting at
          // hundreds of hertz produces dozens of motions per frame, and
          // delivering each one separately is what makes dragging a building
          // crawl -- the work is in the delivery, not in the movement.
          //
          // Android does not deliver them individually either: a touch queue
          // is drained per frame. Keep the oldest origin and the newest
          // destination, so the move the engine sees covers the same distance
          // it actually travelled.
          if (!pointers_.empty() && pointers_.back().kind == Pointer::Move) {
            pointers_.back().x = e.motion.x;
            pointers_.back().y = e.motion.y;
          } else {
            pointers_.push_back({Pointer::Move, e.motion.x, e.motion.y,
                                 last_x_, last_y_, 0, true, down_right_});
          }
          last_x_ = e.motion.x;
          last_y_ = e.motion.y;
        }
        break;
      case SDL_MOUSEWHEEL: {
        // Never while a real button is held: the engine has one finger, and
        // the drag already in progress is the one the player is making.
        if (down_) break;
        // Over a town panel with a list (the task sidebar, a character's or building's job panel; the host passes
        // their screen areas, SetWheelScrollAreas) the wheel scrolls it like anywhere else with a list.
        int over_x = 0, over_y = 0;
        SDL_GetMouseState(&over_x, &over_y);
        const bool over_list = wheel_zoom_ && InScrollArea(over_x, over_y);
        if (wheel_zoom_ && !wheel_active_ && !over_list) {
          // Zoom: wheel away from the user spreads the fingers (zoom in), towards pinches them (zoom out).
          // Nothing towards a limit the zoom is already at.
          if ((e.wheel.y > 0 && zoom_limit_ > 0) || (e.wheel.y < 0 && zoom_limit_ < 0)) break;
          // Default: the host sets the camera's zoom itself, a fixed step per notch (TakeZoomNotches), as the
          // MuMu wheel did. The synthetic pinch moved the town sideways (Nick, 2026-11-30): when its fingers
          // lift one after the other the game sees a one-finger drag. ARC_WHEEL_PINCH=1 keeps the pinch.
          static const bool pinch = [] {
            const char* p = getenv("ARC_WHEEL_PINCH");
            return p && *p == '1';
          }();
          if (!pinch) {
            zoom_notches_ += e.wheel.y;
            break;
          }
          if (!pinch_active_ && pinch_pending_ == 0) SDL_GetMouseState(&pinch_cx_, &pinch_cy_);
          pinch_pending_ += e.wheel.y * kPinchNotch;
          break;
        }
        // In the store the host scrolls the card strip with the store's own routine, one card per notch
        // (TakeStoreNotches); no synthetic drag (local, 2026-11-30, Nick: replace the touch translations).
        if (wheel_store_) {
          store_notches_ += e.wheel.y;
          store_wheel_x_ = over_x;
          break;
        }
        list_notches_ += e.wheel.y;
        list_wheel_x_ = over_x;
        list_wheel_y_ = over_y;
        break;
      }
      default:
        break;
    }
  }

  // One step of the synthetic drag per pump, which is one per frame. Never
  // while a real button is held: the engine tracks a single finger, and a
  // second one appearing mid-drag is not something a mouse can mean.
  // One step of the synthetic pinch per frame (local, 2026-11-30).
  // A pinch still under way when the zoom reaches the limit in its direction stops there.
  if ((pinch_pending_ > 0 && zoom_limit_ > 0) || (pinch_pending_ < 0 && zoom_limit_ < 0)) pinch_pending_ = 0;
  if (!down_ && (pinch_active_ || pinch_pending_ != 0)) {
    if (!pinch_active_) {
      pinch_active_ = true;
      // Start wide when zooming out, so there is room to bring the fingers together.
      pinch_half_ = pinch_pending_ < 0 ? kPinchStart * 2 : kPinchStart;
      const int lx = pinch_cx_ - pinch_half_, rx = pinch_cx_ + pinch_half_;
      pointers_.push_back({Pointer::Down, lx, pinch_cy_, lx, pinch_cy_});
      Pointer down1{Pointer::Down, rx, pinch_cy_, rx, pinch_cy_};
      down1.id = 1;
      pointers_.push_back(down1);
    } else if (pinch_pending_ != 0) {
      int step = pinch_pending_;
      if (step > kPinchStep) step = kPinchStep;
      if (step < -kPinchStep) step = -kPinchStep;
      int half = pinch_half_ + step;
      if (half < kPinchMinHalf) half = kPinchMinHalf;
      pinch_pending_ = half == kPinchMinHalf ? 0 : pinch_pending_ - step;
      const int olx = pinch_cx_ - pinch_half_, orx = pinch_cx_ + pinch_half_;
      const int lx = pinch_cx_ - half, rx = pinch_cx_ + half;
      pinch_half_ = half;
      pointers_.push_back({Pointer::Move, lx, pinch_cy_, olx, pinch_cy_});
      Pointer move1{Pointer::Move, rx, pinch_cy_, orx, pinch_cy_};
      move1.id = 1;
      pointers_.push_back(move1);
    } else {
      EndPinch();
    }
  }
  if (!down_) {
    if (wheel_pending_ != 0 && !wheel_active_) {
      wheel_active_ = true;
      wheel_across_ = wheel_sideways_;
      pointers_.push_back({Pointer::Down, wheel_x_, wheel_y_, wheel_x_,
                           wheel_y_});
      last_x_ = wheel_x_;
      last_y_ = wheel_y_;
    } else if (wheel_pending_ != 0) {
      int step = wheel_pending_;
      if (step > kWheelStep) step = kWheelStep;
      if (step < -kWheelStep) step = -kWheelStep;
      const int from_x = wheel_x_, from_y = wheel_y_;
      (wheel_across_ ? wheel_x_ : wheel_y_) += step;
      wheel_pending_ -= step;
      pointers_.push_back({Pointer::Move, wheel_x_, wheel_y_, from_x,
                           from_y});
      last_x_ = wheel_x_;
      last_y_ = wheel_y_;
    } else if (wheel_active_) {
      wheel_active_ = false;
      pointers_.push_back({Pointer::Up, wheel_x_, wheel_y_, last_x_, last_y_});
      last_x_ = wheel_x_;
      last_y_ = wheel_y_;
    }
  }
  return open;
}

// Positive is away from the user, which wants the content to move the way a finger dragging downwards would move it.
void Window::DragForWheel(int notches, int x, int y) {
  if (!wheel_active_ && wheel_pending_ == 0) wheel_x_ = x, wheel_y_ = y;
  wheel_pending_ += notches * kWheelNotch;
}

bool Window::NextPointer(Pointer* out) {
  if (pointers_.empty()) return false;
  *out = pointers_.front();
  pointers_.pop_front();
  return true;
}

void Window::Present() {
  if (window_) SDL_GL_SwapWindow(static_cast<SDL_Window*>(window_));
}

// A cutscene video frame over whatever the game drew (local, 2026-12-02; runtime\video.h): the window cleared to
// black and the frame fitted inside it, centred, as Android's video surface does ("Fit the video to the smallest
// dimension of the device"). The frame goes into a texture of our own and is copied to the window with
// glBlitFramebuffer, so no shader, vertex or blend state of the game's is involved; every binding and switch touched
// is put back afterwards.
void Window::DrawVideo(const void* bgrx, int w, int h, bool fresh) {
  if (!window_ || !bgrx || w <= 0 || h <= 0) return;
  using GLuint = unsigned int;
  using GLint = int;
  using GLenum = unsigned int;
  constexpr GLenum kTexture2D = 0x0DE1, kTextureBinding2D = 0x8069, kRgba8 = 0x8058, kBgra = 0x80E1,
                   kUnsignedByte = 0x1401, kUnpackAlignment = 0x0CF5, kUnpackRowLength = 0x0CF2,
                   kPixelUnpackBuffer = 0x88EC, kPixelUnpackBufferBinding = 0x88EF, kReadFramebuffer = 0x8CA8,
                   kDrawFramebuffer = 0x8CA9, kReadFramebufferBinding = 0x8CAA, kDrawFramebufferBinding = 0x8CA6,
                   kColorAttachment0 = 0x8CE0, kScissorTest = 0x0C11, kColorBufferBit = 0x4000, kLinear = 0x2601,
                   kTexMinFilter = 0x2801, kTexMagFilter = 0x2800, kColorClearValue = 0x0C22,
                   kColorWritemask = 0x0C23, kFramebufferSrgb = 0x8DB9, kActiveTexture = 0x84E0, kTexture0 = 0x84C0;
  struct Gl {
    void(APIENTRY* GenTextures)(int, GLuint*);
    void(APIENTRY* BindTexture)(GLenum, GLuint);
    void(APIENTRY* TexImage2D)(GLenum, GLint, GLint, int, int, GLint, GLenum, GLenum, const void*);
    void(APIENTRY* TexSubImage2D)(GLenum, GLint, GLint, GLint, int, int, GLenum, GLenum, const void*);
    void(APIENTRY* TexParameteri)(GLenum, GLenum, GLint);
    void(APIENTRY* PixelStorei)(GLenum, GLint);
    void(APIENTRY* GetIntegerv)(GLenum, GLint*);
    void(APIENTRY* GetFloatv)(GLenum, float*);
    unsigned char(APIENTRY* IsEnabled)(GLenum);
    void(APIENTRY* Enable)(GLenum);
    void(APIENTRY* Disable)(GLenum);
    void(APIENTRY* ClearColor)(float, float, float, float);
    void(APIENTRY* Clear)(unsigned);
    void(APIENTRY* ColorMask)(unsigned char, unsigned char, unsigned char, unsigned char);
    void(APIENTRY* BindBuffer)(GLenum, GLuint);
    void(APIENTRY* GenFramebuffers)(int, GLuint*);
    void(APIENTRY* BindFramebuffer)(GLenum, GLuint);
    void(APIENTRY* FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void(APIENTRY* BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, unsigned, GLenum);
    void(APIENTRY* ActiveTexture)(GLenum);
  };
  static Gl gl = [] {
    Gl g{};
    auto get = [](const char* n) { return SDL_GL_GetProcAddress(n); };
    g.GenTextures = reinterpret_cast<decltype(g.GenTextures)>(get("glGenTextures"));
    g.BindTexture = reinterpret_cast<decltype(g.BindTexture)>(get("glBindTexture"));
    g.TexImage2D = reinterpret_cast<decltype(g.TexImage2D)>(get("glTexImage2D"));
    g.TexSubImage2D = reinterpret_cast<decltype(g.TexSubImage2D)>(get("glTexSubImage2D"));
    g.TexParameteri = reinterpret_cast<decltype(g.TexParameteri)>(get("glTexParameteri"));
    g.PixelStorei = reinterpret_cast<decltype(g.PixelStorei)>(get("glPixelStorei"));
    g.GetIntegerv = reinterpret_cast<decltype(g.GetIntegerv)>(get("glGetIntegerv"));
    g.GetFloatv = reinterpret_cast<decltype(g.GetFloatv)>(get("glGetFloatv"));
    g.IsEnabled = reinterpret_cast<decltype(g.IsEnabled)>(get("glIsEnabled"));
    g.Enable = reinterpret_cast<decltype(g.Enable)>(get("glEnable"));
    g.Disable = reinterpret_cast<decltype(g.Disable)>(get("glDisable"));
    g.ClearColor = reinterpret_cast<decltype(g.ClearColor)>(get("glClearColor"));
    g.Clear = reinterpret_cast<decltype(g.Clear)>(get("glClear"));
    g.ColorMask = reinterpret_cast<decltype(g.ColorMask)>(get("glColorMask"));
    g.BindBuffer = reinterpret_cast<decltype(g.BindBuffer)>(get("glBindBuffer"));
    g.GenFramebuffers = reinterpret_cast<decltype(g.GenFramebuffers)>(get("glGenFramebuffers"));
    g.BindFramebuffer = reinterpret_cast<decltype(g.BindFramebuffer)>(get("glBindFramebuffer"));
    g.FramebufferTexture2D = reinterpret_cast<decltype(g.FramebufferTexture2D)>(get("glFramebufferTexture2D"));
    g.BlitFramebuffer = reinterpret_cast<decltype(g.BlitFramebuffer)>(get("glBlitFramebuffer"));
    g.ActiveTexture = reinterpret_cast<decltype(g.ActiveTexture)>(get("glActiveTexture"));
    return g;
  }();
  if (!gl.GenTextures || !gl.BindTexture || !gl.TexImage2D || !gl.TexSubImage2D || !gl.TexParameteri ||
      !gl.PixelStorei || !gl.GetIntegerv || !gl.GetFloatv || !gl.IsEnabled || !gl.Enable || !gl.Disable ||
      !gl.ClearColor || !gl.Clear || !gl.ColorMask || !gl.BindBuffer || !gl.GenFramebuffers || !gl.BindFramebuffer ||
      !gl.FramebufferTexture2D || !gl.BlitFramebuffer || !gl.ActiveTexture) {
    static bool said = false;
    if (!said) fprintf(stderr, "[video] a GL function is missing; the video cannot be drawn\n");
    said = true;
    return;
  }
  static GLuint tex = 0, fbo = 0;
  static int tex_w = 0, tex_h = 0;
  // Save what is touched.
  GLint old_active = 0, old_tex = 0, old_unpack_buf = 0, old_align = 0, old_row = 0, old_read = 0, old_draw = 0;
  GLint old_mask[4] = {1, 1, 1, 1};
  float old_clear[4] = {0, 0, 0, 0};
  gl.GetIntegerv(kActiveTexture, &old_active);
  gl.ActiveTexture(kTexture0);
  gl.GetIntegerv(kTextureBinding2D, &old_tex);
  gl.GetIntegerv(kPixelUnpackBufferBinding, &old_unpack_buf);
  gl.GetIntegerv(kUnpackAlignment, &old_align);
  gl.GetIntegerv(kUnpackRowLength, &old_row);
  gl.GetIntegerv(kReadFramebufferBinding, &old_read);
  gl.GetIntegerv(kDrawFramebufferBinding, &old_draw);
  gl.GetIntegerv(kColorWritemask, old_mask);
  gl.GetFloatv(kColorClearValue, old_clear);
  const bool old_scissor = gl.IsEnabled(kScissorTest) != 0;
  const bool old_srgb = gl.IsEnabled(kFramebufferSrgb) != 0;

  if (!tex) gl.GenTextures(1, &tex);
  gl.BindTexture(kTexture2D, tex);
  gl.BindBuffer(kPixelUnpackBuffer, 0);
  gl.PixelStorei(kUnpackAlignment, 4);
  gl.PixelStorei(kUnpackRowLength, 0);
  if (tex_w != w || tex_h != h) {
    gl.TexParameteri(kTexture2D, kTexMinFilter, kLinear);
    gl.TexParameteri(kTexture2D, kTexMagFilter, kLinear);
    gl.TexImage2D(kTexture2D, 0, kRgba8, w, h, 0, kBgra, kUnsignedByte, bgrx);
    tex_w = w;
    tex_h = h;
  } else if (fresh) {
    gl.TexSubImage2D(kTexture2D, 0, 0, 0, w, h, kBgra, kUnsignedByte, bgrx);
  }
  if (!fbo) gl.GenFramebuffers(1, &fbo);
  gl.BindFramebuffer(kReadFramebuffer, fbo);
  gl.FramebufferTexture2D(kReadFramebuffer, kColorAttachment0, kTexture2D, tex, 0);
  gl.BindFramebuffer(kDrawFramebuffer, 0);
  gl.Disable(kScissorTest);
  gl.Disable(kFramebufferSrgb);
  gl.ColorMask(1, 1, 1, 1);
  gl.ClearColor(0, 0, 0, 1);
  gl.Clear(kColorBufferBit);
  int dw = 0, dh = 0;
  SDL_GL_GetDrawableSize(static_cast<SDL_Window*>(window_), &dw, &dh);
  if (dw > 0 && dh > 0) {
    const double s = std::min(static_cast<double>(dw) / w, static_cast<double>(dh) / h);
    const int ow = static_cast<int>(w * s + 0.5), oh = static_cast<int>(h * s + 0.5);
    const int ox = (dw - ow) / 2, oy = (dh - oh) / 2;
    // Texture row 0 is the picture's top row and GL's y runs upwards, so the copy flips: source y 0 goes to the
    // top edge of the target rectangle.
    gl.BlitFramebuffer(0, 0, w, h, ox, oy + oh, ox + ow, oy, kColorBufferBit, kLinear);
  }
  // Put everything back.
  gl.FramebufferTexture2D(kReadFramebuffer, kColorAttachment0, kTexture2D, 0, 0);
  gl.BindFramebuffer(kReadFramebuffer, static_cast<GLuint>(old_read));
  gl.BindFramebuffer(kDrawFramebuffer, static_cast<GLuint>(old_draw));
  gl.ColorMask(old_mask[0] != 0, old_mask[1] != 0, old_mask[2] != 0, old_mask[3] != 0);
  gl.ClearColor(old_clear[0], old_clear[1], old_clear[2], old_clear[3]);
  if (old_scissor) gl.Enable(kScissorTest);
  if (old_srgb) gl.Enable(kFramebufferSrgb);
  gl.PixelStorei(kUnpackAlignment, old_align);
  gl.PixelStorei(kUnpackRowLength, old_row);
  gl.BindBuffer(kPixelUnpackBuffer, static_cast<GLuint>(old_unpack_buf));
  gl.BindTexture(kTexture2D, static_cast<GLuint>(old_tex));
  gl.ActiveTexture(static_cast<GLenum>(old_active));
}

void Window::PanKeys(int* dx, int* dy) const {
  *dx = *dy = 0;
  if (!window_ || text_active_ || SettingsPanelOpen()) return;
  if (!(SDL_GetWindowFlags(static_cast<SDL_Window*>(window_)) & SDL_WINDOW_INPUT_FOCUS)) return;
  const Uint8* k = SDL_GetKeyboardState(nullptr);
  if (!k) return;
  // No modifier held: Ctrl+A / Alt+D and the like are not pans.
  if (SDL_GetModState() & (KMOD_CTRL | KMOD_ALT | KMOD_GUI)) return;
  if (k[SDL_SCANCODE_A] || k[SDL_SCANCODE_LEFT]) --*dx;
  if (k[SDL_SCANCODE_D] || k[SDL_SCANCODE_RIGHT]) ++*dx;
  if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP]) --*dy;
  if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN]) ++*dy;
}

bool Window::MouseOver(int* x, int* y) const {
  if (!window_ || SettingsPanelOpen()) return false;
  if (!(SDL_GetWindowFlags(static_cast<SDL_Window*>(window_)) & SDL_WINDOW_MOUSE_FOCUS)) return false;
  SDL_GetMouseState(x, y);
  return true;
}

void Window::Hide() {
  SaveWindowState();  // before hiding: a hidden window's placement still reads, but its flags may not
  if (window_) SDL_HideWindow(static_cast<SDL_Window*>(window_));
}

// window state file: "Key = value" lines -- fullscreen, maximized, left, top, right, bottom (the normal window's
// outer rectangle, in Windows' placement coordinates).
void Window::SaveWindowState() {
#if defined(_WIN32)
  const char* path = WindowStatePath();
  if (!path || state_saved_ || !window_) return;
  HWND hwnd = NativeWindow(window_);
  if (!hwnd) return;
  const bool full = (SDL_GetWindowFlags(static_cast<SDL_Window*>(window_)) & SDL_WINDOW_FULLSCREEN_DESKTOP) ==
                    SDL_WINDOW_FULLSCREEN_DESKTOP;
  int r[5];
  if (full && have_pre_full_) {
    memcpy(r, pre_full_, sizeof r);  // fullscreen: the window as it was before F11
  } else {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof wp;
    if (!GetWindowPlacement(hwnd, &wp)) return;
    r[0] = wp.rcNormalPosition.left;
    r[1] = wp.rcNormalPosition.top;
    r[2] = wp.rcNormalPosition.right;
    r[3] = wp.rcNormalPosition.bottom;
    r[4] = wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0;
  }
  FILE* f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "# The game window as it was when the game last closed (written by the game; delete to reset).\n");
  fprintf(f, "fullscreen = %d\nmaximized = %d\nleft = %d\ntop = %d\nright = %d\nbottom = %d\n", full ? 1 : 0, r[4],
          r[0], r[1], r[2], r[3]);
  fclose(f);
  state_saved_ = true;
  fprintf(stderr, "[window] state saved: %s, %dx%d at %d,%d%s\n", full ? "fullscreen" : "windowed", r[2] - r[0],
          r[3] - r[1], r[0], r[1], r[4] ? ", maximized" : "");
#endif
}

void Window::LoadWindowState() {
#if defined(_WIN32)
  const char* path = WindowStatePath();
  if (!path || !window_) return;
  FILE* f = fopen(path, "r");
  if (!f) return;
  int full = 0, maxi = 0, l = 0, t = 0, r = 0, b = 0;
  char line[256];
  while (fgets(line, sizeof line, f)) {
    sscanf(line, " fullscreen = %d", &full);
    sscanf(line, " maximized = %d", &maxi);
    sscanf(line, " left = %d", &l);
    sscanf(line, " top = %d", &t);
    sscanf(line, " right = %d", &r);
    sscanf(line, " bottom = %d", &b);
  }
  fclose(f);
  HWND hwnd = NativeWindow(window_);
  if (!hwnd) return;
  // The rectangle only if it is a sane size and still on a monitor (one may have been unplugged since).
  RECT rc{l, t, r, b};
  const bool rect_ok = r - l >= 320 && b - t >= 200 && MonitorFromRect(&rc, MONITOR_DEFAULTTONULL) != nullptr;
  // A size saved before the aspect lock (2026-12-03) is brought to the locked shape: the width stays, the height
  // follows.
  if (rect_ok) {
    if (const double aspect = WindowAspect(hwnd); aspect > 0) {
      int fw, fh;
      FrameSize(hwnd, &fw, &fh);
      const int want = t + fh + static_cast<int>((r - l - fw) / aspect + 0.5);
      if (want != b) {
        fprintf(stderr, "[window] saved size %dx%d brought to the aspect lock: height %d\n", r - l, b - t, want - t);
        rc.bottom = want;
      }
    }
  }
  if (rect_ok || maxi) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof wp;
    if (GetWindowPlacement(hwnd, &wp)) {
      if (rect_ok) wp.rcNormalPosition = rc;
      wp.showCmd = maxi ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
      SetWindowPlacement(hwnd, &wp);
    }
  }
  if (full) {
    // Remember the windowed placement for the next save, as F11 does, then go fullscreen.
    WINDOWPLACEMENT wp{};
    wp.length = sizeof wp;
    if (GetWindowPlacement(hwnd, &wp)) {
      pre_full_[0] = wp.rcNormalPosition.left;
      pre_full_[1] = wp.rcNormalPosition.top;
      pre_full_[2] = wp.rcNormalPosition.right;
      pre_full_[3] = wp.rcNormalPosition.bottom;
      pre_full_[4] = wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0;
      have_pre_full_ = true;
    }
    SDL_SetWindowFullscreen(static_cast<SDL_Window*>(window_), SDL_WINDOW_FULLSCREEN_DESKTOP);
  }
  fprintf(stderr, "[window] state restored from %s: %s%s%s\n", path, full ? "fullscreen" : "windowed",
          maxi ? ", maximized" : "", rect_ok ? "" : " (saved rectangle not used: off every monitor)");
#endif
}

void Window::Close() {
  SaveWindowState();
  if (context_) {
    SDL_GL_DeleteContext(static_cast<SDL_GLContext>(context_));
    context_ = nullptr;
  }
  if (window_) {
    SDL_DestroyWindow(static_cast<SDL_Window*>(window_));
    window_ = nullptr;
    SDL_Quit();
  }
}

bool Window::TakeResized() {
  bool was = resized_;
  resized_ = false;
  return was;
}

bool Window::Apply(const std::string& action) {
  SDL_Window* const w = static_cast<SDL_Window*>(window_);
  if (!w) return false;
  int cw = 0, ch = 0;
  int notches = 0, wx = 0, wy = 0;
  if (action == "esc") {  // an Escape press, the same path as the real key (test runs)
    ++back_requests_;
    fprintf(stderr, "[window] +%.1fs script: escape\n", ShimSecondsSinceLaunch());
    return true;
  }
  // "wheel=N@XxY" (an x, not a comma: the script separates its steps with commas).
  if (sscanf(action.c_str(), "wheel=%d@%dx%d", &notches, &wx, &wy) == 3) {
    // Wheel notches at a point, as if the mouse were there (test runs; local 2026-11-30). Same path as a real
    // wheel: a pinch in the town, a drag elsewhere.
    SDL_Event ev{};
    ev.type = SDL_MOUSEWHEEL;
    ev.wheel.y = notches;
    const bool over_list = wheel_zoom_ && InScrollArea(wx, wy);
    if (wheel_zoom_ && !over_list) {
      if ((notches > 0 && zoom_limit_ > 0) || (notches < 0 && zoom_limit_ < 0)) {
        fprintf(stderr, "[window] +%.1fs script: wheel %d dropped, the zoom is at its %s limit\n",
                ShimSecondsSinceLaunch(), notches, notches > 0 ? "zoom-in" : "zoom-out");
        return true;
      }
      const char* p = getenv("ARC_WHEEL_PINCH");
      if (!(p && *p == '1')) {
        zoom_notches_ += notches;
      } else {
        if (!pinch_active_ && pinch_pending_ == 0) { pinch_cx_ = wx; pinch_cy_ = wy; }
        pinch_pending_ += notches * kPinchNotch;
      }
    } else if (wheel_store_) {
      store_notches_ += notches;
      store_wheel_x_ = wx;
    } else {
      list_notches_ += notches;
      list_wheel_x_ = wx;
      list_wheel_y_ = wy;
    }
    fprintf(stderr, "[window] +%.1fs script: wheel %d at %d,%d (%s)\n", ShimSecondsSinceLaunch(), notches, wx, wy,
            wheel_zoom_ && !over_list ? "zoom" : (wheel_store_ ? "store" : "scroll"));
    return true;
  }
  const char* hidden = getenv("ARC_HIDDEN_WINDOW");
  if ((action == "maximize" || action == "restore") && hidden && *hidden && *hidden != '0') {
    // Windows maximizes onto a real monitor, which would put a hidden test window on the user's screen.
    fprintf(stderr, "[window] script: %s refused in a hidden run (use size=WxH)\n", action.c_str());
    return true;
  }
  if (action == "maximize") SDL_MaximizeWindow(w);
  else if (action == "restore") SDL_RestoreWindow(w);
  else if (action == "minimize") SDL_MinimizeWindow(w);
  else if (sscanf(action.c_str(), "size=%dx%d", &cw, &ch) == 2 && cw > 0 && ch > 0) SDL_SetWindowSize(w, cw, ch);
  else return false;
  fprintf(stderr, "[window] +%.1fs script: %s\n", ShimSecondsSinceLaunch(), action.c_str());
  fflush(stderr);
  return true;
}

std::string Window::Describe() const {
  if (!context_) return "no context";
  int major = 0, minor = 0, profile = 0;
  SDL_GL_GetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, &major);
  SDL_GL_GetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, &minor);
  SDL_GL_GetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, &profile);
  const char* kind = profile == SDL_GL_CONTEXT_PROFILE_ES     ? "ES"
                     : profile == SDL_GL_CONTEXT_PROFILE_CORE ? "core"
                                                              : "compatibility";
  return "GL " + std::to_string(major) + "." + std::to_string(minor) + " " +
         kind;
}

#else  // no SDL2

Window::~Window() = default;
bool Window::Open(const char*, int, int, std::string* err, int, int) {
  if (err) *err = "built without SDL2";
  return false;
}
bool Window::MakeCurrent(std::string* err) {
  if (err) *err = "built without SDL2";
  return false;
}
bool Window::IsCurrent() const { return false; }
void Window::ReleaseCurrent() {}
bool Window::PumpEvents() { return false; }
bool Window::NextPointer(Pointer*) { return false; }
void Window::Present() {}
void Window::DrawVideo(const void*, int, int, bool) {}
void Window::Close() {}
void Window::PanKeys(int* dx, int* dy) const { *dx = *dy = 0; }
bool Window::MouseOver(int*, int*) const { return false; }
bool Window::TakeResized() { return false; }
bool Window::Apply(const std::string&) { return false; }
std::string Window::Describe() const { return "built without SDL2"; }

#endif

}  // namespace arc

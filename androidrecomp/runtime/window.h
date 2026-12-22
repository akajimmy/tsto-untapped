// The desktop stand-in for Android's GLSurfaceView.
//
// On Android, Java owns the window and the EGL context and calls into the
// engine; the engine imports no `egl*` symbol at all. That division is what
// makes this straightforward: the host creates a window and a GL context, and
// the engine only ever issues GL calls into whatever is current.
//
// Creating the context before loading the engine is not incidental ordering.
// The engine's 50 GL imports bind through `SDL_GL_GetProcAddress`, which needs
// a current context to answer, so the window has to exist first -- exactly as
// it does on Android.
#pragma once

#include <array>
#include <deque>
#include <string>
#include <vector>

namespace arc {

class Window {
 public:
  ~Window();

  // `major`/`minor` request a particular GL version; 0 takes whatever the
  // driver offers, which has been GL 2.1 in practice. That default suits an
  // engine with a fixed-function GLESv1_CM tail, and is old for one written
  // against GLES2/GL3 -- so which to ask for is a property of the title, not
  // of the kit, and the caller decides.
  bool Open(const char* title, int width, int height, std::string* err,
            int major = 0, int minor = 0);

  // A touch, in the terms the engine's JNI bridge already speaks. A mouse is
  // a single finger that is only ever down or up, so `id` is always 0 and a
  // move with no button held is not reported at all -- Android has no hover.
  struct Pointer {
    enum Kind { Down, Move, Up } kind;
    int x, y;        // where it is now
    int from_x, from_y;  // where it was, which `pointerMoved` also wants
    int id = 0;      // finger index (local, 2026-11-30): 1 is the second finger of a wheel pinch
    bool mouse = false;  // from the real mouse button (local, 2026-12-02), not a wheel drag or pinch
    bool right = false;  // from the right mouse button (local, 2026-12-02: right drag pans the town, ARC_MOUSE_UI)
  };

  // Wheel mode (local, 2026-11-30): true = a notch is a two-finger pinch (zoom), for the town view; false = a
  // notch is a vertical drag (scroll), for menus with lists. The host sets it each frame from the open menus.
  void SetWheelZoom(bool zoom) { wheel_zoom_ = zoom; }
  // The friends map (local, 2026-12-22, Nick: "mouse wheel scrolls left and right on this screen"): its towns stand
  // in a row, so a notch there is a drag across the window, not down it. Read when a drag starts.
  void SetWheelSideways(bool sideways) { wheel_sideways_ = sideways; }
  // Where the town zoom stands (local, 2026-11-30): -1 at its zoom-out limit, +1 at its zoom-in limit, 0
  // between. Wheel notches towards a limit the zoom is already at are dropped, and a pinch in progress stops
  // there: past the limit the game would take the two fingers' moves as a pan.
  void SetZoomLimit(int at) { zoom_limit_ = at; }
  // Screen areas (x0, y0, x1, y1, window pixels) where the wheel scrolls even in the town (local, 2026-12-02, Nick:
  // the task list and a character's job list must scroll): the host passes them each frame from the open panels.
  void SetWheelScrollAreas(const std::vector<std::array<int, 4>>& areas) { scroll_areas_ = areas; }
  bool InScrollArea(int x, int y) const {
    for (const auto& a : scroll_areas_)
      if (x >= a[0] && x < a[2] && y >= a[1] && y < a[3]) return true;
    return false;
  }
  // WASD (and the arrow keys) held right now, for panning the town (local, 2026-12-02): dx -1 left / +1 right,
  // dy -1 up / +1 down. Nothing while text entry is on or the window is not focused.
  void PanKeys(int* dx, int* dy) const;
  // Escape presses since the last call, each to be sent to the game as Android's Back key.
  int TakeBackRequests() { const int n = back_requests_; back_requests_ = 0; return n; }
  // Wheel notches in town since the last call (+ = zoom in), for the host to apply to the camera's zoom.
  int TakeZoomNotches() { const int n = zoom_notches_; zoom_notches_ = 0; return n; }
  // The store is open: wheel notches are kept for the host (+ = away from the user) instead of a drag.
  void SetWheelStore(bool store) { wheel_store_ = store; }
  int TakeStoreNotches() { const int n = store_notches_; store_notches_ = 0; return n; }
  int StoreWheelX() const { return store_wheel_x_; }  // where the mouse was for them, across the window
  // Notches over a list (+ = away from the user) and where the mouse was: the host moves the list under it itself, and
  // hands them back (DragForWheel) when there is none there it knows (local, 2026-12-16).
  int TakeListNotches(int* x, int* y) {
    const int n = list_notches_;
    list_notches_ = 0;
    *x = list_wheel_x_;
    *y = list_wheel_y_;
    return n;
  }
  void DragForWheel(int notches, int x, int y);

  // Where the mouse is over the window, in its pixels; false when it is elsewhere (a list row lights up under it).
  bool MouseOver(int* x, int* y) const;

  // Text entry (local, 2026-12-01): the game asked for its keyboard. Typed characters, Backspace and Ctrl+V go into
  // the text; Enter ends entry, Escape ends it too (and is not sent as Back while typing). The host reads the text
  // after each change and hands it to the game.
  void StartTextEntry(const std::string& initial);
  bool TextEntryActive() const { return text_active_; }
  bool TakeTextChanged(std::string* text) {
    if (!text_changed_) return false;
    text_changed_ = false;
    *text = text_;
    return true;
  }
  bool TakeTextEnded() { const bool e = text_ended_; text_ended_ = false; return e; }
  // The game's picker (local, 2026-12-11; CODE-MAP "Text entry"): a small Windows dialog over the game with the
  // picker's title, its choices in a list (mouse, arrow keys, typing jumps to a choice) and OK, standing in for
  // Android's NumberPicker dialog. OK, Enter or a double click choose; Escape or the close box keep the selected
  // one too, as Android's cancel does. The game window takes no input while it is open. A hidden test window gets
  // no dialog: a test step answers with PickerAnswer. TakePickerDone gives the chosen index once.
  void StartPicker(const std::string& title, const std::vector<std::string>& choices, int chosen);
  bool PickerOpen() const { return picker_open_; }
  void PickerAnswer(int index);
  bool TakePickerDone(int* index) {
    if (!picker_done_) return false;
    picker_done_ = false;
    *index = picker_result_;
    return true;
  }
  // For test scripts: text arriving as if typed, and Enter.
  void TypeText(const std::string& s) {
    if (!text_active_) return;
    text_ += s;
    text_changed_ = true;
  }
  void TypeEnter() { EndTextEntry(); }

  // Drains the event queue. Returns false once the user has asked to close,
  // which is the host's cue to call the engine's destroy path.
  bool PumpEvents();

  // One queued touch, oldest first. False when there are none left.
  bool NextPointer(Pointer* out);
  // A scripted mouse button event (test tooling, local 2026-12-02): queued exactly as a real mouse's would be.
  void InjectMouse(Pointer::Kind kind, int x, int y, bool right = false) {
    if (kind == Pointer::Down && text_active_) EndTextEntry();  // as a real click does (PumpEvents)
    pointers_.push_back({kind, x, y, inject_x_, inject_y_, 0, true, right});
    inject_x_ = x;
    inject_y_ = y;
  }

  void Present();
  // A cutscene video frame (BGRX, top row first, w * 4 bytes a row) drawn over the game's frame, fitted to the
  // window on black (local, 2026-12-02; runtime\video.h). fresh: the pixels changed since the last call.
  void DrawVideo(const void* bgrx, int w, int h, bool fresh);
  void Close();
  // Takes the window off the screen without destroying it or its GL context (local, 2026-11-30): the game
  // keeps running for a few seconds after the user closes it, to send its last save.
  void Hide();

  // Hand the context to the calling thread, and give it up again.
  //
  // A GL context belongs to one thread at a time, and the guest runs on a
  // thread of its own -- it needs a stack far larger than a default one. So
  // without this the engine's GL calls have no context to act on, and that
  // does not fail loudly: `glGetString` answers null and the engine calls
  // `strlen` on the result. Release on the thread that holds it before taking
  // it on another.
  bool MakeCurrent(std::string* err);
  bool IsCurrent() const;  // the GL context is current on the calling thread
  void ReleaseCurrent();

  int width() const { return width_; }
  int height() const { return height_; }

  // True when the drawable was resized since the last call, so the host knows
  // to forward it to OGLESResize.
  bool TakeResized();

  // One scripted window action, for tests that reproduce what a player does to the window (local,
  // 2026-11-30): "maximize", "restore", "minimize", "size=WxH". False if the action is not known.
  bool Apply(const std::string& action);

  // Human-readable description of the context we actually got.
  std::string Describe() const;

 private:
  // Window memory (local, 2026-12-01, Nick: F11 fullscreen was forgotten at the next start): ARC_WINDOW_STATE names
  // a file holding fullscreen, maximized and the normal window rectangle, read at Open and written at Hide/Close.
  // Never for a hidden test window. Windows only.
  void LoadWindowState();
  void SaveWindowState();
  bool state_saved_ = false;
  bool have_pre_full_ = false;    // the placement from just before F11 went fullscreen
  int pre_full_[5] = {0, 0, 0, 0, 0};  // left, top, right, bottom, maximized

  void* window_ = nullptr;
  void* context_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  bool resized_ = false;
  std::deque<Pointer> pointers_;
  int inject_x_ = 0, inject_y_ = 0;
  int last_x_ = 0, last_y_ = 0;
  bool down_ = false;
  bool down_right_ = false;  // the held button is the right one (local, 2026-12-02); one button at a time

  // A wheel notch, turned into a drag.
  //
  // The engine has no scroll event, because Android does not send it one: a
  // list longer than the screen -- a character's task list, a store category
  // -- is moved by dragging it, and down/move/up is the only vocabulary
  // available. So a notch is translated into that gesture, and it has to be
  // spread across frames: the host drains this queue completely every frame,
  // so a whole gesture pushed at once arrives as a press and a release at the
  // same point, which the engine reads as a tap on whatever was under the
  // cursor. Selecting a task is the opposite of scrolling past it.
  //
  // Pixels rather than steps, so notches arriving faster than the drag plays
  // out lengthen it instead of being dropped.
  int wheel_pending_ = 0;  // signed pixels still to drag
  int wheel_x_ = 0, wheel_y_ = 0;
  bool wheel_active_ = false;  // a synthetic finger is currently down
  bool wheel_sideways_ = false;  // the host's wish for the next drag (SetWheelSideways)
  bool wheel_across_ = false;    // the drag in progress moves across the window

  // A wheel notch in the town, turned into a pinch (local, 2026-11-30). The game zooms with two fingers, and
  // its touch queue keeps a finger index (App::PointerPressed 0x13c9a70 queues {kind, x, y, id}), so two
  // synthetic fingers either side of the cursor are moved apart (wheel away: zoom in) or together (zoom out)
  // across a few frames, then lifted -- spread out for the same reason as the drag above.
  bool wheel_zoom_ = false;
  int zoom_limit_ = 0;
  std::vector<std::array<int, 4>> scroll_areas_;
  int back_requests_ = 0;
  int zoom_notches_ = 0;
  bool wheel_store_ = false;
  int store_notches_ = 0;
  int store_wheel_x_ = 0;
  int list_notches_ = 0, list_wheel_x_ = 0, list_wheel_y_ = 0;
  int pinch_pending_ = 0;     // signed pixels of half-spread still to apply
  bool pinch_active_ = false;
  int pinch_cx_ = 0, pinch_cy_ = 0, pinch_half_ = 0;
  void EndPinch();
  bool text_active_ = false, text_changed_ = false, text_ended_ = false;
  bool picker_open_ = false, picker_done_ = false;
  int picker_result_ = 0;
  void* picker_hwnd_ = nullptr;
  void FinishPicker(int index);
  friend struct PickerAccess;
  std::string text_;
  void EndTextEntry();
};

}  // namespace arc

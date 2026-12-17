// Resolves the engine's Android imports against the host.
//
// Three layers, in order:
//   1. Explicit implementations -- Android-only entry points that no host
//      runtime can provide, and library bindings we link ourselves.
//   2. Name aliases -- the same function under a different name on this host
//      (POSIX `strdup` is `_strdup` in the Microsoft CRT). Only where the
//      signature is genuinely identical; a same-name-different-ABI alias is a
//      crash that looks like a game bug.
//   3. The host C runtime, looked up by name at load time. Most of the 245
//      libc and 15 libm imports are ordinary standard C that the host already
//      has, so binding them by name costs no code per symbol.
//
// Whatever none of the three answers is the hand-written work list, and
// `arc_host` prints it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace arc {

#if defined(_WIN32)
bool TouchReadable(uint64_t first, uint64_t last);  // every byte of first..last can be read (shim_gl.cpp)
void ShimCheckReadGuard();                          // tries it on pages that cannot be read; once at start
#endif

// Host address for an imported symbol, or 0 if nothing here provides it.
uint64_t ShimResolve(const char* name);

// How many symbols layer 1 covers, for the coverage report.
size_t ShimExplicitCount();

// A host function pointer handed to the guest at run time, from `dlsym` or
// `eglGetProcAddress`. Imports are announced to the dispatcher when they bind
// at load time; a pointer produced later has no such moment, and this is it.
// Without it the guest branches straight to host code the dispatcher has never
// heard of, and the branch is reported as going nowhere. Returns the address,
// so it can wrap a return value. Only ever pass a *host* address: registering
// a guest one would have it called as if it were host code.
uint64_t ShimHandOut(uint64_t address, const char* name);

// Threads, semaphores and thread-local keys. Kept in its own file because it
// carries real state rather than forwarding to something the host already has.
uint64_t ShimResolvePthread(const char* name);
size_t ShimPthreadCount();

// POSIX, BSD and locale entry points the host CRT does not export by name.
// The one monotonic clock. Android's SystemClock.uptimeMillis() and
// CLOCK_MONOTONIC are the same clock, and anything that reads one and
// compares against the other -- an HTTP stack timing a connect is the usual
// one -- needs them to still be the same clock here.
uint64_t ShimMonotonicMillis();

// A guest symbol's address, from the images the loader mapped. The shim
// occasionally has to call *into* the guest rather than answer a call out of
// it -- a Java callback the host has to deliver itself, say -- and the entry
// point for that is a guest symbol like any other.
uint64_t ShimGuestSymbol(const char* name);

// Trace a stream being closed, by the path it was opened with. A no-op
// unless ARC_TRACE_FILES is set.
void ShimTraceClose(void* stream);

// A host implementation that must win over a lifted dependency's, or 0.
// Consulted before anything else when an import is bound.
uint64_t ShimOverride(const char* name);

// Stop leaking freed memory, once whatever ARC_LEAK_FREE was covering for
// is behind us. Leaking is affordable for a boot and not for a session:
// measured at about 875 MB a minute during play. Blocks already leaked stay
// leaked -- only frees after this call are honoured.
void ShimStopLeaking();

// Local, 2026-11-30: the game logged "Load Completed" (the town is in). Noted from the JNI log path, read by
// the host to end the leak a set number of frames later (ARC_LEAK_AFTER_LOAD).
void ShimNoteLoadCompleted();
bool ShimLoadCompleted();
// Local, 2026-11-30: every Android log line's text passes through here; counts "Server save Done!" so the
// host can wait for the save that pause() starts (on close) before the process ends.
void ShimNoteLogText(const char* text);
long ShimSavesDone();
// The last "Button Selected: ButtonID:N" the game logged: N in *id, and a count of such lines so far.
long ShimLastButton(int* id);
// posix_memalign bookkeeping and heap accounting (ARC_MEM_STATS), local 2026-11-30.
void ShimNoteAligned(void* p, size_t size);
bool ShimTakeAligned(void* p);
void ShimMemReport(FILE* out);
void ShimGLReport(FILE* out);  // texture traffic counters (shim_gl.cpp)
long ShimSavesStarted();  // "Server save on thread!" -- a save in flight when started > done
// Socket traffic of the game (local, 2026-12-01): bytes sent and received on its sockets (send/recv and read/write
// on a socket fd) and the time of the last such transfer, in ms since launch. "Server save Done!" only means the
// save was handed to the network code; the exit waits on these until the upload has actually gone out and been
// answered.
void ShimNoteNetIo(bool sent, int64_t bytes);
int64_t ShimNetBytesSent();
int64_t ShimNetBytesReceived();
int64_t ShimNetLastIoMs();
int64_t ShimMsSinceLaunch();
void ShimGlDrawCheckReport();  // one line of draw-check totals (the vertex-state check, shim_gl.cpp)
// The game's frame in a target of the port's own (ARC_RENDER_SCALE, shim_gl.cpp): copied down to the window before
// the video, the panel and a screenshot; bound again after the present.
void ShimGlTargetResolve(int window_w, int window_h);
// The graphics card's own memory in MB, 0 when the driver does not say (NVIDIA: all of it; AMD: what is free).
int ShimGlVideoMemoryMb();
// The next picture the game puts on an art atlas page is w x h: the blank copied over its whole place first is cut
// down to a thin edge right of it and below it.
void ShimGlNextAtlasPicture(int w, int h);
// hold: draw straight to the window for now whatever the setting says (a cutscene video is playing).
void ShimGlTargetNext(int window_w, int window_h, bool hold = false);
int64_t ShimLastSaveDoneMs();  // ms since launch of the last "Server save Done!", -1 when none (exit after a fault)
// The same, for the title screen's FrontEndState_TapToContinue (ARC_AUTO_CONTINUE in arc_boot).
void ShimNoteTapToContinue();
bool ShimTapToContinueSeen();
// Text entry (local, 2026-12-01): the game asked Java for its on-screen keyboard (static ScorpioJNI.showKeyboard,
// signature (IIILjava/lang/String;Ljava/lang/String;Ljava/lang/String;II)V; the first string is the field's current
// text). Noted by the JNI layer; the host takes it and opens text entry in the window, then hands each change back
// through the game's native ScorpioJNI.setText, as Android's text field does.
void ShimNoteKeyboardRequest(const char* initial);
bool ShimTakeKeyboardRequest(std::string* initial);
// The game's picker (local, 2026-12-11): static ScorpioJNI.showPicker(String title, String[] choices, int default,
// int width, int height), as on Create Account's Month and Year. Noted by the JNI layer; the host shows the choices
// and answers through the game's native ScorpioJNI.updatePickerSelection(int index), as Android's dialog does.
void ShimNotePickerRequest(const std::string& title, const std::vector<std::string>& choices, int chosen);
bool ShimTakePickerRequest(std::string* title, std::vector<std::string>* choices, int* chosen);
// Storage permission (local, 2026-12-13; Nick: the "portrait of your Springfield" button hung the game): the
// screenshot state asks Java for it (static ScorpioJNI.requestWriteExternalStoragePermission()V, 0x12d5418) after
// Confirm and waits until the native ScorpioJNI.WriteExternalStoragePermissionResult(boolean) answers. Noted by the
// JNI layer; the host answers yes, as a phone that already has the permission does.
void ShimNoteStoragePermissionRequest();
bool ShimTakeStoragePermissionRequest();
// Cutscene videos (local, 2026-12-02): ScorpioJavaUtils.displayVideo(String path, int flags) and
// stopVideoIfPlaying(boolean), noted by the JNI layer for the host's frame loop, which plays the file
// (runtime\video.h) and calls the game's ScorpioJNI.videoCompleteCallback as Android's Java does. flags: 1 the
// player may skip it (tap or Back), 2 Back goes to the game instead.
void ShimNoteVideoRequest(const char* path, int flags);
bool ShimTakeVideoRequest(std::string* path, int* flags);
void ShimNoteVideoStop(bool completed);
bool ShimTakeVideoStop(bool* completed);

// The float-taking and float-returning imports, bound as context-taking
// natives because the integer bridge cannot pass or return an FP register.
uint64_t ShimResolveMath(const char* name);
// OpenAL on XAudio2 (shim_audio.cpp), local 2026-11-30. Context natives; ARC_NO_AUDIO=1 disables.
uint64_t ShimResolveAudio(const char* name);
void ShimAudioMute();  // silence output (window closed, final save running)
// Startup stage tracking (local 2026-11-30): frame numbers from the host, state changes from the game's log.
void ShimNoteFrame(long frame);
long ShimFrameNumber();  // the frame the host last reported
// Free watch: log the call chain when the guest frees this block (each reported once, with the tag given here).
void ShimWatchFree(uint64_t addr, uint64_t tag = 0);
// The same, but only a free of exactly this address counts, and nothing is logged (ShimFreedAt still answers).
void ShimWatchFreeExact(uint64_t addr, uint64_t tag = 0);
void ShimUnwatchFree(uint64_t addr);  // disarm a block that was not freed
// The frame a watched block was freed at, or -1 if it has not been (or was never watched).
long ShimFreedAt(uint64_t addr);
void ShimNoteStage(const char* to, const char* from);
void ShimCurrentStage(char* out, size_t n);
double ShimSecondsSinceLaunch();
// The current GL surface size, set by the host on every resize and answered to the game's width/height Java
// fields (jni_env.cpp). generation counts the changes; 0 means never set (launch values apply).
void ShimSetScreenSize(int w, int h);
void ShimScreenSize(int* w, int* h, long* generation);
// One progress line to the launching console when ARC_STAGE_CONSOLE is set, prefixed with seconds since launch.
void ShimConsoleLine(const char* fmt, ...);
void ShimAudioReport(FILE* out);  // per-source gain / voice volume / state, for telemetry

uint64_t ShimResolvePosix(const char* name);
// The host stream behind a guest FILE* (the guest's standard streams map to stderr / stdin).
FILE* ShimHostStream(void* stream);
size_t ShimPosixCount();

// Functions taking the guest's own va_list, which is a structure with
// separate register save areas rather than the host's flat pointer.
uint64_t ShimResolveVarargs(const char* name);

// Announces the variadic handlers to the dispatcher. Call once at startup.
void ShimRegisterVarargs();

// One integer-class argument out of a guest va_list, advancing the caller's
// own cursor. Copy the guest's va_list into a buffer of ShimVaListSize() bytes
// and walk that: a Java method called through Call*MethodV receives its
// arguments this way.
uint64_t ShimVaNextInt(void* cursor);
double ShimVaNextDouble(void* cursor);  // local, 2026-11-30
size_t ShimVaListSize();

// GL entry points, asked of the GL driver by name. Answers only once a context
// is current, which is why the window is opened before the engine is loaded.
uint64_t ShimResolveGL(const char* name);

// The GL calls that take a float by value need the guest context to find it,
// so the dispatcher has to know them as context natives before the first one
// is reached. Called once, beside ShimRegisterVarargs.
void ShimRegisterGL();

// zlib, whose z_stream is a different size on this host than in the guest --
// see shim_zlib.cpp. Bound before the by-name table, which would forward
// straight through.
uint64_t ShimResolveZlib(const char* name);

// Entropy, from the same source the /dev/urandom stand-in uses. The syscall
// shim needs it: a TLS stack that cannot find getrandom as a symbol asks for
// it by number instead.
void ShimFillRandom(void* buf, size_t n);
// A guest path opened as the game's own fopen would (shim_file.cpp).
FILE* ShimFopenGuest(const char* path, const char* mode);
// The town portrait (local, 2026-12-13): Java's ScorpioOGLESRenderer.TakeScreenShot(String path) saves the frame just
// drawn as a PNG at that path; the game draws one camera tile per frame, calls it, and stitches the files on a thread
// of its own with its libpng. Reads the current framebuffer (the viewport's size) and writes an RGBA PNG; false when
// nothing could be written.
bool ShimSaveFramePng(const char* guest_path);
// The frame being drawn as the driver holds it (shim_gl.cpp): real viewport and readback, so the whole Smooth Edges
// target rather than the game's window-sized view of it. RGBA, bottom row first.
bool ShimGlReadFrame(std::vector<unsigned char>* rgba, int* w, int* h);
// The portrait's Save (local, 2026-12-13): static ScorpioJNI.shareImage(String path) hands the finished picture to
// Android's share sheet, and the game waits for the native ScorpioJNI.ShareImageActivityResult(int) (1 runs its
// success tip). Noted by the JNI layer; the host copies the picture to a folder and answers.
void ShimNoteShareImage(const char* guest_path);
bool ShimTakeShareImage(std::string* guest_path);

// Winsock's last error, translated into errno using the guest libc's numbers
// rather than the CRT's, and returned. Every socket call that can fail has to
// go through this: the guest tests errno against Linux constants, and the two
// disagree exactly where it matters most (EINPROGRESS is 115 there, 112 here).
int ShimNetErrno();

// The Android asset manager, over an ordinary directory. Claimed only once a
// root is set, so that an unconfigured host leaves the names on the
// outstanding-import list rather than opening nothing.
uint64_t ShimResolveAsset(const char* name);
size_t ShimAssetCount();
void ShimSetAssetRoot(const char* path);
const char* ShimAssetRoot();

// File I/O, directories and memory mapping, at Bionic's struct layouts.
uint64_t ShimResolveFile(const char* name);
size_t ShimFileCount();

// Sockets, dynamic linking, process and system.
uint64_t ShimResolveSys(const char* name);
// POSIX regcomp on std::regex (shim_sys.cpp); shim_varargs.cpp's RegcompCtx decides which callers get it.
int ShimRegcomp(void* preg, const char* pattern, int cflags);
size_t ShimSysCount();

// Makes a loaded image visible to dlsym and dl_iterate_phdr. Call it for every
// image the host maps, or guest exception unwinding will not find .eh_frame.
class ElfImage;
void ShimRegisterImage(const ElfImage* image);

}  // namespace arc

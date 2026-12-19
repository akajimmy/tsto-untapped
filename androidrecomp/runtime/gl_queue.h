// The graphics calls on a thread of their own (2026-12-17). See gl_queue.cpp.
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>

#include "arm64_context.h"

namespace arc {

// The address the game gets for a GL function: the function itself, or a small one of ours that queues the call.
uint64_t GlQueueWrap(const char* name, uint64_t real);
// For the functions that take the game's registers (a float by value). True: queued, the caller is done.
bool GlQueueCtx(ArcCtxFn fn, Arm64Ctx* c);

// The next atlas picture's size (ShimGlNextAtlasPicture), for how much of the blank under it is copied.
void GlQueueNextPicture(int w, int h);

// Starts the thread; it takes the context with make_current when it first needs it. The context must be free.
void GlQueueStart(std::function<void()> make_current);
bool GlQueueOn();    // the thread runs and owns the context
bool GlQueueHere();  // the caller is that thread

// Runs fn where the context is, after everything queued before it, and waits. Without the thread: just calls it.
void GlRun(const std::function<void()>& fn);
// The end of a frame: queued without waiting, but never more than one such frame outstanding.
void GlPostFrame(std::function<void()> fn);

// The host borrows the context (a cutscene video is drawn on the main thread): release runs on the GL thread once the
// queue is empty; until GlTakeBack the GL functions run where they are called.
void GlLend(const std::function<void()>& release);
void GlTakeBack();

// How the calling thread waits for a Windows event; the main thread must go on handling window messages.
void GlQueueWaitWith(void (*wait)(void* event));

void GlQueueReport(FILE* out);

// A fault on the GL thread (2026-12-18). Before the thread existed the driver's calls ran inside the host's guard
// around a call into the game; on their own thread a fault ended the process with no report and no wait for a
// save. filter gets the EXCEPTION_POINTERS and returns what an __except filter returns; then runs after it and
// should not return.
void GlQueueOnFault(int (*filter)(void* exception_pointers), void (*then)());

}  // namespace arc

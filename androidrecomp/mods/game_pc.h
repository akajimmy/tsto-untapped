// game_pc.h -- the PC port's side of game.h: what arc_boot gives the mod layer at start-up (local, 2026-12-02).
// Only the host includes this; mods include game.h.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>

#include "game.h"

struct Arm64Ctx;

namespace game::pc {

// A guest call made from the host's frame loop: the host's own guarded call on its guest thread (fault recovery,
// fault report). Returns false when the call faulted.
using FrameCaller = std::function<bool(uint64_t address, const Regs& regs, Result* out)>;

// Before any mod is installed: where the library is, how to test memory, how to call the game from the frame loop.
void Bind(uint64_t image_base, bool (*readable)(const void* at, size_t n), FrameCaller frame_caller);

// For the host's FrameCaller: put a call's arguments into a context, and read its results back.
void FillRegs(Arm64Ctx* c, const Regs& regs);
void TakeResult(const Arm64Ctx* c, Result* out);

// Start-up self-check (2026-12-04). Hook refuses an address that is not a function start in the generated code
// and a second hook on one address; HookErrors is how many it refused. ReportHooks lists how often each hook
// ran (ARC_HOOK_REPORT=1 prints it at exit).
int HookCount();
int HookErrors();
void ReportHooks(FILE* out);

}  // namespace game::pc

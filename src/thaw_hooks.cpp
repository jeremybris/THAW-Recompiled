// thaw - ReXGlue Recompiled Project

#include "generated/default/thaw_funcs.h"

#include <rex/ppc/hook.h>

#include <atomic>
#include <chrono>
#include <thread>

#include <immintrin.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cctype>
#include <cstdlib>
#include <shared_mutex>
#include <string_view>

#include "thaw_aspect.h"
#include "thaw_menu.h"
#include "thaw_perf.h"
#include "thaw_settings.h"

// The game's "screen aspect ratio" getter (the value lives at 0x82568080, 16/9 on a widescreen
// video mode). Cameras build their projection from it.
REX_EXTERN(__imp__sub_82179A38);
REX_HOOK_RAW(sub_82179A38) {
  if (const float forced = thaw::ForcedAspect(); forced > 0.0f) {
    ctx.f1.f64 = forced;
    return;
  }
  __imp__sub_82179A38(ctx, base);
}

// The game's XInput calls. The runtime holds its input lock in them and, for some, waits for the
// UI thread, which takes the same lock when an overlay opens or closes: closing the settings menu
// with a pad froze the app. Each call holds the input gate, and the menu opens and closes only
// while no call is inside. See thaw::InputGate.
#define THAW_GATED_INPUT(name)                 REX_EXTERN(__imp__##name);                   REX_HOOK_RAW(name) {                           std::shared_lock gate(thaw::InputGate());     __imp__##name(ctx, base);                  }

THAW_GATED_INPUT(sub_822DBA88)  // XInputGetCapabilities
THAW_GATED_INPUT(sub_822DBA90)  // XInputGetState
THAW_GATED_INPUT(sub_822DBAA0)  // XInputSetState
THAW_GATED_INPUT(sub_822DBAB8)  // XInputGetKeystroke

// The game's blocking movie player, given a name under data\movies\bik such as "movies\ATVI".
// The publisher and studio logo videos at startup are skipped, each the first time only, so a
// later replay from inside the game still plays. The setting thaw.skip_intro turns this off.
REX_EXTERN(__imp__sub_820C1350);
REX_HOOK_RAW(sub_820C1350) {
  const bool keep = !thaw::GetPortSettings().skip_intro.Get();
  static std::atomic<bool> skipped_logo{false};
  static std::atomic<bool> skipped_intro{false};
  if (!keep && ctx.r3.u32 != 0) {
    char name[64] = {};
    for (size_t i = 0; i + 1 < sizeof(name); ++i) {
      const char c = static_cast<char>(REX_LOAD_U8(ctx.r3.u32 + i));
      if (c == 0) {
        break;
      }
      name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    const std::string_view text(name);
    if (text.ends_with("atvi") && !skipped_logo.exchange(true)) {
      return;
    }
    if (text.ends_with("intro") && !skipped_intro.exchange(true)) {
      return;
    }
  }
  __imp__sub_820C1350(ctx, base);
}

// The game's frame swap, which calls VdSwap. Each call is one frame shown.
REX_EXTERN(__imp__sub_822E64C0);
REX_HOOK_RAW(sub_822E64C0) {
  thaw::NoteFrame();
  __imp__sub_822E64C0(ctx, base);
}

// ---- Busy waits ----
//
// On the console each of these loops had a hardware thread to itself. On a PC they kept six cores
// at full load whatever the game was doing, which costs heat and, on a laptop chip, the power the
// graphics part needs. Each now backs off while it has nothing to do.

namespace {

/** Sleeps about a quarter of a millisecond. An ordinary sleep can last a whole timer tick. */
void ShortSleep() {
  // One timer for each thread that waits, for the life of the thread.
  thread_local const HANDLE timer = CreateWaitableTimerExW(
      nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
  LARGE_INTEGER due;
  due.QuadPart = -2500;  // In 100 ns units, relative.
  if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
    WaitForSingleObject(timer, INFINITE);
  } else {
    std::this_thread::yield();
  }
}

/**
 * Waits a little inside a polling loop: nothing for the first moments, so work that arrives at once
 * is taken at once, then yields, then sleeps a quarter of a millisecond at a time.
 *
 * @param idle_since When the loop last had work, updated by the caller.
 */
void BackOff(std::chrono::steady_clock::time_point idle_since) {
  const auto idle = std::chrono::steady_clock::now() - idle_since;
  if (idle < std::chrono::microseconds(100)) {
    _mm_pause();
  } else if (idle < std::chrono::microseconds(500)) {
    std::this_thread::yield();
  } else {
    ShortSleep();
  }
}

/** Test aid: THAW_SPIN is a bit mask of waits to leave as the game had them (1 jobs, 2 service). */
int SpinMask() {
  static const int mask = [] {
    const char* text = std::getenv("THAW_SPIN");
    return text ? std::atoi(text) : 0;
  }();
  return mask;
}

}  // namespace

// A job thread's loop. The original spins on the queue head while the queue is empty:
//   for (;;) {
//     while (!queue->head && !queue->quit) {}
//     if (queue->quit) return;
//     lock(queue); job = pop(queue); unlock(queue);
//     while (job) { job->owner = this->id; job->run(job); lock(queue); push(queue->done, job);
//                   job = pop(queue); unlock(queue); }
//   }
// This is the same loop with the empty spin backing off. Offsets are those of the game's structs.
REX_EXTERN(__imp__sub_82088548);
REX_HOOK_RAW(sub_82088548) {
  if (SpinMask() & 1) {
    __imp__sub_82088548(ctx, base);
    return;
  }
  const rex::u32 self = ctx.r3.u32;
  const rex::u32 saved_r1 = ctx.r1.u32;
  ctx.r1.u32 = saved_r1 - 112;  // The frame the original makes, for the calls below.

  const auto queue = [&] { return REX_LOAD_U32(self + 8); };
  const auto job = [&] { return REX_LOAD_U32(self + 16); };
  const auto lock = [&] {
    ctx.r3.u64 = REX_LOAD_U32(queue() + 24);
    ctx.r4.s64 = -1;
    sub_822DA110(ctx, base);
  };
  // Takes the queue's first job into self->job. The queue is locked.
  const auto pop_and_unlock = [&] {
    const rex::u32 q = queue();
    REX_STORE_U32(self + 16, REX_LOAD_U32(q + 20));
    if (job() != 0) {
      REX_STORE_U32(q + 20, REX_LOAD_U32(job() + 40));
    }
    ctx.r3.u64 = REX_LOAD_U32(queue() + 24);
    sub_822DA118(ctx, base);
  };

  REX_STORE_U32(self + 16, 0);
  auto idle_since = std::chrono::steady_clock::now();
  for (;;) {
    const rex::u32 q = queue();
    if (REX_LOAD_U32(q + 20) == 0 && REX_LOAD_U8(q + 28) == 0) {
      if (thaw::Stopping()) {
        // While the app closes the runtime ends the game's threads, and it does not finish that
        // with a thread in this loop. Hand over to the game's own loop, which starts from here.
        ctx.r3.u64 = self;
        ctx.r1.u32 = saved_r1;
        __imp__sub_82088548(ctx, base);
        return;
      }
      BackOff(idle_since);
      continue;
    }
    if (REX_LOAD_U8(q + 28) != 0) {
      break;
    }
    lock();
    pop_and_unlock();
    while (job() != 0) {
      REX_STORE_U32(job() + 36, REX_LOAD_U32(self + 4));
      ctx.r3.u64 = job();
      REX_CALL_INDIRECT_FUNC(REX_LOAD_U32(job() + 32));
      lock();
      REX_STORE_U32(job() + 40, REX_LOAD_U32(queue() + 16));
      REX_STORE_U32(queue() + 16, job());
      pop_and_unlock();
    }
    idle_since = std::chrono::steady_clock::now();
  }
  ctx.r1.u32 = saved_r1;
}

// A service thread that polled its stop event with no timeout between updates:
//   do { Update(*0x8275A450); } while (WaitForSingleObject(*0x82522550, 0) != 0); ExitThread();
// The wait now lasts up to a millisecond, so the update still runs about a thousand times a second.
REX_EXTERN(__imp__sub_822D65D8);
REX_HOOK_RAW(sub_822D65D8) {
  if (SpinMask() & 2) {
    __imp__sub_822D65D8(ctx, base);
    return;
  }
  const rex::u32 saved_r1 = ctx.r1.u32;
  ctx.r1.u32 = saved_r1 - 112;
  do {
    ctx.r3.u64 = REX_LOAD_U32(0x8275A450);
    sub_822D5230(ctx, base);
    ctx.r4.u64 = 1;
    ctx.r3.u64 = REX_LOAD_U32(0x82522550);
    sub_822DA110(ctx, base);
  } while (ctx.r3.u32 != 0);
  sub_822DB758(ctx, base);
  ctx.r1.u32 = saved_r1;
}

// The render thread also spins, in sub_822FB5C8, while it waits for the graphics processor. That one
// is left alone: with a pause there, runs averaged about 30 frames a second against 35 without.

// The game's library call that fetches the result of an asynchronous system call, waiting for it
// when asked to (r3 the call's record, r4 where the result goes, r5 whether to wait):
//   if (record->status == pending) { if (!wait || !record->event) return incomplete;
//                                    WaitForSingleObject(record->event); }
//   return record->status;
// The game's save code uses one record and one event for every storage call. A call the runtime
// finishes at once, such as closing a save, leaves the event set, so the wait of the next call
// returned at once with the status still pending, and the game took that for a failure: the save
// stayed open in the runtime and every later save or load failed. A console clears the event when
// a call starts. Here the wait is repeated until the call has finished.
REX_EXTERN(__imp__sub_822DA878);
REX_HOOK_RAW(sub_822DA878) {
  constexpr rex::u32 kPending = 997;
  const rex::u32 record = ctx.r3.u32;
  const rex::u64 result_out = ctx.r4.u64;
  const rex::u64 wait = ctx.r5.u64;
  if (wait != 0 && record != 0 && REX_LOAD_U32(record + 12) != 0) {
    const rex::u32 saved_r1 = ctx.r1.u32;
    ctx.r1.u32 = saved_r1 - 112;  // A frame for the calls below.
    while (REX_LOAD_U32(record) == kPending && !thaw::Stopping()) {
      ctx.r3.u64 = REX_LOAD_U32(record + 12);
      ctx.r4.s64 = -1;
      sub_822DA110(ctx, base);
      if (ctx.r3.u32 != 0) {
        break;  // The wait failed. The game's code reports that.
      }
      if (REX_LOAD_U32(record) == kPending) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    ctx.r1.u32 = saved_r1;
  }
  ctx.r3.u64 = record;
  ctx.r4.u64 = result_out;
  ctx.r5.u64 = wait;
  __imp__sub_822DA878(ctx, base);
}

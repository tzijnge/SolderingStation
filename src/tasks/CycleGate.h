#pragma once

#include <stdint.h>

// Knows where the scheduler is in the 100 ms measurement cycle, so the tasks
// can keep out of the PWM-off window (pause -> 5 ms -> sample -> resume): the
// scheduler is cooperative, a task runs until it's done, so a task that starts
// shortly before the next pause delays the pause, and one that starts during
// the window delays the sample (and with it the PWM resume).
//
// Every task other than the pause and sample tasks is wrapped in a GatedTask,
// which asks mayStart() with the task's worst-case slice before it starts
// work. The answer is no
// - from the pause timer tick until the sample task has resumed the PWM (the
//   window, see onCycleStart()/onWindowClosed()), and
// - when the slice wouldn't be finished before the next pause timer tick.
// The work that was held back is simply done after the window (all tasks poll
// or count pending notifications, nothing is lost).
//
// The tick count is the SysTick (1 ms) count, advanced by onTick() from the
// same hook that drives the software timers, so it and the timers can't drift
// apart. The callbacks that set the window only store a time stamp and a flag,
// like the other timer callbacks that only notify a task.
class CycleGate
{
public:
  // The measurement cycle's period, the period of the pause timer.
  static constexpr uint32_t PERIOD_MS = 100;

  // A slice starts at an unknown moment within a tick, and the pause timer
  // fires at the start of a tick: one tick on top of the slice's worst case.
  static constexpr uint32_t MARGIN_MS = 1;

  // SysTick interrupt, every millisecond.
  void onTick() { nowMs = nowMs + 1; }

  // The pause timer fired (SysTick interrupt, from its callback): a window
  // opens, and the next one is PERIOD_MS later.
  void onCycleStart()
  {
    cycleStartMs = nowMs;
    windowOpen = true;
  }

  // Called when the pause timer is started: the first cycle starts, without a window yet.
  void begin()
  {
    cycleStartMs = nowMs;
    windowOpen = false;
  }

  // The sample task has resumed the PWM (task context).
  void onWindowClosed() { windowOpen = false; }

  // Milliseconds since the pause timer last fired.
  uint32_t phaseMs() const { return nowMs - cycleStartMs; }

  bool windowIsOpen() const { return windowOpen; }

  // May a slice of at most worstCaseMs start now without getting in the way of
  // the window?
  bool mayStart(uint32_t worstCaseMs) const { return !windowOpen && phaseMs() + worstCaseMs + MARGIN_MS <= PERIOD_MS; }

private:
  volatile uint32_t nowMs = 0;
  volatile uint32_t cycleStartMs = 0;
  volatile bool windowOpen = false;
};

#pragma once

#include <Arduino.h>

// Timing of the measurement cycle, published in the telemetry stream (the
// extra fields of "samples", see rpc/soldering_station.lrpc.yaml) so the PWM-off
// time and what stretches it can be checked on the device (REGRESSION_TESTS.md
// PW-1/PW-2).
//
// Times come from the Cortex-M4 DWT cycle counter (32 bits, wraps after ~35 s
// at 120 MHz, fine for intervals of milliseconds). The notify stamps are taken
// in the timer callbacks (SysTick interrupt), so a "delay" is the time from the
// moment the timer fired to the moment the scheduler gets to the task.

// Which gated task a slice belongs to (CycleProbe::sliceTask, telemetry field
// slice_task).
enum class SliceTask : uint8_t
{
  None,
  Encoder,
  LeftButton,
  MiddleButton,
  RightButton,
  Rpc,
  SetpointDisplay,
  Telemetry,
  Beeper,
  TemperatureDisplay,
  FaultTemperatureDisplay,
  ScreenManager,
};

struct CycleProbe
{
  static void enableCounter()
  {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  }

  static uint32_t cyc() { return DWT->CYCCNT; }

  // Microseconds from an earlier cycle count to a later one (wrap-safe).
  static uint32_t usBetween(uint32_t from, uint32_t to) { return (to - from) / (SystemCoreClock / 1000000u); }

  // Stamped in the timer callbacks (SysTick interrupt).
  volatile uint32_t pauseNotifyCyc = 0;
  volatile uint32_t sampleNotifyCyc = 0;
  // Stamped when the PWM is paused, for the PWM-off time.
  uint32_t pauseStartCyc = 0;

  // Results of the latest cycle.
  uint32_t pauseDelayUs = 0;  // timer fired -> pauseForMeasurement() started
  uint32_t sampleDelayUs = 0; // timer fired -> measureAndResume() started
  uint32_t pwmOffUs = 0;      // pwmOutput.pause() -> end of resume()

  // The longest slice of a gated task since the last telemetry sample, and
  // which task it was.
  uint32_t sliceMaxUs = 0;
  SliceTask sliceTask = SliceTask::None;
  // Slices that took longer than the task's declared budget, since startup:
  // the budget is too small (and the window may have been stretched).
  uint32_t budgetOverruns = 0;

  void recordSlice(SliceTask task, uint32_t us, uint32_t budgetMs)
  {
    if (us > sliceMaxUs)
    {
      sliceMaxUs = us;
      sliceTask = task;
    }
    if (us > budgetMs * 1000u)
    {
      ++budgetOverruns;
    }
  }

  // After the sample that published them.
  void clearSliceMax()
  {
    sliceMaxUs = 0;
    sliceTask = SliceTask::None;
  }
};

inline CycleProbe probe;

#pragma once

#include <array>
#include <cstdint>

#include <LovyanGFX.hpp>
#include <etl/task.h>
#include <lvgl.h>

#include "system/Panic.h"
#include "tasks/TaskPriority.h"

// LVGL on the WIO Terminal: LovyanGFX stays the display driver (ILI9341 init
// on SERCOM7, DMA SPI, backlight) and is the flush backend, LVGL draws the
// screens (see Ui). Also the scheduler task that runs LVGL's timers, which
// render and flush whatever changed.
//
// Rendering and flushing: LVGL renders 20-line strips (RGB565, host byte
// order) into one of two buffers and flush() sends each by DMA while LVGL
// already renders the next strip into the other buffer. The ILI9341 takes
// big-endian RGB565, so flush() byte-swaps the strip and hands LovyanGFX data
// in the panel's own format (swap565_t), which it sends straight from the
// buffer. (With rgb565_t it would convert in the CPU for the whole transfer:
// measured 1.8 ms per strip, no overlap.)
//
// The transfer is done when the SPI peripheral has shifted out the last bit
// (dmaBusy(), the SERCOM TXC flag). LovyanGFX registers an empty DMAC callback
// of its own, so there is no completion interrupt: the next flush call, and
// the last strip of a slice, poll dmaBusy() with a deadline instead. A
// transfer that doesn't finish in time (a 20-line strip takes about 1.7 ms) is
// a fatal error: panic().
//
// A slice of lv_timer_handler() is an ordinary task, it delays the other tasks
// by its length (35 ms on the Main screen, about 70 ms for a full-screen
// redraw, a screen switch) but not the heater PWM-off window, which runs in
// hardware (see MeasurementLoop.h). So keep slices small: the screens only
// change widgets whose value changed (see Ui).
//
// Input: LVGL gets none; the knob and buttons go to the station FSM.
class LvglDisplay : public etl::task
{
public:
  static constexpr int32_t WIDTH = 320;
  static constexpr int32_t HEIGHT = 240;
  static constexpr int32_t BUFFER_LINES = 20;
  static constexpr uint32_t DMA_DEADLINE_US = 5000;

  // What the display cost since the last reading (read-and-clear: take a
  // reading, run the scenario, take the next one).
  struct Stats
  {
    uint32_t sliceMaxUs;   // longest lv_timer_handler() call
    uint32_t dmaWaitMaxUs; // longest wait for a DMA transfer in flush()
    uint32_t heapUsedMax;  // LVGL heap, most used since boot
    uint32_t heapTotal;
  };

  explicit LvglDisplay(lgfx::LGFX_Device &device_) : etl::task(TASK_PRIORITY_DISPLAY), device(device_) {}

  // After device.begin() and setRotation(). Doesn't draw anything yet: the
  // screens are built (Ui::build()) after this.
  void begin()
  {
    lv_init();
    lv_tick_set_cb(tick);
    lv_display_t *display = lv_display_create(WIDTH, HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer1.data(), buffer2.data(), buffer1.size(), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_driver_data(display, this);
  }

  uint32_t task_request_work() const override { return (static_cast<int32_t>(millis() - nextRunMs) >= 0) ? 1u : 0u; }

  void task_process_work() override
  {
    const uint32_t start = micros();
    const uint32_t untilNext = lv_timer_handler();
    const uint32_t elapsed = micros() - start;
    if (elapsed > sliceMaxUs)
    {
      sliceMaxUs = elapsed;
    }
    // LV_NO_TIMER_READY: no timer pending; the refresh timer (every
    // LV_DEF_REFR_PERIOD) is always there, so this is only a safeguard.
    nextRunMs = millis() + ((untilNext < LV_DEF_REFR_PERIOD) ? untilNext : LV_DEF_REFR_PERIOD);
  }

  Stats readStats()
  {
    lv_mem_monitor_t heap;
    lv_mem_monitor(&heap);
    const Stats stats{sliceMaxUs, dmaWaitMaxUs, static_cast<uint32_t>(heap.max_used),
                      static_cast<uint32_t>(heap.total_size)};
    sliceMaxUs = 0;
    dmaWaitMaxUs = 0;
    return stats;
  }

  // For panic(), which draws straight to the display: waits for the strip in
  // flight, if any, and ends its transfer. The state of LVGL itself doesn't
  // matter any more.
  void finishForPanic()
  {
    if (!dmaInFlight)
    {
      return;
    }
    dmaInFlight = false;
    const uint32_t start = micros();
    while (device.dmaBusy() && (micros() - start) < DMA_DEADLINE_US)
    {
    }
    device.waitDMA();
    device.endWrite();
  }

#ifdef LVGL_SELFTEST
  // Test hook (REGRESSION_TESTS.md DI-7, self-test build only): the next flush
  // calls panic() with a strip in flight.
  void panicInNextFlush() { panicNext = true; }
#endif

private:
  static uint32_t tick() { return millis(); }

  static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
  {
    static_cast<LvglDisplay *>(lv_display_get_driver_data(display))->flushStrip(display, area, pixels);
  }

  // Ends the transfer in flight (if any): waits for it, at most DMA_DEADLINE_US.
  void finishDma()
  {
    if (!dmaInFlight)
    {
      return;
    }
    const uint32_t start = micros();
    while (device.dmaBusy())
    {
      if ((micros() - dmaStartUs) > DMA_DEADLINE_US)
      {
        dmaInFlight = false; // panic() must not wait for it again
        panic("Display", "DMA transfer stuck");
      }
    }
    device.waitDMA(); // returns at once: just ends LovyanGFX's own bookkeeping
    device.endWrite();
    dmaInFlight = false;
    const uint32_t waited = micros() - start;
    if (waited > dmaWaitMaxUs)
    {
      dmaWaitMaxUs = waited;
    }
  }

  void flushStrip(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
  {
    finishDma(); // the previous strip, normally done by now
    const int32_t w = area->x2 - area->x1 + 1;
    const int32_t h = area->y2 - area->y1 + 1;
    const uint32_t count = static_cast<uint32_t>(w) * static_cast<uint32_t>(h);
    auto *words = reinterpret_cast<uint32_t *>(pixels);
    for (uint32_t i = 0; i < count / 2; ++i)
    {
      words[i] = __REV16(words[i]);
    }
    if ((count & 1u) != 0)
    {
      auto *halves = reinterpret_cast<uint16_t *>(pixels);
      halves[count - 1] = static_cast<uint16_t>(__REV16(halves[count - 1]));
    }
    device.startWrite();
    device.pushImageDMA(area->x1, area->y1, w, h, reinterpret_cast<const lgfx::swap565_t *>(pixels));
    dmaStartUs = micros();
    dmaInFlight = true;
#ifdef LVGL_SELFTEST
    if (panicNext)
    {
      panicNext = false;
      panic("TEST", "panic with a strip in flight"); // waits for the DMA first
    }
#endif
    // The buffer is free once the next flush has waited for this transfer; the
    // last strip of a slice is waited for here, so nothing is in flight
    // between slices (and no other task finds the display bus busy).
    const bool last = lv_display_flush_is_last(display); // flush_ready() clears it
    lv_display_flush_ready(display);
    if (last)
    {
      finishDma();
    }
  }

  lgfx::LGFX_Device &device;
  // 320 x 20 pixels of RGB565 (12.5 KB each), 4-byte aligned for the DMA.
  alignas(4) std::array<uint8_t, WIDTH * BUFFER_LINES * 2> buffer1{};
  alignas(4) std::array<uint8_t, WIDTH * BUFFER_LINES * 2> buffer2{};
  bool dmaInFlight = false;
  uint32_t dmaStartUs = 0;
#ifdef LVGL_SELFTEST
  bool panicNext = false;
#endif
  uint32_t nextRunMs = 0;
  uint32_t sliceMaxUs = 0;
  uint32_t dmaWaitMaxUs = 0;
};

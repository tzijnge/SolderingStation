// Must come before Arduino.h, which (with the Wio Terminal variant.h it
// pulls in) #defines names that break these headers if parsed afterwards:
// - pin names like D1/D2, used as template parameter names in ETL's
//   ranges.h (pulled in by algorithm.h, and so by nearly every ETL header,
//   from C++17 on);
// - function-like min/max/abs/round macros (defined even for C++ by the
//   Seeed core), which mangle calls to the same-named functions in the
//   standard library and in ETL's to_string/string_stream.
// Parsing them first means the macros don't exist yet, and their include
// guards keep them from being parsed again after they do. main.cpp is the
// only translation unit, so this is the one place that needs it.
//
// The LotusRPC server generated from rpc/soldering_station.lrpc.yaml (see
// tools/lrpc_generate.py) is included here as a whole, rather than the
// standard headers it uses: it calls std::min and friends itself, and
// including it whole keeps working whatever headers a newer LotusRPC uses.
// Its external enums' headers (station/StationStateId.h,
// safety/SafetyMonitor.h) are pulled in here too, so they must stay free of
// Arduino.h.
#include <array>
#include <etl/algorithm.h>
#include <etl/string_stream.h>
#include <soldering_station.hpp>

#include <Arduino.h>
#include <LovyanGFX.hpp>
#include <SparkFun_Qwiic_Twist_Arduino_Library.h>
#include <Wire.h>
#include <etl/callback_timer_interrupt.h>
#include <etl/delegate.h>
#include <etl/function.h>
#include <etl/scheduler.h>

#include "adc/AdcInput.h"
#include "buzzer/Beeper.h"
#include "counter/CounterPwmOutput.h"
#include "display/DrawString.h"
#include "display/MainScreen.h"
#include "display/Screen.h"
#include "display/ScreenManager.h"
#include "rpc/InputService.h"
#include "rpc/RpcServer.h"
#include "rpc/StatusService.h"
#include "rpc/TelemetryService.h"
#include "safety/FaultScreen.h"
#include "safety/SafetyMonitor.h"
#include "station/StationEvents.h"
#include "station/StationFsm.h"
#include "system/Panic.h"
#include "tasks/CycleGate.h"
#include "tasks/CycleProbe.h"
#include "tasks/EncoderTask.h"
#include "tasks/GatedTask.h"
#include "tasks/NotifyTask.h"
#include "temperature/SetpointDisplayTask.h"
#include "temperature/TemperatureController.h"
#include "temperature/TemperatureDisplay.h"
#include "temperature/TemperatureSetpoint.h"
#include "temperature/TipTemperature.h"
#include "temperature/TipTemperatureDisplayTask.h"
#include "watchdog/Watchdog.h"

// LGFX_AUTODETECT (platformio.ini build_flags) configures this for the WIO
// Terminal's exact ILI9341/SERCOM7/backlight setup automatically.
LGFX tft;
TWIST twist;

// This panel is 320x240 in landscape (setRotation(1)). Each row's visual
// bounding box is 54px tall - not the raw 48px font 7 digit height, since
// the degree-C suffix's 'C' is bottom-aligned with the digits (see
// TemperatureDisplay::begin()) and sticks up 6px above the digit top.
// Centering two such rows with equal top margin/gap/bottom margin across
// the 240px height solves 3*M + 2*54 = 240, giving M = 44: margin 44, row
// top at y=50 (44+6, since the row's own visual top is y-6), row bottom at
// 98, another 44px gap, second row top at y=148, bottom at 196, then a
// final 44px margin to the bottom edge.
TemperatureDisplay setpointDisplay(tft, 50, TFT_GREEN); // button/encoder controlled

// Which full screen (Main/Fault) is showing - switched by screenManager
// below, checked by every display task so each only draws on its own
// screen. See display/Screen.h.
ActiveScreen activeScreen;
CounterPwmOutput pwmOutput(BCM23);

// The only place the setpoint's value and its 50..430 clamp live. Not
// driven by PWM directly (contrast with the old Counter this replaces) -
// temperatureController polls it once per ADC measurement cycle instead
// (see measureAndResume below); setpointDisplayTask polls it for the redraw
// (see below).
TemperatureSetpoint setpoint;

// Reports fault conditions each measurement cycle (see measureAndResume
// below); stationFsm latches them.
SafetyMonitor safetyMonitor;

// One beep at startup, two on every latched fault (beepFault, called by
// stationFsm on entering Fault). Steps through each sequence on its own
// one-shot swTimer timer (beeperTimerId, see setup()) - swTimer is only
// declared further down, hence the forward-declared startBeeperTimer().
void startBeeperTimer();
Beeper beeper(WIO_BUZZER, etl::delegate<void(void)>::create<startBeeperTimer>());
auto beepFault = []() { beeper.beep(2); };

// The station's top-level state (Off/On/Fault) - decides what each input
// means and whether the heater may run. See StationFsm.h for the
// transitions.
StationFsm stationFsm(setpoint, safetyMonitor, beepFault);

// Input producers only post events; what they mean is up to stationFsm's
// current state. Each button needs a fixed argument (+-1 step) baked in,
// which a plain bound-member delegate can't express. Like all
// etl::delegate use in this project, they must be named objects with
// program lifetime, never inline lambda literals (see NotifyTask for why).
// EncoderTask itself never sees the StationFsm type.
auto rotate = [](int16_t steps) { stationFsm.receive(StationEvent::Rotate(steps)); };
auto press = []() { stationFsm.receive(StationEvent::Press()); };
auto rotateDown = []() { rotate(-1); };
auto rotateUp = []() { rotate(1); };

EncoderTask encoderTask(twist, BCM21, rotate, press);
#ifdef WATCHDOG_SELFTEST
// Test build only (env:seeed_wio_terminal_wdt_selftest, see REGRESSION_TESTS.md
// WD-1): the left button hangs the program, to check that the watchdog resets
// the board and the heater goes off. The empty asm statement keeps the
// compiler from removing a loop without side effects.
auto hang = []()
{
  while (true)
  {
    __asm__ volatile("");
  }
};
NotifyTask leftButtonTask(hang);
#else
NotifyTask leftButtonTask(rotateDown);
#endif
NotifyTask middleButtonTask(press);
NotifyTask rightButtonTask(rotateUp);

// Polls setpoint rather than observing it - see SetpointDisplayTask and
// TemperatureSetpoint's own comments for why the redraw is decoupled from
// whichever task (a button or the encoder) just changed the value.
SetpointDisplayTask setpointDisplayTask(setpoint, stationFsm, setpointDisplay, activeScreen);

// Raw 12-bit ADC reading (0..4095, VDDANA/3.3V reference - both are this
// board's defaults) on A3/BCM24/40-pin header pin 18, sampled once per
// 100ms cycle (see pauseForMeasurement/measureAndResume below - PWM is
// paused around each sample to keep its switching noise out of the
// reading), converted by tipTemperature into a whole-degree Celsius tip
// temperature (see temperature/TipTemperature.h for the sensor/amplifier/
// ADC math). Not built on a Counter/Setpoint-style class - neither a raw
// ADC sample nor a temperature reading has diff/toggle/clamp semantics, so
// that abstraction doesn't fit here.
//
// temperatureDisplayTask (declared after swTimer below, alongside the
// other tasks) polls tipTemperature and redraws on its own turn in the
// scheduler - deliberately decoupled from onAdcSample() itself, since
// that redraw is a slow (~17ms, see project notes) SPI write and
// measureAndResume() needs pwmOutput.resume() to run right after
// sampling, not after whatever a redraw happens to cost that cycle.
TemperatureDisplay temperatureDisplay(tft, 148, TFT_MAGENTA);
TipTemperature tipTemperature;
AdcInput adcInput(A3);

// Turns (setpoint, tipTemperature) into a PWM duty each measurement cycle
// (see measureAndResume below) via br3ttb/Arduino-PID-Library - see
// TemperatureController.h for the on/off handling and why compute()'s
// 100ms cadence matters. Kp/Ki/Kd are placeholders: this project has no
// characterized plant model (heater wattage, thermal mass, sensor lag), so
// these need on-device tuning. Full power heats the tip at ~70-75 degrees/s
// (measured: 50 -> 350 in under 5s), i.e. ~7 degrees per 100ms sample, so overshoot is dominated by lag (the
// EMA filter in TipTemperature, heat still flowing into the sensor) - a
// small Kd (~1, acting on the measurement's rate of change) is the next
// knob if overshoot needs taming. Kp was lowered from 20 to 10 after
// FILTER_ALPHA went 0.3 -> 0.5: with less filter lag, Kp=20 gave a fast,
// near 0<->255 duty oscillation around the setpoint for a few seconds -
// too much gain for the remaining heater-to-sensor lag. If that persists,
// lower Kd next (it sees more noise with the lighter filter).
TemperatureController temperatureController(setpoint, /*Kp*/ 10.0, /*Ki*/ 2.0, /*Kd*/ 0.5);

// Guards register_timer()/start()/stop() (called from setup(), i.e. normal
// code) against a concurrent SysTick interrupt calling tick() mid-update -
// tick() itself doesn't need guarding since it *is* that interrupt.
struct SysTickGuard
{
  SysTickGuard() { NVIC_DisableIRQ(SysTick_IRQn); }
  ~SysTickGuard() { NVIC_EnableIRQ(SysTick_IRQn); }
};

// A 100ms repeating PWM-pause, a 5ms one-shot ADC measurement, a 100ms
// repeating telemetry sample and a 100ms one-shot beeper step (see
// pauseForMeasurement/measureAndResume/telemetryTask below, and Beeper) -
// this is just where this project's software timers live. tick() is called
// with a 1ms count from sysTickHook() below, so periods registered on this
// are in milliseconds.
etl::callback_timer_interrupt<4, SysTickGuard> swTimer;

// Where the scheduler is in the 100ms cycle: every task but the pause and
// sample tasks stays out of the PWM-off window and doesn't start a slice that
// wouldn't be done before the next pause (see tasks/CycleGate.h and the
// GatedTask wrappers below).
CycleGate cycleGate;

etl::timer::id::type beeperTimerId; // assigned once in setup()
void startBeeperTimer() { swTimer.start(beeperTimerId); }

// pwmOutput switching is a noise source for the ADC reading, so each
// measurement cycle pauses it first: a 100ms repeating timer pauses PWM
// and arms a 5ms one-shot (registered once in setup(), non-repeating,
// just re-started here each cycle) to give the switching noise time to
// settle before the actual sample is taken and PWM resumed.
etl::timer::id::type measureTimerId; // assigned once in setup()

// The duty measureAndResume() applied in the previous cycle - the next
// cycle's sample is the response to it, which is what safetyMonitor's
// thermal runaway check needs. Also reported over RPC (status and
// telemetry services below).
uint8_t appliedDuty = 0;

auto pauseForMeasurement = []()
{
  probe.pauseDelayUs = CycleProbe::usBetween(probe.pauseNotifyCyc, CycleProbe::cyc());
  pwmOutput.pause();
  probe.pauseStartCyc = CycleProbe::cyc();
  swTimer.start(measureTimerId);
};
auto measureAndResume = []()
{
  probe.sampleDelayUs = CycleProbe::usBetween(probe.sampleNotifyCyc, CycleProbe::cyc());
  adcInput.sample();
  SafetyMonitor::Fault fault = safetyMonitor.check(tipTemperature.value(), appliedDuty);
  if (fault != SafetyMonitor::Fault::None)
  {
    stationFsm.receive(StationEvent::FaultDetected(fault));
  }
  // compute() still runs while not On: it returns 0 and drops the PID to
  // MANUAL, so the integral is re-seeded cleanly once the station is turned
  // back on. The explicit 0 is belt and braces, independent of the
  // controller.
  bool heaterOn = stationFsm.isOn();
  uint8_t duty = temperatureController.compute(tipTemperature.filteredValue(), heaterOn);
  if (!heaterOn)
  {
    duty = 0;
  }
  appliedDuty = duty;
  // Still paused here - onCounterChanged() only updates lastValue without
  // writing to the pin (see CounterPwmOutput::pause()), so the new duty
  // takes effect exactly when resume() un-pauses it below.
  pwmOutput.onCounterChanged(duty);
  pwmOutput.resume();
  probe.pwmOffUs = CycleProbe::usBetween(probe.pauseStartCyc, CycleProbe::cyc());
  // The PWM-off window is over: the other tasks may run again.
  cycleGate.onWindowClosed();
  // The only place the watchdog is fed, and the last statement: it proves the
  // whole measurement cycle (sample, safety check, PID, PWM update) ran to the
  // end. If the program hangs anywhere, the board resets within 512 ms and the
  // heater pin goes low. Never feed it from an interrupt - see Watchdog.h.
  Watchdog::feed();
};

// Remote control and telemetry over the USB serial port with LotusRPC - see
// rpc/soldering_station.lrpc.yaml for the interface and the README for the
// PC tools. The input service calls the same delegates as the real knob and
// buttons (rotate/press above, the button tasks' notify()), so RPC has no
// path to the heater that the knob doesn't have.
auto notifyLeftButton = etl::delegate<void(void)>::create<NotifyTask, &NotifyTask::notify>(leftButtonTask);
auto notifyMiddleButton = etl::delegate<void(void)>::create<NotifyTask, &NotifyTask::notify>(middleButtonTask);
auto notifyRightButton = etl::delegate<void(void)>::create<NotifyTask, &NotifyTask::notify>(rightButtonTask);
InputService inputService(rotate, press, notifyLeftButton, notifyMiddleButton, notifyRightButton);
StatusService statusService(stationFsm, setpoint, tipTemperature, appliedDuty);
TelemetryService telemetryService(Serial, stationFsm, setpoint, tipTemperature, appliedDuty);
RpcServer rpcServer(Serial);

// Telemetry samples go out from a task on their own 100ms timer rather than
// inline in measureAndResume(): Serial writes can block (up to 70ms per
// packet if the PC isn't reading), and measureAndResume() needs
// pwmOutput.resume() to run promptly and predictably every cycle - same
// reasoning as why display redraws are decoupled from it (see
// TipTemperatureDisplayTask).
// The only tasks that are never held back by the cycle gate, and first in
// every scheduler round (TASK_PRIORITY_MEASURE): nothing else is running when
// their timer fires, so the pause and the sample start right away.
NotifyTask pwmPauseTask(pauseForMeasurement, TASK_PRIORITY_MEASURE);
NotifyTask adcSampleTask(measureAndResume, TASK_PRIORITY_MEASURE);
NotifyTask
    telemetryTask(etl::delegate<void(void)>::create<TelemetryService, &TelemetryService::sendSample>(telemetryService));
NotifyTask beeperTask(etl::delegate<void(void)>::create<Beeper, &Beeper::onTimer>(beeper));
TipTemperatureDisplayTask temperatureDisplayTask(tipTemperature, temperatureDisplay, activeScreen, Screen::Main);

// The Fault screen shows the tip temperature too (centered, below the
// warning sign), with its own display/task pair - only one of the two tasks
// draws at a time, depending on activeScreen.
TemperatureDisplay faultTemperatureDisplay(tft, FaultScreen::TEMPERATURE_Y, TFT_WHITE,
                                           TemperatureDisplay::Alignment::Center);
TipTemperatureDisplayTask faultTemperatureDisplayTask(tipTemperature, faultTemperatureDisplay, activeScreen,
                                                      Screen::Fault);

MainScreen mainScreen(tft, setpointDisplay, temperatureDisplay, setpointDisplayTask, temperatureDisplayTask);
FaultScreen faultScreen(tft, faultTemperatureDisplay, faultTemperatureDisplayTask);
ScreenManager screenManager(tft, stationFsm, activeScreen, mainScreen, faultScreen);

// The timer callbacks run in the SysTick interrupt and only notify a task, plus
// the time stamps and the cycle gate's window flag.
auto onPauseTimer = []()
{
  probe.pauseNotifyCyc = CycleProbe::cyc();
  cycleGate.onCycleStart();
  pwmPauseTask.notify();
};
auto onSampleTimer = []()
{
  probe.sampleNotifyCyc = CycleProbe::cyc();
  adcSampleTask.notify();
};

// Worst-case slice of each task, in ms: the longest it runs once it has
// started. A task only starts if its slice is over before the next PWM pause
// (CycleGate::mayStart), so these are what the 100ms cycle is divided by, and
// must be at least what the task really takes. Each slice is timed on the
// device: the longest one since the last telemetry sample is in the telemetry
// (slice_max_us, with slice_task), and a slice over its budget is counted
// (budget_overruns), so a budget that's too small shows up in REGRESSION_TESTS.md
// PW-1/PW-2 instead of silently stretching the window.
//
// Estimates, to be tightened with the measured values:
// - display tasks: a number redraw is ~17 ms (SPI); ScreenManager clears the
//   whole panel (~21 ms) and draws the new screen;
// - EncoderTask: about 8 I2C transactions at 400 kHz;
// - RpcServer: at most 64 bytes and their handlers;
// - telemetry: one 64-byte USB packet. The first write after the PC stopped
//   reading can block for up to 70 ms (see RpcServer::lrpcTransmit), once: the
//   writes after that are dropped at once. That slice is counted as an overrun
//   and accepted, the PC isn't reading so the display and keys can wait.
// - the rest: a handful of function calls.
constexpr uint32_t BUDGET_ENCODER_MS = 8;
constexpr uint32_t BUDGET_BUTTON_MS = 2;
constexpr uint32_t BUDGET_RPC_MS = 5;
constexpr uint32_t BUDGET_NUMBER_REDRAW_MS = 25;
constexpr uint32_t BUDGET_TELEMETRY_MS = 3;
constexpr uint32_t BUDGET_BEEPER_MS = 1;
constexpr uint32_t BUDGET_SCREEN_SWITCH_MS = 50;

GatedTask gatedEncoderTask(encoderTask, cycleGate, SliceTask::Encoder, BUDGET_ENCODER_MS);
GatedTask gatedLeftButtonTask(leftButtonTask, cycleGate, SliceTask::LeftButton, BUDGET_BUTTON_MS);
GatedTask gatedMiddleButtonTask(middleButtonTask, cycleGate, SliceTask::MiddleButton, BUDGET_BUTTON_MS);
GatedTask gatedRightButtonTask(rightButtonTask, cycleGate, SliceTask::RightButton, BUDGET_BUTTON_MS);
GatedTask gatedRpcServer(rpcServer, cycleGate, SliceTask::Rpc, BUDGET_RPC_MS);
GatedTask gatedSetpointDisplayTask(setpointDisplayTask, cycleGate, SliceTask::SetpointDisplay, BUDGET_NUMBER_REDRAW_MS);
GatedTask gatedTelemetryTask(telemetryTask, cycleGate, SliceTask::Telemetry, BUDGET_TELEMETRY_MS);
GatedTask gatedBeeperTask(beeperTask, cycleGate, SliceTask::Beeper, BUDGET_BEEPER_MS);
GatedTask gatedTemperatureDisplayTask(temperatureDisplayTask, cycleGate, SliceTask::TemperatureDisplay,
                                      BUDGET_NUMBER_REDRAW_MS);
GatedTask gatedFaultTemperatureDisplayTask(faultTemperatureDisplayTask, cycleGate, SliceTask::FaultTemperatureDisplay,
                                           BUDGET_NUMBER_REDRAW_MS);
GatedTask gatedScreenManager(screenManager, cycleGate, SliceTask::ScreenManager, BUDGET_SCREEN_SWITCH_MS);

// "Single" (not "multiple"): processes at most one unit of work per task
// per round before moving to the next, so a task whose task_request_work()
// stays true for an extended period (e.g. EncoderTask while the Twist's
// button is held) can't starve the tasks after it in the list. setpoint,
// temperatureController and pwmOutput aren't scheduler tasks at all - each
// update happens synchronously, inline, as part of the producing task's
// task_process_work() call.
//
// Tasks run to completion, so every task except the pause and sample tasks is
// added through its GatedTask wrapper (see above and tasks/CycleGate.h).
etl::scheduler<etl::scheduler_policy_sequential_single, 13> scheduler;

// See system/Panic.h. Runs inside whichever task hit the error and never
// returns to the scheduler, so no other task (display redraws, the
// measurement cycle that would resume PWM) runs again before the reboot.
void panic(etl::string_view title, etl::string_view detail)
{
  // Heater off first, before anything that could itself go wrong. Stopping
  // swTimer as well keeps the PWM-pause/measure timers from even queueing
  // work - not strictly needed (the scheduler never runs again), but it
  // leaves nothing that could touch the PWM pin.
  pwmOutput.pause();
  swTimer.enable(false);
  // With swTimer stopped, a beep in progress would never be turned off.
  analogWrite(WIO_BUZZER, 0);

  // write(data, size) rather than print(): a string_view isn't guaranteed
  // to be NUL-terminated.
  Serial.print("PANIC: ");
  Serial.write(title.data(), title.size());
  Serial.print(": ");
  Serial.write(detail.data(), detail.size());
  Serial.println();

  tft.fillScreen(TFT_BLACK);
  tft.setFont(&fonts::Font4);
  tft.setTextPadding(0);
  tft.setTextColor(TFT_RED, TFT_BLACK);
  tft.setTextDatum(TC_DATUM);
  drawString(tft, title, tft.width() / 2, 40);
  tft.setFont(&fonts::Font2);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  drawString(tft, detail, tft.width() / 2, 100);
  tft.drawString("Press knob to reboot", tft.width() / 2, 180);

  twist.setColor(255, 0, 0);

  // Polled directly (SysTick still runs, so delay()/millis() work): the
  // scheduler that normally drives EncoderTask is gone. The press that
  // triggered this (e.g. an unhandled Press event) may still be held, and
  // the Twist's firmware keeps reporting a held button as pressed (see
  // EncoderTask), so first wait until it's been released for 200ms - else
  // that same press would reboot straight away, before the screen can be
  // read.
  //
  // Both waits feed the watchdog: the heater is off here, so there's nothing
  // to protect, but without it the board would reset after 512 ms, long before
  // anyone could read the screen. A hang while drawing the screen still resets.
  uint32_t releasedSince = millis();
  while (millis() - releasedSince < 200)
  {
    Watchdog::feed();
    if (twist.isPressed())
    {
      releasedSince = millis();
    }
    delay(10);
  }
  while (!twist.isPressed())
  {
    Watchdog::feed();
    delay(10);
  }

  NVIC_SystemReset();
}

// Runs whenever a full scheduler pass finds no task with work. yield() is
// a no-op on this build (USBCON, not TinyUSB - USB is interrupt-driven and
// doesn't need it), kept only in case some future library overrides that
// weak hook. __WFI() sleeps the CPU until the next interrupt (a button
// press, an encoder interrupt, the 1ms SysTick tick, or ...).
void onIdle()
{
  yield();
  __WFI();
}

etl::function_fv<onIdle> idleCallback;

// WIO_KEY_A/B/C are the three top buttons (variant.h). Confirmed on-device:
// left = WIO_KEY_C, middle = WIO_KEY_B, right = WIO_KEY_A.
void onLeftButton() { leftButtonTask.notify(); }
void onMiddleButton() { middleButtonTask.notify(); }
void onRightButton() { rightButtonTask.notify(); }

// Twist's INT pad wired to BCM21 (40-pin header, physical position 40).
void onEncoderInterrupt()
{
  // Intentionally empty: EncoderTask::task_request_work() reads the pin
  // level directly. This callback exists only so the attached interrupt
  // wakes the CPU from __WFI() sleep promptly.
}

// Called from the real SysTick_Handler, before the Arduino core's own
// default handler (see hooks.c) - this is what actually drives swTimer,
// replacing millis()/delay()-based polling for anything this project
// schedules on its own. Returning false lets the default handler still run
// afterward so millis()/micros()/delay() keep working too (cheap to leave
// alone, and some library init code still uses delay() internally), but
// nothing in this project's own logic depends on them anymore.
extern "C" int sysTickHook(void)
{
  cycleGate.onTick();
  swTimer.tick(1);
  return 0;
}

void setup()
{
  // Before anything slow (display, I2C): drive the heater pin low as early as
  // possible. Until here it floats (its pull-down on the controller board
  // keeps the heater off meanwhile).
  pwmOutput.begin();
  pwmOutput.onCounterChanged(0); // defined-off PWM state from boot, matching stationFsm's initial Off state

  // USB CDC: the baud rate is ignored, data goes at USB speed. Carries the
  // RPC traffic (rpcServer) and the panic message.
  Serial.begin(115200);
  rpcServer.registerService(inputService);
  rpcServer.registerService(statusService);
  rpcServer.registerService(telemetryService);

  Wire.begin();
  Wire.setClock(400000); // fast-mode I2C, keeps polling latency low

  tft.begin();
  // LovyanGFX's rotation numbering doesn't match Seeed_GFX's for this panel -
  // its own WIO Terminal autodetect (LGFX_AutoDetect_SAMD51.hpp) calibrates
  // rotation 1 as this board's correct upright landscape orientation.
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  tft.setTextSize(2);
  tft.setCursor(10, 10);

  // Read once, here: shown straight away, before twist.begin() below, which can
  // hang for good on a stuck I2C bus (the cause of a watchdog reset in the
  // first place, if a stuck bus hung the running program) or fail and stop
  // setup() with "Qwiic Twist not found!". Either way the reason for the
  // reset is on the screen. If setup() gets through, the Fault state with the
  // same text takes over at the end (see below).
  const bool watchdogReset = Watchdog::lastResetWasWatchdog();
  if (watchdogReset)
  {
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.println("Program hung (watchdog reset)");
    tft.println();
  }
  tft.setTextColor(TFT_WHITE, TFT_BLACK);

  if (!twist.begin())
  {
    tft.println("Qwiic Twist not found!");
    while (true)
    {
      delay(1000);
    }
  }

  // The Twist library never writes TWIST_ENABLE_INTS (register 0x04,
  // bit0 = encoder interrupt enable, bit1 = button interrupt enable - see
  // enableInterruptEncoderBit/enableInterruptButtonBit in the library's
  // header) - no public method touches it, so it's whatever the module's
  // firmware defaulted to. Force both bits on directly over I2C.
  Wire.beginTransmission(QWIIC_TWIST_ADDR);
  Wire.write(0x04); // TWIST_ENABLE_INTS
  Wire.write(0x03); // bit0 encoder int enable, bit1 button int enable
  Wire.endTransmission();

  // Default firmware waits ~250ms after turning stops before firing the
  // movement interrupt (coalesces rapid turning into one interrupt), which
  // made the display update in laggy bursts. Try to get closer to
  // real-time by minimizing that wait.
  twist.setIntTimeout(0);

  // Buttons pull the pin to GND when pressed, so use the internal
  // pull-up and trigger on the falling edge.
  pinMode(WIO_KEY_A, INPUT_PULLUP);
  pinMode(WIO_KEY_B, INPUT_PULLUP);
  pinMode(WIO_KEY_C, INPUT_PULLUP);

  attachInterrupt(digitalPinToInterrupt(WIO_KEY_A), onRightButton, FALLING);
  attachInterrupt(digitalPinToInterrupt(WIO_KEY_B), onMiddleButton, FALLING);
  attachInterrupt(digitalPinToInterrupt(WIO_KEY_C), onLeftButton, FALLING);

  // Twist's INT line is open-drain, active low - same pull-up/FALLING
  // pattern as the buttons.
  pinMode(BCM21, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BCM21), onEncoderInterrupt, FALLING);

  // Text datum is set explicitly by TemperatureDisplay itself on every draw
  // (TR_DATUM for the number, TL_DATUM for the degree-C suffix), not relied
  // on as ambient state here.
  tft.setFont(&fonts::Font7); // 0-9, ':', '-', '.'
  tft.setTextSize(1);
  // Shared with TemperatureDisplay's suffix positioning - see its header.
  tft.setTextPadding(TemperatureDisplay::NUMBER_PADDING);

  // Before anything can post events to it: the scheduler (and with it every
  // producer - buttons, encoder, measurement cycle) only starts in loop().
  stationFsm.start();
  setpointDisplay.begin(); // draws the static degree-C suffix once

  analogReadResolution(12);   // 0..4095 instead of the default 10-bit 0..1023
  temperatureDisplay.begin(); // draws the static degree-C suffix once
  adcInput.add_observer(
      etl::delegate<void(uint16_t)>::create<TipTemperature, &TipTemperature::onAdcSample>(tipTemperature));
  adcInput.sample(); // seeds tipTemperature; temperatureDisplayTask's first poll draws the initial number

  CycleProbe::enableCounter();

  // Registered but not started - only re-started by pauseForMeasurement,
  // repeating=false so it fires exactly once per arm.
  measureTimerId = swTimer.register_timer(etl::delegate<void(void)>(onSampleTimer), 5U, false);

  etl::timer::id::type pwmPauseTimerId =
      swTimer.register_timer(etl::delegate<void(void)>(onPauseTimer), CycleGate::PERIOD_MS, true);
  cycleGate.begin();
  swTimer.start(pwmPauseTimerId);

  // Drives telemetryTask - see there for why this is a separate task/timer
  // rather than being inline in measureAndResume().
  etl::timer::id::type telemetryTimerId = swTimer.register_timer(
      etl::delegate<void(void)>::create<NotifyTask, &NotifyTask::notify>(telemetryTask), 100U, true);
  swTimer.start(telemetryTimerId);

  // Registered but not started - Beeper re-starts it for each step.
  beeperTimerId = swTimer.register_timer(etl::delegate<void(void)>::create<NotifyTask, &NotifyTask::notify>(beeperTask),
                                         Beeper::BEEP_MS, false);

  swTimer.enable(true);

  scheduler.add_task(pwmPauseTask);
  scheduler.add_task(adcSampleTask);
  scheduler.add_task(gatedEncoderTask);
  scheduler.add_task(gatedLeftButtonTask);
  scheduler.add_task(gatedMiddleButtonTask);
  scheduler.add_task(gatedRightButtonTask);
  scheduler.add_task(gatedRpcServer);
  scheduler.add_task(gatedSetpointDisplayTask);
  scheduler.add_task(gatedTelemetryTask);
  scheduler.add_task(gatedBeeperTask);
  scheduler.add_task(gatedTemperatureDisplayTask);
  scheduler.add_task(gatedFaultTemperatureDisplayTask);
  scheduler.add_task(gatedScreenManager);
  scheduler.set_idle_callback(idleCallback);

  // After a watchdog reset the station starts in Fault instead of Off, so
  // someone who comes back to an unattended station sees that the program
  // hung. Posted here rather than right after stationFsm.start(): entering
  // Fault beeps, which needs the beeper timer registered above. The two fault
  // beeps replace the startup beep.
  if (watchdogReset)
  {
    stationFsm.receive(StationEvent::FaultDetected(SafetyMonitor::Fault::WatchdogReset));
  }
  else
  {
    // Short startup beep, so it also signals that init succeeded (e.g. the
    // Twist was found). Turned off again by beeperTask once the scheduler
    // runs.
    beeper.beep(1);
  }

  // Last in setup(), after everything slow and everything that can block
  // (display, I2C, "Qwiic Twist not found" above) - from here, the
  // measurement cycle must run at least every 512 ms. The first feed comes
  // from the first measureAndResume(), ~100 ms into loop().
  Watchdog::begin();
}

void loop()
{
  // Blocks here running the cooperative task loop for as long as the
  // scheduler is running (i.e. forever, unless something calls
  // scheduler.exit_scheduler()).
  scheduler.start();
}

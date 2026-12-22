#pragma once

#include <Arduino.h>
#include <etl/delegate.h>
#include <wiring_private.h>

// The 100 ms measurement cycle, run in hardware so that no software (display
// redraws, Serial writes, I2C polling) can influence how long the heater PWM
// is off. The heater PWM (TC1, see HeaterPwmOutput) is paused for ~5.5 ms
// each cycle so its switching noise stays out of the tip temperature reading:
//
//   TC2   cycle timer, overflow every ~100 ms (16-bit, DIV1024, match
//         frequency mode: TOP = CC0). The overflow interrupt (onCycleStart())
//         writes the one register that stops TC1; a stopped TC clears its
//         waveform outputs, so the heater pin goes low at once.
//   TC2   CC1 match, CYCLE_DELAY_COUNTS later, sends an event.
//   ADC1  that event starts the conversion (STARTEI). When the result is ready
//         it sends an event (RESRDYEO) and raises the result-ready interrupt
//         (onResultReady()), which only reads the result and notifies.
//   EVSYS the ADC1 result-ready event is also the TC1 START event, so the PWM
//         restarts in hardware, not through the interrupt.
//
// Measured (issue #36): the PWM-off window is 5.501-5.505 ms with no jitter,
// quiet and under display/serial load. Stop latency about 0.5 us, restart
// latency under 1 us. The interrupts are only a few register writes; they can
// be delayed by other interrupts, but not by tasks, and the window doesn't
// depend on them: the stop is at most that late, the restart doesn't involve
// software at all.
//
// A duty written to TC1 at any time applies from the next PWM period (direct
// CC write, see HeaterPwmOutput). The restart begins a new PWM period; the stop
// lands at a fixed phase of it (about 51% at 800 Hz), which cuts the last pulse
// of a cycle short only when the duty is above that phase (under 1% of the power).
//
// If the ADC event never comes, TC1 stays stopped: the heater is off, and the
// watchdog resets the board because the measurement task never runs (see
// Watchdog.h). That is the intended safe behaviour; there is no timeout of its
// own.
//
// Hardware used, which nothing else may use: TC2, EVSYS channels 1-3 (channel
// 0 and CCL LUT0 belong to LovyanGFX for the backlight), ADC1 with PB04/AIN6
// (A3, header pin 18), and the TC2 and ADC1_1 (result ready) interrupts.
// The cycle clock is GCLK0, about 0.2% above 120 MHz on this board: the cycle
// period, the delay and the PWM frequency scale with it.
//
// Header-only like the rest of the project (main.cpp is the only translation
// unit). The two interrupt handlers are defined in main.cpp and call the two
// on...() methods.
class MeasurementLoop
{
public:
  explicit MeasurementLoop(etl::delegate<void(void)> onResult_) : onResult(onResult_) {}

  // Configures TC2, ADC1 and the event system, and makes TC1 start on an event
  // instead of free-running. TC1 must already be set up by a first
  // HeaterPwmOutput::setDuty(). Returns a first, blocking reading of
  // the tip input, to seed the temperature before the loop runs. Nothing runs
  // until start().
  uint16_t begin()
  {
    const uint16_t seed = setupAdc();
    setupEvents();
    setupPwmStart();
    setupCycleTimer();

    // After the interrupt flags are clear (the blocking conversions above
    // raised RESRDY while the interrupt was masked in the NVIC).
    NVIC_SetPriority(TC2_IRQn, 0);
    NVIC_SetPriority(ADC1_1_IRQn, 0);
    NVIC_ClearPendingIRQ(TC2_IRQn);
    NVIC_ClearPendingIRQ(ADC1_1_IRQn);
    NVIC_EnableIRQ(TC2_IRQn);
    NVIC_EnableIRQ(ADC1_1_IRQn);
    return seed;
  }

  // Starts the PWM (once, by software: with EVACT = START a TC doesn't run when
  // it's enabled) and the cycle timer. The first PWM pause is one cycle later.
  void start()
  {
    TC1->COUNT8.CTRLBSET.reg = TC_CTRLBSET_CMD_RETRIGGER;
    // Start TC2 just past the CC1 match: from 0, the first match would trigger a
    // sample ~5.5 ms in, before any overflow has stopped the PWM (an extra result
    // without a pause). The first cycle then starts at its overflow, ~94 ms later.
    TC2->COUNT16.COUNT.reg = CYCLE_DELAY_COUNTS + 1;
    while (TC2->COUNT16.SYNCBUSY.reg)
    {
    }
    TC2->COUNT16.CTRLA.bit.ENABLE = 1;
    while (TC2->COUNT16.SYNCBUSY.reg)
    {
    }
  }

  // Ends the loop for good, leaving the PWM stopped: used by panic(), where
  // nothing may restart the heater. The ADC goes first, so no result event can
  // restart TC1 after it's stopped.
  void stop()
  {
    NVIC_DisableIRQ(TC2_IRQn);
    NVIC_DisableIRQ(ADC1_1_IRQn);
    ADC1->CTRLA.bit.ENABLE = 0;
    TC2->COUNT16.CTRLA.bit.ENABLE = 0;
    TC1->COUNT8.CTRLBSET.reg = TC_CTRLBSET_CMD_STOP;
  }

  // The latest conversion result (raw 12-bit), valid from the notification on.
  uint16_t result() const { return lastResult; }

  // Cycles started (PWM stopped) and results delivered since start(). They
  // differ by at most one (results never ahead), while a cycle is under way; a larger or growing
  // difference means a missed or doubled pause (regression test ML-3).
  uint32_t cycles() const { return cycleCount; }
  uint32_t results() const { return resultCount; }

  // TC2 overflow interrupt: a cycle starts, so stop the PWM. One register write.
  void onCycleStart()
  {
    TC1->COUNT8.CTRLBSET.reg = TC_CTRLBSET_CMD_STOP;
    TC2->COUNT16.INTFLAG.reg = TC_INTFLAG_OVF;
    cycleCount = cycleCount + 1;
  }

  // ADC1 result-ready interrupt: the PWM has restarted already, by the event.
  // Reading RESULT clears the flag.
  void onResultReady()
  {
    lastResult = ADC1->RESULT.reg;
    resultCount = resultCount + 1;
    onResult();
  }

private:
  // TC2: 120 MHz / 1024 = 117187.5 Hz, 8.533 us per count.
  static constexpr uint16_t CYCLE_TOP = 11718;        // (11718 + 1) counts = 99.99 ms
  static constexpr uint16_t CYCLE_DELAY_COUNTS = 645; // 5.504 ms after the cycle start

  // EVSYS channels (channel 0 is the display backlight). Each carries one
  // event from a generator to one or more users.
  static constexpr uint8_t CHANNEL_DELAY = 1; // TC2 CC1 match -> ADC1 start
  static constexpr uint8_t CHANNEL_READY = 2; // ADC1 result ready -> TC1 start

  // Asynchronous path (the TC and the ADC only take asynchronous events).
  static constexpr uint32_t EVSYS_ASYNC = 2u << 8;

  uint16_t setupAdc()
  {
    pinPeripheral(BCM24, PIO_ANALOG); // PB04, ADC1 AIN6 (A3)
    waitAdc(ADC_SYNCBUSY_ENABLE);
    ADC1->CTRLA.bit.ENABLE = 0;
    waitAdc(ADC_SYNCBUSY_ENABLE);
    ADC1->REFCTRL.reg = ADC_REFCTRL_REFSEL_INTVCC1; // VDDANA, 3.3 V
    waitAdc(ADC_SYNCBUSY_REFCTRL);
    ADC1->CTRLB.reg = ADC_CTRLB_RESSEL_12BIT;
    waitAdc(ADC_SYNCBUSY_CTRLB);
    ADC1->INPUTCTRL.reg = ADC_INPUTCTRL_MUXPOS(6) | ADC_INPUTCTRL_MUXNEG_GND;
    waitAdc(ADC_SYNCBUSY_INPUTCTRL);
    ADC1->EVCTRL.reg = ADC_EVCTRL_STARTEI | ADC_EVCTRL_RESRDYEO;
    ADC1->INTENSET.reg = ADC_INTENSET_RESRDY;
    ADC1->CTRLA.bit.ENABLE = 1;
    waitAdc(ADC_SYNCBUSY_ENABLE);

    // The first conversion after enabling is discarded.
    convertBlocking();
    return convertBlocking();
  }

  static void waitAdc(uint32_t syncBit)
  {
    while (ADC1->SYNCBUSY.reg & syncBit)
    {
    }
  }

  static uint16_t convertBlocking()
  {
    ADC1->SWTRIG.reg = ADC_SWTRIG_START;
    while (!(ADC1->INTFLAG.reg & ADC_INTFLAG_RESRDY))
    {
    }
    return ADC1->RESULT.reg;
  }

  void setupEvents()
  {
    MCLK->APBBMASK.reg |= MCLK_APBBMASK_EVSYS;

    EVSYS->Channel[CHANNEL_DELAY].CHANNEL.reg = EVSYS_ID_GEN_TC2_MCX_1 | EVSYS_ASYNC;
    EVSYS->Channel[CHANNEL_READY].CHANNEL.reg = EVSYS_ID_GEN_ADC1_RESRDY | EVSYS_ASYNC;

    // A user is connected to channel n by writing n + 1.
    EVSYS->USER[EVSYS_ID_USER_ADC1_START].reg = CHANNEL_DELAY + 1;
    EVSYS->USER[EVSYS_ID_USER_TC1_EVU].reg = CHANNEL_READY + 1;
  }

  // TC1 as the PWM generator (set up by the core's analogWrite()) gets its
  // START from an event. EVCTRL can only be written while the TC is disabled.
  static void setupPwmStart()
  {
    TC1->COUNT8.CTRLA.bit.ENABLE = 0;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
    TC1->COUNT8.EVCTRL.reg = TC_EVCTRL_TCEI | TC_EVCTRL_EVACT_START;
    TC1->COUNT8.CTRLA.bit.ENABLE = 1;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
  }

  static void setupCycleTimer()
  {
    MCLK->APBBMASK.reg |= MCLK_APBBMASK_TC2;
    GCLK->PCHCTRL[TC2_GCLK_ID].reg = GCLK_PCHCTRL_GEN_GCLK0_Val | GCLK_PCHCTRL_CHEN;
    while (!GCLK->PCHCTRL[TC2_GCLK_ID].bit.CHEN)
    {
    }

    TC2->COUNT16.CTRLA.reg = TC_CTRLA_SWRST;
    while (TC2->COUNT16.SYNCBUSY.reg)
    {
    }
    TC2->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 | TC_CTRLA_PRESCALER_DIV1024;
    TC2->COUNT16.WAVE.reg = TC_WAVE_WAVEGEN_MFRQ; // TOP = CC0
    TC2->COUNT16.CC[0].reg = CYCLE_TOP;
    TC2->COUNT16.CC[1].reg = CYCLE_DELAY_COUNTS;
    TC2->COUNT16.EVCTRL.reg = TC_EVCTRL_MCEO1;
    TC2->COUNT16.INTENSET.reg = TC_INTENSET_OVF;
    while (TC2->COUNT16.SYNCBUSY.reg)
    {
    }
  }

  etl::delegate<void(void)> onResult;
  volatile uint16_t lastResult = 0;
  volatile uint32_t cycleCount = 0;
  volatile uint32_t resultCount = 0;
};

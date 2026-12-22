#pragma once

#include <Arduino.h>

// Sets the heater PWM duty (0..255) on a PWM pin. setDuty() is a plain method,
// called by main.cpp's onMeasurement() once per measurement cycle with the
// PID result. begin() must be called from setup() (not the constructor)
// since pinMode() needs the Arduino core to have run its own init() first,
// which hasn't happened yet at global static-init time.
//
// The PWM is paused for each tip-temperature measurement by hardware, not by
// this class (see measurement/MeasurementLoop.h). A duty written here applies
// from the next PWM period, also while the PWM is paused.
class HeaterPwmOutput
{
public:
  explicit HeaterPwmOutput(uint32_t pin_) : pin(pin_) {}

  // Low from the moment it's an output, until the first setDuty().
  void begin() { forceOff(); }

  // The first call also sets up the timer (TC1 for BCM23/A2, 8-bit PWM) and
  // the pin; later calls only write its compare register. value (0..255) is
  // scaled to the PWM period: 255 is fully on.
  void setDuty(uint8_t value)
  {
    const uint8_t counts = static_cast<uint8_t>((static_cast<uint32_t>(value) * PERIOD_COUNTS + 127) / 255);
    analogWrite(pin, counts);
    if (!configured)
    {
      configured = true;
      setPeriod();
    }
  }

  // Takes the pin away from the timer and drives it low, whatever the timer
  // does after this. For panic(), together with MeasurementLoop::stop().
  void forceOff()
  {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }

private:
  // PWM frequency = 120 MHz (about 0.2% more on this board) / prescaler /
  // PERIOD_COUNTS = 120 MHz / 1024 / 146 = about 800 Hz. The core's default
  // (prescaler 256, 256 counts: 1831 Hz) was clearly audible from the tip; 545 Hz
  // was less so and 800 Hz the least (issue #34, by ear). The values can be
  // overridden with -D to compare other frequencies. The restart after the
  // PWM-off window always begins a new period, so the window needn't hold a whole
  // number of periods.
#ifndef HEATER_PWM_PRESCALER
#define HEATER_PWM_PRESCALER 1024
#endif
#ifndef HEATER_PWM_COUNTS
#define HEATER_PWM_COUNTS 146
#endif
  static constexpr uint32_t PERIOD_COUNTS = HEATER_PWM_COUNTS; // at most 256
  static_assert(PERIOD_COUNTS >= 2 && PERIOD_COUNTS <= 256);
  static_assert(HEATER_PWM_PRESCALER == 256 || HEATER_PWM_PRESCALER == 1024);

  // Replaces the core's prescaler and period (both need TC1 disabled).
  void setPeriod()
  {
    constexpr uint32_t prescaler = HEATER_PWM_PRESCALER == 256 ? TC_CTRLA_PRESCALER_DIV256 : TC_CTRLA_PRESCALER_DIV1024;
    TC1->COUNT8.CTRLA.bit.ENABLE = 0;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
    TC1->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 | prescaler;
    TC1->COUNT8.PER.reg = static_cast<uint8_t>(PERIOD_COUNTS - 1);
    while (TC1->COUNT8.SYNCBUSY.bit.PER)
    {
    }
    TC1->COUNT8.CTRLA.bit.ENABLE = 1;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
  }

  uint32_t pin;
  bool configured = false;
};

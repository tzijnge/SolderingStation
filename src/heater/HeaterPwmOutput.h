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
  explicit constexpr HeaterPwmOutput(uint32_t pin_) : pin(pin_) {}

  // Low from the moment it's an output. Then sets up the timer (TC1 for BCM23/A2,
  // 8-bit PWM) at duty 0 with the configured period, and hands the pin to it.
  void begin()
  {
    forceOff();
    analogWrite(pin, 0);
    setPeriod();
  }

  // Only writes the compare register of the timer set up by begin(). value
  // (0..255) is scaled to the PWM period: 255 is fully on.
  void setDuty(uint8_t value)
  {
    const uint8_t counts = static_cast<uint8_t>((static_cast<uint32_t>(value) * PERIOD_COUNTS + 127) / 255);
    analogWrite(pin, counts);
  }

  // Takes the pin away from the timer and drives it low, whatever the timer
  // does after this. For panic(), together with MeasurementLoop::stop().
  void forceOff()
  {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }

private:
  // The PWM frequency is fixed at about 800 Hz: TC1 counts at CLOCK_HZ / PRESCALER (the
  // board's clock is about 0.2% fast), and a period is PERIOD_COUNTS of these counts.
  // The Arduino core's default is 256 counts at 120 MHz / 256 (1831 Hz), which was
  // clearly audible from the tip; 545 Hz (215 counts) was less so, 800 Hz the least
  // (issue #34, by ear; measurements in docs/hardware-modifications.md). The period
  // is at most 256 counts, so that the duty fits the 8-bit compare register.
  //
  // The restart after the PWM-off window (see MeasurementLoop) always begins a new
  // period, so the window needn't hold a whole number of periods. The stop lands at a
  // fixed phase of the period (about 51%), so it cuts the last pulse of a cycle short
  // only when the duty is above that, by at most one pulse (under 1% of the power).
  static constexpr uint32_t CLOCK_HZ = 120000000;
  static constexpr uint32_t PRESCALER = 1024; // TC_CTRLA_PRESCALER_DIV1024
  static constexpr uint32_t PERIOD_COUNTS = 146;
  static constexpr uint32_t FREQUENCY_HZ = CLOCK_HZ / PRESCALER / PERIOD_COUNTS; // 802
  static_assert(PERIOD_COUNTS >= 2 && PERIOD_COUNTS <= 256);
  static_assert(FREQUENCY_HZ >= 500 && FREQUENCY_HZ <= 850);

  // Replaces the core's prescaler and period (both need TC1 disabled).
  void setPeriod()
  {
    TC1->COUNT8.CTRLA.bit.ENABLE = 0;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
    TC1->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 | TC_CTRLA_PRESCALER_DIV1024;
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
};

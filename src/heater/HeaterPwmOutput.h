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
  // periodCounts_ (2..256) is the PWM period in counts of 120 MHz / 1024 (8.533 us; the
  // board's clock is about 0.2% fast): the frequency is 117187.5 Hz / periodCounts_,
  // e.g. 146 counts is about 800 Hz. The Arduino core's default is 256 counts at
  // 120 MHz / 256 (1831 Hz), which was clearly audible from the tip (issue #34).
  // After the PWM-off window the restart always begins a new period, so the
  // window needn't hold a whole number of periods.
  constexpr HeaterPwmOutput(uint32_t pin_, uint32_t periodCounts_) : pin(pin_), periodCounts(periodCounts_) {}

  // Low from the moment it's an output, until the first setDuty().
  void begin() { forceOff(); }

  // The first call also sets up the timer (TC1 for BCM23/A2, 8-bit PWM) and
  // the pin; later calls only write its compare register. value (0..255) is
  // scaled to the PWM period: 255 is fully on.
  void setDuty(uint8_t value)
  {
    const uint8_t counts = static_cast<uint8_t>((static_cast<uint32_t>(value) * periodCounts + 127) / 255);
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
  // Replaces the core's prescaler and period (both need TC1 disabled).
  void setPeriod()
  {
    TC1->COUNT8.CTRLA.bit.ENABLE = 0;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
    TC1->COUNT8.CTRLA.reg = TC_CTRLA_MODE_COUNT8 | TC_CTRLA_PRESCALER_DIV1024;
    TC1->COUNT8.PER.reg = static_cast<uint8_t>(periodCounts - 1);
    while (TC1->COUNT8.SYNCBUSY.bit.PER)
    {
    }
    TC1->COUNT8.CTRLA.bit.ENABLE = 1;
    while (TC1->COUNT8.SYNCBUSY.bit.ENABLE)
    {
    }
  }

  uint32_t pin;
  uint32_t periodCounts;
  bool configured = false;
};

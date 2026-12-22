#pragma once

#include <Arduino.h>

// Drives a PWM pin whenever given a new duty value. onCounterChanged() is
// just a plain method - currently called directly by main.cpp's
// TemperatureController once per ADC measurement cycle, not via observer
// registration. begin() must be called from setup() (not the constructor)
// since pinMode() needs the Arduino core to have run its own init() first,
// which hasn't happened yet at global static-init time.
//
// The PWM is paused for each tip-temperature measurement by hardware, not by
// this class (see measurement/MeasurementLoop.h). A duty written here applies
// from the next PWM period, also while the PWM is paused.
class CounterPwmOutput
{
public:
  explicit CounterPwmOutput(uint32_t pin_) : pin(pin_) {}

  // Low from the moment it's an output, until the first onCounterChanged().
  void begin() { forceOff(); }

  // The first call also sets up the timer (TC1 for BCM23/A2, 8-bit PWM) and
  // the pin; later calls only write its compare register.
  void onCounterChanged(uint8_t value) { analogWrite(pin, value); }

  // Takes the pin away from the timer and drives it low, whatever the timer
  // does after this. For panic(), together with MeasurementLoop::stop().
  void forceOff()
  {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }

private:
  uint32_t pin;
};

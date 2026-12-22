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
  // the pin; later calls only write its compare register.
  void setDuty(uint8_t value) { analogWrite(pin, value); }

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

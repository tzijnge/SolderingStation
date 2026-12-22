#pragma once

#include <Arduino.h>
#include <etl/delegate_observable.h>

// Notifies observers of the raw ADC value (0..4095 at 12-bit resolution)
// whenever publish() is called. Doesn't read the ADC or decide when itself:
// the readings come from measurement/MeasurementLoop.h, hardware-timed once
// per 100ms cycle (main.cpp hands each one to publish() from the measurement
// task), same as Counter doesn't decide when it's diffed/reset.
class AdcInput : public etl::delegate_observable<uint16_t, 1>
{
public:
  void publish(uint16_t value) { notify_observers(value); }
};

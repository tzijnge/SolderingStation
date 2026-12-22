#pragma once

#include <etl/string.h>
#include <etl/string_stream.h>

#include "SafetyMonitor.h"
#include "display/Ui.h"

// Full screen shown while a fault is latched (see ScreenManager): the text
// for the latched fault on the Ui's Fault screen (layout: see Ui.h). The live
// tip temperature on it is kept up to date by its own
// TipTemperatureDisplayTask, so the user can watch the tip cool down before
// acknowledging.
class FaultScreen
{
public:
  explicit FaultScreen(Ui &ui_) : ui(ui_) {}

  void show(SafetyMonitor::Fault fault) { ui.showFault(faultText(fault).c_str()); }

private:
  // Built at runtime rather than a constexpr literal, so the over-temperature
  // message always shows the actual SafetyMonitor limit. "or missing": a tip
  // that's disconnected from a connected cable can read at the top of the ADC
  // range (see SafetyMonitor::OVER_TEMPERATURE_LIMIT_C), which looks exactly
  // like a tip above the limit. The limit is shown
  // in whole degrees (it's a float only for the comparison); "C" rather than
  // a degree sign, since the fonts used here are plain ASCII. No "FAULT"
  // prefix - the warning sign says that.
  static etl::string<Ui::MAX_MESSAGE> faultText(SafetyMonitor::Fault fault)
  {
    etl::string<Ui::MAX_MESSAGE> text;
    etl::string_stream stream(text);
    switch (fault)
    {
    case SafetyMonitor::Fault::OverTemperature:
      stream << "Tip above " << static_cast<int>(SafetyMonitor::OVER_TEMPERATURE_LIMIT_C) << "C or missing";
      break;
    case SafetyMonitor::Fault::ThermalRunaway:
      stream << "Tip not heating up";
      break;
    case SafetyMonitor::Fault::HeaterSaturated:
      stream << "Heater at full power too long";
      break;
    case SafetyMonitor::Fault::WatchdogReset:
      stream << "Program hung (watchdog reset)";
      break;
    default:
      // A fault without its own message yet - at least name it (the numeric
      // value too, in case faultName() doesn't know it either).
      stream << "Fault: " << SafetyMonitor::faultName(fault) << " (" << static_cast<unsigned>(fault) << ")";
      break;
    }
    return text;
  }

  Ui &ui;
};

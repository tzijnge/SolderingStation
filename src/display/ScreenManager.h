#pragma once

#include <etl/task.h>

#include "Screen.h"
#include "Ui.h"
#include "safety/FaultScreen.h"
#include "station/StationFsm.h"
#include "tasks/TaskPriority.h"

// Decides which full screen is showing and switches between them: Fault
// while StationFsm has a fault latched, Main otherwise. A switch loads the
// other prebuilt LVGL screen (see Ui), which LVGL then redraws completely -
// screens are never overlaid on each other. Polls like the display tasks do,
// so the switch happens on its own turn in the scheduler, not inside
// whichever task latched or cleared the fault.
//
// The display tasks belonging to each screen check activeScreen themselves,
// so after a switch only the new screen's tasks update their widgets. A
// display task may still update the old screen's widgets earlier in the same
// scheduler round, before this task's turn - harmless, the widgets keep their
// state for the next time that screen is shown.
class ScreenManager : public etl::task
{
public:
  ScreenManager(const StationFsm &station_, ActiveScreen &activeScreen_, Ui &ui_, FaultScreen &faultScreen_)
      : etl::task(TASK_PRIORITY_DISPLAY), station(station_), activeScreen(activeScreen_), ui(ui_),
        faultScreen(faultScreen_)
  {
  }

  uint32_t task_request_work() const override { return (wanted() != activeScreen.get()) ? 1u : 0u; }

  void task_process_work() override
  {
    const Screen next = wanted();
    activeScreen.set(next);
    switch (next)
    {
    case Screen::Main:
      ui.showMain();
      break;
    case Screen::Fault:
      faultScreen.show(station.fault());
      break;
    }
  }

private:
  Screen wanted() const { return (station.fault() != SafetyMonitor::Fault::None) ? Screen::Fault : Screen::Main; }

  const StationFsm &station;
  ActiveScreen &activeScreen;
  Ui &ui;
  FaultScreen &faultScreen;
};

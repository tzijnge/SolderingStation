#pragma once

#include <etl/task.h>

#include "CycleGate.h"
#include "CycleProbe.h"

// Wraps a task so it only gets its turn when its worst-case slice fits between
// the PWM-off windows (see CycleGate). The scheduler gets this wrapper, not
// the task itself; the task knows nothing about it. Everything but the pause
// and sample tasks is wrapped.
//
// The wrapped task's task_request_work() is still called every round, even
// when it's held back: some of them (EncoderTask) reset their own state in
// there when they see no work.
//
// budgetMs is the task's worst-case slice, a declared number, and is checked
// on the device: every slice is timed, and one over budget is counted in
// probe.budgetOverruns (telemetry field budget_overruns). The longest slice
// since the last telemetry sample, with its task, is published too, to set the
// budgets.
class GatedTask : public etl::task
{
public:
  GatedTask(etl::task &wrapped_, const CycleGate &gate_, SliceTask id_, uint32_t budgetMs_)
      : etl::task(wrapped_.get_task_priority()), wrapped(wrapped_), gate(gate_), id(id_), budgetMs(budgetMs_)
  {
  }

  uint32_t task_request_work() const override
  {
    const uint32_t work = wrapped.task_request_work();
    return (work != 0 && gate.mayStart(budgetMs)) ? work : 0u;
  }

  void task_process_work() override
  {
    const uint32_t start = CycleProbe::cyc();
    wrapped.task_process_work();
    probe.recordSlice(id, CycleProbe::usBetween(start, CycleProbe::cyc()), budgetMs);
  }

  void on_task_added() override { wrapped.on_task_added(); }

private:
  etl::task &wrapped;
  const CycleGate &gate;
  SliceTask id;
  uint32_t budgetMs;
};

#pragma once

#include <etl/task.h>

// The pause and sample tasks of the measurement cycle: first in every round,
// and the only ones that never wait for the PWM-off window (see CycleGate).
constexpr etl::task_priority_t TASK_PRIORITY_MEASURE = 3;
constexpr etl::task_priority_t TASK_PRIORITY_INPUT = 2;
constexpr etl::task_priority_t TASK_PRIORITY_DISPLAY = 1;

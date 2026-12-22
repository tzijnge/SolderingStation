# Station state machine

Source: [src/station/StationFsm.h](../src/station/StationFsm.h). Events: [src/station/StationEvents.h](../src/station/StationEvents.h).

```mermaid
stateDiagram-v2
    [*] --> Off
    [*] --> Fault : boot after a watchdog reset / latch WatchdogReset

    Off --> On : Rotate / apply steps
    Off --> On : Press
    Off --> Fault : FaultDetected / latch fault

    On --> On : Rotate / apply steps
    On --> Off : Press
    On --> Fault : FaultDetected / latch fault

    Fault --> Fault : Rotate (ignored)
    Fault --> Fault : FaultDetected (ignored, first fault wins)
    Fault --> Fault : Press [condition still present] (refused)
    Fault --> Off : Press [condition gone] / clear latched fault

    state "Panic (outside the FSM)" as Panic
    Off --> Panic : unhandled event
    On --> Panic : unhandled event
    Fault --> Panic : unhandled event
    Panic --> [*] : encoder press / reboot

    note right of On
        Only state in which the heater may run
        (StationFsm::isOn())
    end note

    note left of Fault
        entry: two short beeps
    end note
```

**Unhandled events.** Every state lists the events it handles. An event that reaches a state without a handler for it is a programming error. That state's `on_event_unknown()` calls `panic()` ([src/system/Panic.h](../src/system/Panic.h)), which:
1. turns the heater off and stops the software timers;
2. shows the event and the state on the display (drawn straight to the display driver, not through LVGL, after waiting for a strip of LVGL's still in flight) and over serial;
3. turns the Qwiic Twist LED red;
4. reboots on the next encoder press.

`panic()` never returns to the scheduler, so it's drawn as a pseudo-state outside the FSM.

LVGL assertions and a full LVGL heap end in `panic()` too (title "LVGL assertion" with the file and line, or "LVGL: out of memory").

| Event | Producer |
|---|---|
| `Rotate(steps)` | Qwiic Twist rotation, left (−1) and right (+1) buttons, RPC `input rotate` (0 steps is ignored) and `input button left\|right` |
| `Press` | Qwiic Twist push, middle button, RPC `input press` and `input button middle` |
| `FaultDetected(fault)` | `SafetyMonitor::check()` in the 100 ms measurement cycle, posted every cycle the condition is present; `WatchdogReset` once at the end of `setup()` (see below) |

**RPC inputs** ([src/rpc/InputService.h](../src/rpc/InputService.h)) call the same delegates as the knob and buttons, so the FSM can't tell them apart. That includes acknowledging a fault and switching the heater on from a PC. There's no other path from RPC to the heater.

**Fault sources** (`SafetyMonitor::Fault`): `OverTemperature` (tip above 450 °C on a single sample; it also trips, in every state, when a tip disconnected from a connected cable picks up enough mains hum to swing to the top of the ADC range, but that is environment-dependent, not a reliable missing-tip check), `ThermalRunaway` (duty ≥ 200 for 3 s while below 150 °C, without rising 20 °C), `HeaterSaturated` (duty ≥ 200 for 15 s without a break), `WatchdogReset` (the previous run was ended by the watchdog, reported once at boot). Entering Fault beeps twice, since while soldering the user is likely not watching the screen.

**Watchdog.** The SAMD51 hardware watchdog ([src/watchdog/Watchdog.h](../src/watchdog/Watchdog.h)) resets the board when the 100 ms measurement cycle hasn't run to the end for 512 ms (it's fed only at the end of `onMeasurement()`), so a hung program can leave the heater on for at most that long. The heater PWM is hardware, so it keeps running at its last duty when the CPU hangs; the reset stops it, and the pull-down on the heater MOSFET's gate keeps the heater off until the firmware drives the pin again. After such a reset the station starts in Fault with `WatchdogReset` ("Program hung (watchdog reset)") instead of Off, with two beeps instead of the startup beep. Unlike the other faults it isn't a condition that can persist, so a knob press acknowledges it at once. `panic()` feeds the watchdog while it waits for the knob.

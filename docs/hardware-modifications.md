# Hardware modifications to the Elektor design

Changes made to the controller board and wiring of the original
[Elektor Platino soldering station](https://www.elektormagazine.com/magazine/elektor-201507/27978), which was
designed for a 5 V microcontroller platform, compared to this build, which uses a 3.3 V WIO Terminal.

| # | Where | Change | Reason |
|---|---|---|---|
| 1 | Controller board, R6 | Changed to **12 Ω** (original value: 1 kΩ) | With the original value the heater MOSFET didn't turn on completely from the WIO Terminal's 3.3 V PWM output (the original design drives it from 5 V) |
| 2 | Between the controller board and the WIO Terminal, ADC input A3 (header pin 18) and GND (pin 20) | Twisted pair, plus a **100 Ω** resistor in series with A3 and **100 nF** from A3 to GND, both at the WIO Terminal's header pins | Brief spikes in single ADC reads (about one per 19 s at 300 °C) from the mains adapter's field, which made the PID burst the heater and the tip overshoot. See below |

## 2. Twisted wire and RC filter on the ADC input

- The resistor is in series with the A3 wire, and the capacitor goes from the A3 side of the resistor to GND, directly
  at the WIO Terminal's header pins. The capacitor must sit at the ADC pin: the resistor and capacitor together make the
  low-pass filter. The wires from the board to the WIO stay twisted.
- The controller board already has a 10 nF capacitor from the amplifier output to ground at the connector. It stays.
- Measured with the real wiring (amplifier and tip connected, mains adapter, station On), as odd cycles per 15 min
  (one ADC read of three off by 20 counts or more from the other two):

  | Setup | 50 °C | 300 °C |
  |---|---|---|
  | No filter | about 23 per 2 min | about 1 per 19 s |
  | Twisted wire only | no measurable difference | |
  | 1 kΩ + 100 nF, twisted | 0 | 0 |
  | 100 Ω + 100 nF, twisted | 0 | |

- 100 Ω is slightly quieter than 1 kΩ (read-to-read noise 2.3 against 3.4 counts) and both removed the glitches.
- The cause is outside the ADC and its supply: with an AA cell on A3 and the amplifier disconnected, the spikes were
  absent on USB power alone and nearly absent on a bench supply, and were present with the mains adapter.
- No firmware change was needed (issue #28, a median of three reads, was closed as superseded).

## 3. Heater PWM frequency (issue #34)

The Arduino core's `analogWrite()` runs TC1 at 120 MHz / 256 / 256 = 1831 Hz, which was clearly audible from the tip.
The firmware now sets the TC1 prescaler and period itself (`HeaterPwmOutput.h`): prescaler 1024, 146 counts, about
**800 Hz**. The duty (0..255) is scaled to the period.

- Measured on `BCM23` with a logic analyzer (24 MS/s): 1836 Hz with the core's setup, 546.5 Hz with 215 counts and
  805 Hz with 146 counts (the board's clock is about 0.2% fast). The PWM-off window is 5.50 ms at every frequency.
- The restart after the window always begins a new period (the first pulse after the pause is a full pulse). The stop
  lands at a fixed phase of the period, so it cuts the last pulse short only when the duty is above that phase
  (about 51%), by at most one pulse (under 1% of the power at full duty; the PID compensates). At 1831 Hz this was
  about 0.3%.
- By ear, on the tip: 1831 Hz clearly audible, 545 Hz less and lower, 800 Hz the least (still faintly audible). Not
  tested above 800 Hz or at 20 kHz and above (more MOSFET switching loss and ringing with the 12 Ω gate resistor).
- Reading with 800 Hz, station holding 300 °C: raw ADC stdev 2.9 counts, measured temperature 300.0 ±0.3 °C (stdev),
  no faults. No comparison run at 1831 Hz.
- HC-2 (soldering on a large ground plane) is inconclusive: the tip socket has a bad contact that causes deep temperature dips. Duty during routine joints was 40-80, with two short spikes to 255 and about 160 that could be the contact or real load.
- Not measured: the waveform at the heater and the MOSFET gate, and the ADC pin signal on a scope.

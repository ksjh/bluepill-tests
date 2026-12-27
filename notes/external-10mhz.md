# Feeding an external 10 MHz clock into a Blue Pill

Only relevant if you replace the board's 8 MHz crystal by an external clock, for example
in a GPSDO. Normal Blue Pills do not need any of this.

**In short:** connect the clock to OSC_IN, not to OSC_OUT, and remove the two load
capacitors of the 8 MHz crystal (C13 and C14 on the boards seen).

## What was measured

A BH3SAP GPSDO with a Blue Pill that passes all checks of bluepill-id. Reports of
bluepill-id-hil, same chip in both cases:

| | First | Later |
|---|---|---|
| 10 MHz wire at | OSC_OUT, on the far side of the crystal | OSC_IN |
| Load capacitors | fitted | probably removed |
| Bypass mode | not started | 9971 to 9973 kHz |
| Crystal mode | 9974 to 9976 kHz | 9972 to 9974 kHz |
| In use | lost ticks in crystal mode | reliable in bypass mode |

- With the first wiring, an oscilloscope showed only a very small swing.
- Two things were changed between the reports, so they do not show how much each of them
  helped. The board did not run reliably with the external 10 MHz until the capacitors
  were removed.
- The Blue Pill that came with the GPSDO had its load capacitors removed too.
- The difference to 10000 kHz is the error of the internal oscillator, the reference.

## Why a steady frequency is not enough

bluepill-id-hil counts only every 128th cycle. It does not notice single lost cycles, so
the first wiring looked perfectly steady. If the clock works in crystal mode only, the
result is therefore `UNCLEAR` and not `PASS`. Whether cycles are lost shows only in a
comparison with a better clock, such as the PPS of a GNSS receiver.

## Why the load capacitors matter

With a resistor in the clock line, they form a low-pass filter. Calculated, not measured,
for 10 MHz, 22 pF and 5 pF for the pin:

| Resistor in the clock line | Swing with capacitor | Without |
|---|---|---|
| 270 Ω | 91 % | 100 % |
| 1 kΩ | 51 % | 95 % |
| 1.5 kΩ | 37 % | 90 % |

These resistor values have all been seen in GPSDOs of this type.

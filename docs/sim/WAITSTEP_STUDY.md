# WAITSTEP-EDGE study (2026-12-31)

Result: no cure passed the gate in the attempt made; the code is unchanged and the case stays a known limit.

## Reproduction
`sim_realexec` with the stored gains `L_oz` (g4seed gains set), `RX_VARIANT=5 RX_ONEZONE=1` (ok3_1z), profile 15 (cone 6, h10), `RX_VENT=1:1:15:1`, start 400 C: guard 1 stops the firing at 20521 s ("rose only 2.67 C in 15 min, need 7.5 C"). The same firing with `B_oz` gains finishes at the goal, and 3 of 525 base rows fault (all `L_oz`, cone 6, 15 or 60 min step).

## Cause (trace)
- The fast ramp ends with the reading 24.5 C under the setpoint, the edge of the 25 C PID band. Outside the band the PID returns 1.0 and clears its integral. Just inside it, the output is P (0.23) plus the hold feedforward (0.45) = 0.68.
- A heater edge moves the reading by 2 to 3 C, so the zone crosses the band edge every few minutes: duty 1.0 outside, 0.68 inside. ki is 1e-6, so the integral learns nothing in 15 min. The mean rise is 0.13 to 0.5 C/min.
- The slow-climb allowance of guard 1 (0.15 C/min) needs a mean duty of 0.95 and `slow_climb_ok`; a blocking step sets none of the conditions, so the bar stays 0.5 C/min (7.5 C in 15 min) and the kiln fails it.
- A programmed 15 min hold of 900 s in place of the step trips at the same second (profile 950 test): the defect is the hold at the band edge after a fast ramp with no hold, not the step itself.
- The L_oz plant at 1088 C rises only 1 C/min at full power and ends the firing 8 cones short from a start at 20 C without any step: it is a weak kiln whose finish is short, so part of the "healthy" claim is open.

## Attempt 1 (patch: `docs/sim/data/waitstep_attempt1_unlanded.patch.txt`)
In a blocking step, a zone that left the band below the setpoint stays at full output until 4 C inside it (hysteresis, integral cleared). Gate, 153 of 525 rows compared before stopping: 3 rows fixed, but 3 new guard 1 faults (ok3_1z L_oz cone 10, 15 and 60 min steps, starts 350 to 450) and one row 8 cones worse (cone 6, 15 min, from 600 C: -0.08 to -8.21). Fails the gate; stopped.
An earlier variant (push the integral toward full output) did nothing: the gap closing rate at the edge already exceeded its threshold.

## Not tried
A second attempt (guard 1 judging a zone in a step as in a hold) cannot help on its own: the hold trips the same way (above). A real cure needs the hold power learned at the band edge (feedforward for the weak end of the curve or a faster integral near the edge), which touches every firing and needs its own gate.

Data: `docs/sim/data/waitstep/` (`base_all.csv`, `fix_all.csv` partial, runners).

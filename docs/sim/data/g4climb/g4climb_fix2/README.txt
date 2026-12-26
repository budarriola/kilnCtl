G4CLIMB review fix round (2026-12-26): rows of docs/sim/G4FOLLOW_STUDY.md section 12.6. All simulation (sim_realexec host build), made with g4climb_rows.py:
fix2_*   this tree; base_* and base_slidelate: base 8dfc6f6b4; built_slidelate: the first build decdfa40d.
fix2_fire / fix2_flt / fix2_plt: the 300 firings, 96 + 32 injected faults (same switches as g4climb_built/).
dead_z3 / dead_z1: element dead at second 1 (RX_FAULT=dead,RX_FAULT_T=1; z3 with RX_FAULT_ZONE=1), cone 6 medium, strengths 1.0 and 0.8, sensors on and off.
slide_j7: slide from 600 C (the Pico S2 over-setpoint guard ends these before the plateau, all faults on every build); slidelate: slide injected at 26000 / 32000 s, one-zone z1_nom with a separate J7 (RX_J7SRC=1 RX_J7_SHADOW=1); slide_borrowed: J7 follows the zone (RX_J7_SAME=1); weak_j7: no fault, J7 present.

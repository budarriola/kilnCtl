#!/usr/bin/env python
"""SIZEPOW Q2: expected amps per zone from power and mains voltage, against the owner's measured currents (OWNER_REAL_PRESET.md: 15.5 / 15.2 / 13.0 A at 240 V) and the stale stored 7.6 A for Top."""
meas = {"Bottom": 15.5, "Middle": 15.2, "Top": 13.0}
V = 240.0; P = 10500.0
print("nameplate %.0f W, %d zones -> equal share %.0f W = %.2f A at %.0f V" % (P, 3, P / 3, P / 3 / V, V))
for z, a in meas.items():
    print("%-7s measured %.1f A (%.2f kW)  ratio to equal share %.2f   stored 7.6 A / equal share %.2f   stored 7.6 / measured %.2f" % (z, a, a * V / 1000, a / (P / 3 / V), 7.6 / (P / 3 / V), 7.6 / a))
print("per-zone power entered as measured (Top %.0f W): expected %.1f A; stale 7.6 A ratio %.2f" % (13.0 * V, 13.0, 7.6 / 13.0))
print("whole kiln: expected %.1f A, stale-sum %.1f A, ratio %.2f (the sum hides the stale zone)" % (P / V, 15.5 + 15.2 + 7.6, (15.5 + 15.2 + 7.6) / (P / V)))
print("\nrealistic spread of a healthy zone (current / nameplate-implied current), multiplicative:")
for name, f in (("element resistance +5..+10 % (aging)", (0.91, 0.95)), ("supply 5..8 % low (sag)", (0.92, 0.95)), ("208 V supply, 240 V entered", (0.867, 0.867)), ("unequal zone split (owner's own: -11 %..+6 %)", (0.89, 1.06)), ("clamp CT / sensor error", (0.9, 1.1))):
    print("  %-48s %.2f .. %.2f" % (name, f[0], f[1]))
lo = 0.91 * 0.92 * 0.89 * 0.9; print("worst combined low (aging x sag x split x sensor) %.2f; with 208/240 slip %.2f" % (lo, lo * 0.867))
print("owner's Top, voltage slip alone: 0.89 x 0.867 = %.2f" % (0.89 * 0.867))
for band in ((0.2, 5.0), (0.5, 1.5), (0.6, 1.4), (0.7, 1.3)):
    out = [(z, a / (P / 3 / V)) for z, a in meas.items() if not band[0] <= a / (P / 3 / V) <= band[1]]
    st = 7.6 / (P / 3 / V)
    print("band %.1f..%.1f: healthy owner zones flagged %s; stale 7.6 A (ratio %.2f) flagged %s" % (band[0], band[1], out, st, not band[0] <= st <= band[1]))

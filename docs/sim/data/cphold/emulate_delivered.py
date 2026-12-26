"""Emulate the engine's delivered duty (s_d: on-ticks over the trailing 60 s, sampled every 10 s) from the logged commanded duty,
for a heater window of 60 s whose start phase is `phase_s`: on_ms = floor(duty * 60000) at the window start, 1 Hz ticks, relay on for
ceil(on_ms / 1000) ticks at the start of the window (heater_output.c). EMULATION, not a measurement: the log has no on-tick counts.
rounding: ceil (relay sampled at the start of each second), round, floor (end of second). usage: emulate_delivered.py in.csv out.csv phase_s [ceil|round|floor]"""
import csv, math, sys
rows = list(csv.reader(open(sys.argv[1])))
hdr, data = rows[0], [[float(v) for v in r] for r in rows[1:]]
phase = int(sys.argv[3])
rnd = {'ceil': math.ceil, 'round': lambda x: math.floor(x + 0.5), 'floor': math.floor}[sys.argv[4] if len(sys.argv) > 4 else 'round']
T = [r[0] for r in data]
def duty(z, t):
    i = min(int(t // 10), len(T) - 2)
    a = (t - T[i]) / 10.0
    return data[i][1 + z] * (1 - a) + data[i + 1][1 + z] * a
out = open(sys.argv[2], 'w')
out.write(','.join(hdr[:4]) + '\n')
n = int(T[-1]) + 1
ser = []
for z in range(3):
    on = [0] * n
    ws = -60 + phase
    while ws < n:
        d = duty(z, max(0.0, min(ws, T[-1])))
        k = rnd(math.floor(d * 60000) / 1000.0)
        for j in range(k):
            if 0 <= ws + j < n: on[ws + j] = 1
        ws += 60
    bx, s_d = [], []
    for s in range(n // 10):
        bx.append(sum(on[s * 10:(s + 1) * 10]) / 10.0)
        w = bx[-6:]
        s_d.append(sum(w) / len(w))
    ser.append(s_d)
for s in range(len(ser[0])):
    out.write('%d,%.4f,%.4f,%.4f\n' % (s * 10, ser[0][s], ser[1][s], ser[2][s]))

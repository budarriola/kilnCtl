"""Causal 1 Hz filters for the TCFILT study. Each is a class with .step(x) -> y."""
import math, collections
class LP:
    def __init__(s, T): s.T = T; s.y = None; s.a = 1 - math.exp(-1.0 / T) if T > 0 else 1.0
    def step(s, x):
        if s.y is None: s.y = x
        else: s.y += s.a * (x - s.y)
        return s.y
class MA:
    def __init__(s, N): s.N = int(N); s.q = collections.deque(maxlen=s.N); s.sum = 0.0
    def step(s, x):
        if len(s.q) == s.N: s.sum -= s.q[0]
        s.q.append(x); s.sum += x; return s.sum / len(s.q)
class Med:
    def __init__(s, N): s.q = collections.deque(maxlen=int(N))
    def step(s, x): s.q.append(x); v = sorted(s.q); return v[len(v) // 2]
class Id:
    def step(s, x): return x
def make(spec):
    k, _, v = spec.partition(':')
    return {'none': lambda: Id(), 'lp': lambda: LP(float(v)), 'ma': lambda: MA(float(v)), 'med': lambda: Med(float(v))}[k]()

#!/usr/bin/env python3
"""stuckhold study: shadow detectors scanned over the RX_TRACE2 csv of every row.
Usage: stuckhold_scan.py <runs_dir> [candidate ...]   (runs_dir holds one subdir per set from stuckhold_run.py)
Every candidate gets, for a suspect zone Z, a verdict per 10 s sample inside a hold (dwelling, commanded setpoint >= 600 C, zone not in ride-through).
The own-zone gate G (all candidates share it):  window W (minutes): mean PID duty of Z >= DUTY_MIN, mean CT of Z >= 1.5 A (absolute), reading of Z
rose under RISE_MAX C (mean of the last 3 min minus mean of the first 3 min of the window), mean (commanded setpoint - reading) >= ERR_MIN.
Peer statistics (peers = the other two zones, none in ride-through):
  X1  mean over peers of (peer duty in the first REF minutes of the hold - peer duty now)        'duty fell against the earlier hold'
  X2  mean over peers of (peer duty in the window before this window - peer duty in this window) 'duty fell against the previous window'
  X3  mean over peers of (model hold duty - peer duty now)                                       'below the model hold duty'
  X4  mean over peers of (peer duty in the REF minutes before this zone's duty last sat under 0.9 - peer duty now); the reference window must lie
      inside the same hold, so a zone that is already saturated at the hold's first REF minutes has no reference (nan)   'fell since this zone wound up'
A candidate fires when G holds and its statistic is >= its threshold for HOLD_MIN consecutive minutes."""
import csv, glob, os, sys
import numpy as np

def load(p):
    r = list(csv.DictReader(open(p)))
    return {k: np.array([float(x[k]) for x in r]) for k in r[0]}

def box(x, n):
    c = np.cumsum(np.insert(x, 0, 0.0))
    out = np.full(len(x), np.nan)
    out[n - 1:] = (c[n:] - c[:-n]) / n
    return out

def stats(d, z, Wmin, ref_min=10):
    """per-sample arrays (nan before enough history): gate pieces and X1..X3 for suspect zone z"""
    n = len(d["t"])
    w = Wmin * 6                      # samples of 10 s
    peers = [i for i in range(3) if i != z]
    pk = d["sp"].max()
    csp = d["c%d" % z]
    hold = (d["dwell"] == 1) & (csp >= 600.0) & (d["rt%d" % z] == 0) & (d["state"] == 1)
    duty = box(d["pd%d" % z], w)
    ct = box(d["ct%d" % z], w)
    err = box(csp - d["r%d" % z], w)
    r = d["r%d" % z]
    k3 = 18
    first = box(r, k3)
    rise = np.full(n, np.nan)
    rise[w - 1:] = first[w - 1:] - first[k3 - 1:n - w + k3]   # last 3 min mean minus the mean of the first 3 min of the window
    # the window must lie inside one hold
    run = np.zeros(n)
    for i in range(n):
        run[i] = run[i - 1] + 1 if hold[i] and i > 0 else (1 if hold[i] else 0)
    inhold = run >= w
    pd_peer = np.mean([d["pd%d" % p] for p in peers], axis=0)
    uh_peer = np.mean([d["uh%d" % p] for p in peers], axis=0)
    now = box(pd_peer, w)
    prev = np.full(n, np.nan); prev[w:] = now[:n - w]
    # reference: peer duty over the first ref_min minutes of the current hold (the hold start is where run == 1)
    ref = np.full(n, np.nan)
    start = None
    for i in range(n):
        if run[i] == 1: start = i
        if start is not None and run[i] > 0 and i - start >= ref_min * 6:
            ref[i] = pd_peer[start:start + ref_min * 6].mean()
    # X4: reference = peer duty over the ref_min minutes before the last 1-minute window in which this zone's own duty was under 0.9
    own1 = box(d["pd%d" % z], 6)
    x4ref = np.full(n, np.nan)
    last_low = None
    for i in range(n):
        if run[i] == 0 or run[i] == 1: last_low = None
        if run[i] > 0 and not np.isnan(own1[i]) and own1[i] < 0.9: last_low = i
        if last_low is not None and run[i] > 0 and last_low - ref_min * 6 + 1 >= i - run[i] + 1:
            x4ref[i] = pd_peer[last_low - ref_min * 6 + 1:last_low + 1].mean()
    x1 = ref - now
    x2 = prev - now
    x3 = box(uh_peer, w) - now
    x4 = x4ref - now
    # NOBO: no peer was backed off (commanded setpoint at least 1 C under the shared setpoint) at any second of the window: a peer whose duty fell because the
    # executor lowered its setpoint (weak-zone lead back-off) is not a peer heated by this zone
    csp_peer_min = np.min([d["c%d" % p] for p in peers], axis=0)
    gap = d["sp"] - csp_peer_min
    c = np.cumsum(np.insert((gap > 1.0).astype(float), 0, 0.0))
    nobo = np.full(n, False)
    nobo[w - 1:] = (c[w:] - c[:-w]) == 0
    return dict(duty=duty, ct=ct, err=err, rise=rise, inhold=inhold, x1=x1, x2=x2, x3=x3, x4=x4, nobo=nobo, n=n)

def first_fire(s, d, z, W, duty_min, err_min, rise_max, key, thr, hold_min=0):
    g = s["inhold"] & (s["duty"] >= duty_min) & (s["ct"] >= 1.5) & (s["err"] >= err_min) & (s["rise"] < rise_max)
    if key: g &= (s[key] >= thr)
    run = 0
    need = hold_min * 6 + 1
    for i in range(s["n"]):
        run = run + 1 if g[i] else 0
        if run >= need: return d["t"][i]
    return None

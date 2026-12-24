"""atswrev3: like atswrev2_scratch_log.py (line endings of the file are kept), and the ATRESP line also carries cap (rl_cap_lim), d and dmax. Usage: atswrev3_scratch_log.py on|off <worktree root>. The measurement exe is built with it on (AZ_RL_RESP_N 255: ends nothing); nothing here is committed in the firmware."""
import sys
on = sys.argv[1] == "on"
base = sys.argv[2].rstrip("/\\") + '/firmware/KilnFW/App/drivers/control/'
def rw(name, fn):
    p = base + name
    s = open(p, 'rb').read().decode('latin-1')
    nl = '\r\n' if '\r\n' in s else '\n'
    s = fn(s, nl)
    open(p, 'wb').write(s.encode('latin-1'))
def relay(s, nl):
    line = '        const float a = az_rl_resp_amp(w, k, period);' + nl
    log = ('#ifdef AZ_RL_RESP_LOG' + nl + '        printf("ATRESP cyc %u zone %u n %u period %.0f h %.4f A %.4f start %u cap %u d %.4f dmax %.4f\\n", (unsigned)w->rs_cyc, (unsigned)k, (unsigned)w->rs_n[k], (double)period, (double)w->rl_h, (double)a, (unsigned)w->rs_s, (unsigned)w->rl_cap_lim, (double)w->rl_d, (double)w->rl_dmax);' + nl + '#endif' + nl)
    if on:
        assert log not in s and line in s
        return s.replace(line, line + log)
    return s.replace(log, '')
def hdr(s, nl):
    a, b = '#define AZ_RL_RESP_N 3u', '#define AZ_RL_RESP_N 255u' + nl + '#define AZ_RL_RESP_LOG 1'
    return s.replace(a, b) if on else s.replace(b, a)
rw('autotune_engine_allzones_relay.c', relay)
rw('autotune_engine_internal.h', hdr)

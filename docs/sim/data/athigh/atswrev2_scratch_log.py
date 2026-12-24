"""atswrev2: switches the scratch A/h log (ATRESP lines, AZ_RL_RESP_N 255) on or off in a worktree: usage scratch_log.py on|off. The measurement exe was built with it on; nothing here is committed in the firmware. Paths are the build worktree of the study."""
import sys
on = sys.argv[1] == "on"
base = 'C:/wt/atswrev_1otdx4/firmware/KilnFW/App/drivers/control/'
p = base + 'autotune_engine_allzones_relay.c'
s = open(p, 'rb').read().decode('latin-1')
line = '        const float a = az_rl_resp_amp(w, k, period);\r\n'
log = '#ifdef AZ_RL_RESP_LOG\r\n        printf("ATRESP cyc %u zone %u n %u period %.0f h %.4f A %.4f start %u\\n", (unsigned)w->rs_cyc, (unsigned)k, (unsigned)w->rs_n[k], (double)period, (double)w->rl_h, (double)a, (unsigned)w->rs_s);\r\n#endif\r\n'
if on:
    assert log not in s
    s = s.replace(line, line + log)
else:
    s = s.replace(log, '')
open(p, 'wb').write(s.encode('latin-1'))
p = base + 'autotune_engine_internal.h'
s = open(p, 'rb').read().decode('latin-1')
if on:
    s = s.replace('#define AZ_RL_RESP_N 3u', '#define AZ_RL_RESP_N 255u\r\n#define AZ_RL_RESP_LOG 1')
else:
    s = s.replace('#define AZ_RL_RESP_N 255u\r\n#define AZ_RL_RESP_LOG 1', '#define AZ_RL_RESP_N 3u')
open(p, 'wb').write(s.encode('latin-1'))

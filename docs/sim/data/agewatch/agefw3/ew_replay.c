/* AGEFW-3 study tool (docs/sim/AGEWATCH_STUDY.md "AGEFW-3"): replays the recorded on-current samples of one simulated series (sim_agewatch RX_CTLOG files
 * <prefix>_f<k>_ct.csv: t,z,amps,tc,v,frac) through the SHIPPED measurement core persist/element_watch.c and prints what the dashboard would say after each firing.
 * usage: ew_replay <prefix> <firings>      output per firing: EWOUT k state zone percent counted needed stage zones last_use
 * build (from the repository root, Developer prompt): cl /nologo /I firmware/KilnFW/App/drivers/persist docs/sim/data/agewatch/agefw3/ew_replay.c firmware/KilnFW/App/drivers/persist/element_watch.c */
#define _CRT_SECURE_NO_WARNINGS 1
#include <stdio.h>
#include <stdlib.h>
#include "element_watch.h"

static element_watch_t W;

int main(int argc, char **argv)
{
    if (argc < 3) { puts("usage: ew_replay <prefix> <firings>"); return 2; }
    const int n = atoi(argv[2]);
    element_watch_init(&W);
    for (int k = 0; k < n; k++) {
        char path[512], line[256];
        snprintf(path, sizeof path, "%s_f%d_ct.csv", argv[1], k);
        FILE *f = fopen(path, "r");
        element_watch_collect_clear(&W);
        if (f) {
            int seen = 0;
            (void)fgets(line, sizeof line, f);
            while (fgets(line, sizeof line, f)) {
                double t, amps, tc, v, fr; int z;
                if (sscanf(line, "%lf,%d,%lf,%lf,%lf,%lf", &t, &z, &amps, &tc, &v, &fr) != 6 || z < 0 || z >= (int)EW_MAX_ZONES) continue;
                if (!(seen & (1 << z))) { seen |= 1 << z; element_watch_mark_eligible(&W, (uint8_t)z); (void)element_watch_set_cal(&W, (uint8_t)z, 1.0f); }
                (void)element_watch_sample(&W, (uint8_t)z, (float)tc, (float)amps);
            }
            fclose(f);
        }
        (void)element_watch_firing_end(&W);
        ew_out_t o;
        element_watch_evaluate(&W.rec, &o);
        printf("EWOUT %d %u %u %u %u %u %u %u %u\n", k, o.state, o.zone, o.percent, o.counted, o.needed, o.stage, o.zones, o.last_use);
    }
    return 0;
}

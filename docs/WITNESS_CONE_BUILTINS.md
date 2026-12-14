# Builtin profiles: rated cone vs computed witness firing cone

Pure data for the owner (docs/WITNESS_CONE_PLAN.md sec 3.4, 9.1). The computed cone is the witness firing cone: the cone whose heat-work forecast F at the end of the planned schedule is closest to 1 (dT 0, no trims, from 20 C, rising rate-0 segments climbing at 60 C/hr). The rated cone is the catalogue's own `.cone` field, which the witness ignores. Peak = the highest-target segment: its target, the ramp rate that reaches it (0 = no limit) and its hold.

Regenerate with ``tools/gen_witness_builtins.ps1`` (runs the host test and takes its ``BUILTIN_ROW`` lines).

| Code | Rated cone | Computed firing cone | Peak C | Peak ramp C/hr | Peak hold min |
|---|---|---|---|---|---|
| 03DSFF | 03 | 04 | 1065 | 666 | 15 |
| 04DSDH | 04 | 04 | 1037 | 60 | 15 |
| BQ1000 | 05 | 06 | 1000 | 60 | 15 |
| BRTF05 | 05 | 05 | 1052 | 111 | 0 |
| BRTF6 | 6 | 6 | 1222 | 111 | 0 |
| BRTS6 | 6 | 6 | 1222 | 66 | 0 |
| BTFB04 | 04 | 04 | 1062 | 60 | 0 |
| BTSB04 | 04 | 04 | 1052 | 44 | 0 |
| BTSG05 | 05 | 04 | 1052 | 66 | 0 |
| C04PLTP | 04 | 04 | 1060 | 55 | 10 |
| C10RPL | 10 | 12 | 1300 | 50 | 0 |
| C5DHSC | 5 | 5 | 1183 | 60 | 10 |
| C6DHSC | 6 | 6 | 1204 | 60 | 10 |
| C6IRED | 6 | 6 | 1204 | 60 | 10 |
| C6MSGL1 | 6 | 6 | 1200 | 85 | 15 |
| C6PLST | 6 | 6 | 1204 | 60 | 10 |
| FSCG1 | Unrated | 6 | 1270 | 500 | 0 |
| FSCGB1 | Unrated | 6 | 1260 | 500 | 0 |
| FSCGCL | Unrated | 6 | 1265 | 500 | 0 |
| FSCGWM | Unrated | 6 | 1275 | 500 | 0 |
| FSCRGL | Unrated | 6 | 1275 | 500 | 0 |
| FSHP1 | Unrated | 5 | 1221 | 500 | 0 |
| FSHP3 | Unrated | 5 | 1221 | 500 | 0 |
| FSNM5 | Unrated | 6 | 1270 | 500 | 0 |
| MDDCL | Unrated | 014 | 821 | 388 | 20 |
| PLC6CR | 6 | 6 | 1210 | 65 | 0 |
| PLC6DS | 6 | 6 | 1204 | 60 | 10 |
| QICA | Unrated | 6 | 1204 | 55 | 15 |

14 of 18 rated entries equal the computed cone. The others differ by a cone or two or a half cone; entries marked Unrated carry no cone in the catalogue.

## Known problem (owner 2026-12-14)

9 of the 18 rated builtins did not match their computed cone (e.g. BQ1000 is cone 06 on Orton's chart, not 05). Names are left as they are for now, and the witness feature ignores them. Five of the nine were `5HALF` computed cones; since half cones are never the firing cone (decision 45) they now compute as the whole cone and 14 of 18 match, leaving the four above that differ. `tools/gen_witness_builtins.ps1` rewrites the whole file: re-add this section after regenerating.

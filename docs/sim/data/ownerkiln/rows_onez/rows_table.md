### Autotune (one zone, thermocouple mid; time, T_test, true face peak bottom / mid / top, result, gains Kp / Ti, run flags)

| bracket | sensor | level | end state, time | T_test C | true peak bot / mid / top C | result kind and flags | Kp / Ti s | storable | run flags | guard trip |
|---|---|---|---|---|---|---|---|---|---|---|
| low | on | cone 6 (1222.2 C) | DONE, 13 h 58 min | 1222 | 1218 / 1227 / 1211 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5539 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | on | default (948.5 C) | DONE, 12 h 44 min | 948 | 937 / 957 / 942 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0145/5578 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | off | cone 6 (1222.2 C) | DONE, 13 h 58 min | 1222 | 1218 / 1227 / 1211 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5539 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| low | off | default (948.5 C) | DONE, 12 h 44 min | 948 | 937 / 957 / 942 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0145/5578 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | on | cone 6 (1222.2 C) | DONE, 14 h 32 min | 1222 | 1217 / 1225 / 1203 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0160/4894 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | on | default (948.5 C) | DONE, 12 h 43 min | 948 | 937 / 956 / 938 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5267 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | off | cone 6 (1222.2 C) | DONE, 14 h 32 min | 1222 | 1217 / 1225 / 1203 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0160/4894 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| nom | off | default (948.5 C) | DONE, 12 h 43 min | 948 | 937 / 956 / 938 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0150/5267 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| high | on | cone 6 (1222.2 C) | DONE, 14 h 09 min | 1163 | 1157 / 1165 / 1136 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0171/4530 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| high | on | default (948.5 C) | DONE, 10 h 57 min | 948 | 937 / 956 / 932 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0157/4871 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| high | off | cone 6 (1222.2 C) | DONE, 14 h 09 min | 1163 | 1157 / 1165 / 1136 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0171/4530 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| high | off | default (948.5 C) | DONE, 10 h 57 min | 948 | 937 / 956 / 932 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0157/4871 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| asrun | on | cone 6 (1222.2 C) | DONE, 10 h 53 min | 960 | 947 / 963 / 916 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0183/3041 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| asrun | on | default (948.5 C) | DONE, 10 h 58 min | 948 | 935 / 951 / 906 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0186/3391 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |
| asrun | off | cone 6 (1222.2 C) | DONE, 10 h 53 min | 960 | 947 / 963 / 916 | the one zone=SKIPPED [tangent_l|relay_fallback] | 0.0183/3041 | on request | cp_no_curve|hr_fired|dwell_done|relay_skipped|relay_done | none |
| asrun | off | default (948.5 C) | DONE, 10 h 58 min | 948 | 935 / 951 / 906 | the one zone=SKIPPED [tangent_l|two_point|relay_fallback] | 0.0186/3391 | on request | cp_no_curve|climb_done|dwell_done|relay_skipped|relay_done | none |

### Firings (h10, one zone, thermocouple mid; cone error in cones at the thermocouple's true node, then top / mid / bot true sections)

| bracket | sensor | cone | gains | end state, time | cone at TC | top / mid / bot | peak true top / mid / bot C | trips (guard, time) | abort reason |
|---|---|---|---|---|---|---|---|---|---|
| low | on | 6 | autotune, no safety TC | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | on | 6 | autotune, with safety TC (J7) | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | on | 04 | autotune, no safety TC | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| low | on | 04 | autotune, with safety TC (J7) | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| low | off | 6 | autotune, no safety TC | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | off | 6 | autotune, with safety TC (J7) | finished, 10 h 07 min | -0.00 | -1.08 / -0.00 / -0.74 | 1196 / 1212 / 1202 | none | none |
| low | off | 04 | autotune, no safety TC | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| low | off | 04 | autotune, with safety TC (J7) | finished, 10 h 46 min | -0.01 | -0.67 / -0.01 / -0.69 | 1042 / 1058 / 1042 | none | none |
| nom | on | 6 | autotune, no safety TC | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | on | 6 | autotune, with safety TC (J7) | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | on | 04 | autotune, no safety TC | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| nom | on | 04 | autotune, with safety TC (J7) | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| nom | off | 6 | autotune, no safety TC | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | off | 6 | autotune, with safety TC (J7) | finished, 10 h 21 min | +0.06 | -1.36 / +0.06 / -0.58 | 1190 / 1212 / 1203 | none | none |
| nom | off | 04 | autotune, no safety TC | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| nom | off | 04 | autotune, with safety TC (J7) | finished, 10 h 41 min | -0.01 | -0.83 / -0.01 / -0.66 | 1038 / 1058 / 1043 | none | none |
| high | on | 6 | autotune, no safety TC | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | on | 6 | autotune, with safety TC (J7) | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | on | 04 | autotune, no safety TC | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| high | on | 04 | autotune, with safety TC (J7) | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| high | off | 6 | autotune, no safety TC | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | off | 6 | autotune, with safety TC (J7) | finished, 11 h 52 min | +0.79 | -1.16 / +0.79 / +0.29 | 1182 / 1211 / 1205 | none | none |
| high | off | 04 | autotune, no safety TC | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| high | off | 04 | autotune, with safety TC (J7) | finished, 10 h 48 min | -0.01 | -1.07 / -0.01 / -0.62 | 1031 / 1057 / 1043 | none | none |
| asrun | on | 6 | autotune, no safety TC | FAULTED and aborted, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 39244 s = 10 h 54 min | fault abort (see the trip) |
| asrun | on | 6 | autotune, with safety TC (J7) | finished, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | none | FINSHORT guard 1 safety thermocouple end (finished short, no |
| asrun | on | 04 | autotune, no safety TC | FAULTED and aborted, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 46733 s = 12 h 59 min | fault abort (see the trip) |
| asrun | on | 04 | autotune, with safety TC (J7) | finished, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | none | FINSHORT guard 1 safety thermocouple end (finished short, no |
| asrun | off | 6 | autotune, no safety TC | FAULTED and aborted, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 39244 s = 10 h 54 min | fault abort (see the trip) |
| asrun | off | 6 | autotune, with safety TC (J7) | finished, 10 h 54 min | -11.89 | -16.40 / -11.89 / -12.92 | 976 / 1029 / 1018 | none | FINSHORT guard 1 safety thermocouple end (finished short, no |
| asrun | off | 04 | autotune, no safety TC | FAULTED and aborted, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | guard 1 (G1 heating failed) at 46733 s = 12 h 59 min | fault abort (see the trip) |
| asrun | off | 04 | autotune, with safety TC (J7) | finished, 12 h 59 min | -0.62 | -2.92 / -0.62 / -1.12 | 976 / 1029 / 1018 | none | FINSHORT guard 1 safety thermocouple end (finished short, no |

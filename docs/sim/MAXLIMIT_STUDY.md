# MAXLIMIT: what a kiln temperature limit of 1316 C (2400 F) does against 1355 C (2471 F) (2026-12-28)

Host simulation and code reading only; no kiln access. Base: ef010fb53. Data, runners and results: `docs/sim/data/maxlimit/` (`run.py`, `at_run.py`, `peaks.py`, job lists `j*.txt`, results `r1_p10.csv`, `r1_p15.csv`, `r2.csv`, `at.csv`, `at2.csv`; the two sim switches used, `RX_KILN_MAX_FORCE` and a `MAXRD` print, are in `maxlimit_sim_switches.patch.txt`, not applied to the tree). Paths inside the scripts point at the author's scratch folder.

## 1. Result in one paragraph

Lowering the limit to 1316 C changes **nothing in any simulated firing** (192 + 192 rows, 1355 / 1330 / 1316 C are identical to the last digit), refuses no standard plan at the start, but it **removes the relay step from the cone 10 autotune** (all-zones autotune stores a result with gains from the dwell only, Ti 7500 s instead of 245 s, saveable only on request) and **leaves 9.6 C between the hottest standard plan (cone 10, 150 C/h last ramp, hold 0: 1306.4 C) and the limit**, so a 10 C overshoot or a thermocouple that reads high faults a healthy kiln (one row, guard 5) and no positive peak trim fits. Recommendation: keep 1355 C. If a lower limit is wanted, not below 1335 C (2435 F).

## 2. Question 1: every user of the limit and its margin (code at ef010fb53)

| User | Rule at limit L | At L = 1316 C |
|---|---|---|
| ESP guard 5 (`thermal_guard.c:981`) | trips at once (no debounce) when reading + positive lead >= L | trips at 1316.0 |
| Pico S1 (`safety_guards.c:296-301`, `abs_max_temp_c`) | trips at abs_max alone; abs_max is kept equal to the highest zone limit (never tighter, `zones_http_post.c`, `safety_ceiling_sync.c`) | 1316.0, same value as the ESP |
| Pico S1 TCRANGE (`safety_guards.c:378`, `:1215`, margin 100 C) | a converter range fault 3 s after a last good reading >= L - 100 trips S1 at once | window starts at 1216 C (cone 6 hold 1222 C is inside it); at 1355 it starts at 1255 C |
| Start refusal (`profile_executor_run.c:830`) | refuses a segment target > L, named, never clamped | refuses a target above 1316.0 |
| Save of a profile (`profiles_http.c:1923`) | only warns (target > L); input sanity bound is 2015 C (`profiles_http_internal.h`) | warn only |
| Profile trims (`profile_trims.h:22,132`; `witness_trim.c:39`) | peak target + trim <= L - 10; a trim that no longer fits is dropped at start, not refused | positive trim room = 1306 - peak (table in section 3) |
| Executor setpoint | never above the segment target + trim; no L-relative clamp, stretch cap, lead back-off or weak-zone rules do not read L | none |
| Config reload mid-firing (`profile_executor_config_reload.c:197`) | the guard takes the new L at once | none |
| Ramp assist, guards 1 to 4 | do not read L | none |
| Zero means unset (`profile_executor_start.c:304`) | start refused when an active zone has L = 0 | none |
| All-zones autotune (`autotune_engine_allzones.c:276-287`, `_internal.h:1163`) | stated T_test <= L - 20 (+0.06 tolerance), else "too close to"; default T_test = max(0.70 L, min(0.85 L, 800)) | highest stated 1296 C; default 921 C (948 C at 1355) |
| All-zones relay step (`autotune_engine_allzones_relay.c:281-284`, `AZ_RELAY_MARGIN_C` 50) | relay runs only when T_test <= L - 50 (flag RELAY_SKIPPED otherwise) | relay up to 1266 C only: cone 10 (1285 C) loses it; cone 5 and 6 keep it |
| Autotune fit and bounds (`_allzones_fit.c:358`, `_allzones_relay.c:1571`) | the plan-level floor and the Kp x span bound use the default T_test and 0.85 L | slightly different (about 3 percent), no step change |
| Single-zone autotune (`autotune_engine.c:2028`, `_relay.c:241-304`, `_step_identify.c`) | target < L - 5, relay window and probe headroom | no effect at the usual levels |
| Loss model range (`adaptive_tune_model.c:90`, `zone_loss_eval_cap`) | model extrapolation capped at L | no change seen above 1000 C in the sims |
| S2 cool floor (`s2_cool_floor.c:145`) | the floor sent to the Pico is capped at abs_max | none below L |
| Zones page / wizard | input accepts 0 to 2500 C (`ZONE_MAX_TEMP_C_MAX`); the autotune page shows the L - 20 limit | none |
| LCD | shows no limit input | none |
| Cone table / witness | no use of L; offsets and hold additions move time, not peak temperature; only trims move the peak (+-25 C) | see trims |

## 3. Question 2: standard firings against the limit

Peak = the plan temperature that gives cone heat work 1.0 for a plan of 80 C/h to 120 C (1 h), 100 C/h to peak - 100 C, then the last ramp to the peak and the hold (`peaks.py`, heat-work estimator, matches the existing cone 10 / 60 C/h / 10 min plan 1276.2 C). Refused at start: none at 1316 (highest peak 1306.4 C); at 1305 only cone 10 / 150 C/h / hold 0. +1 cone is about +9 C near cone 10 (table 1285 to 1294 C) and about +25 C from cone 9 to 10.

| cone 10, last ramp, hold | peak C | room to 1316 | room to 1355 | positive trim allowed at 1316 | at 1355 |
|---|---|---|---|---|---|
| 60 C/h, 0 min | 1284.6 | 31.4 | 70.4 | 21.4 | 25 |
| 60, 10 | 1276.2 | 39.8 | 78.8 | 25 | 25 |
| 60, 30 | 1265.0 | 51.0 | 90.0 | 25 | 25 |
| 108, 0 | 1298.5 | 17.5 | 56.5 | **7.5** | 25 |
| 108, 10 | 1285.0 | 31.0 | 70.0 | 21.0 | 25 |
| 108, 30 | 1270.1 | 45.9 | 84.9 | 25 | 25 |
| 150, 0 | 1306.4 | **9.6** | 48.6 | **0** | 25 |
| 150, 10 | 1289.2 | 26.8 | 65.8 | 16.8 | 25 |
| 150, 30 | 1272.2 | 43.8 | 82.8 | 25 | 25 |

Cone 9: peaks 1239 to 1282 C (room to 1316: 34 to 77 C; trim 24.2 only for 150 / 0, else 25). Cone 6: peaks 1201 to 1245 C (room 71 to 115 C, trims all 25). Witness hold additions (up to 120 min per firing) and learned offsets do not raise the peak. With a cone offset of +0.35 cone the 150 / 0 cone 10 plan reaches 1309 to 1315 C: inside the noise band of the limit.

## 4. Question 3: simulated cone 10 firings (`sim_realexec`, `RX_VARIANT` 4 and 5, nominal bracket, 3 zones and 1 zone, seed 1, start 20 C)

Gains: stored bench gains (B: Kp 0.0371 Ki 0.0001 Kd 0.7476, no model) and log-derived gains with model (L), from `docs/sim/data/logtune2/gains/`. Plans: cone 10, 60 C/h last ramp, hold 10 (1276.2 C) and 150 C/h, hold 0 (1306.4 C). Scenarios: base; top-zone reading noise as the real top thermocouple (raw reading +8 C while the zone's relay is closed, `KILN_TCNOISE_LEVEL`, 3 zones: zone 2, 1 zone: zone 0); overshoot (calibration offset -10 C, the plant runs 10 C above the target the controller thinks it holds). Limits 1355, 1330, 1316, 1305.

Result 1: the owner-kiln models as stored (power x1.0) top out at 1186 to 1214 C: v4 three zones collects cone 10 heat work by a 33 h soak (cone -0.4 to +1.1), v5 three zones ends -1.3 to +0.2 cone short (stored gains B: guard 4 fault at 14 to 19 h, unchanged by the limit), one zone ends 5 to 9 cones short; the limit is never near. Result 2: a stand-in for a kiln that reaches cone 10 (heater power x1.5, `RX_PWR_X`) reaches cone 10 within -1.3 to +1.1 cone.

| plant (power x1.5) | plan | highest raw reading, base / noise / overshoot | room to 1316 at the highest | any trip |
|---|---|---|---|---|
| v4 3 zones | 1276 / 1306 | 1280 / 1282 / 1290 ; 1297 / 1300 / 1306 | 36 ; 10 | none |
| v5 3 zones | 1276 / 1306 | 1279 / 1279 / 1289 ; 1279 / 1306 / 1283 | 37 ; 10 | none |
| v4 1 zone | 1276 / 1306 | 1280 / 1279 / 1289 ; 1297 / 1298 / 1306 | 36 ; 10 | none |
| v5 1 zone | 1276 / 1306 | 1279 / 1279 / 1289 ; 1302 / 1302 / 1311 | 37 ; **5** | none |

192 rows (4 plants x gains B and L x 2 plans x 3 scenarios x 4 limits): at 1355, 1330 and 1316 every row is identical (end hour, cone, readings, trips); at 1305 the 1306.4 plan is refused at the start and the 1276.2 plan is identical. At the power as stored (x1.0) the same holds (192 rows, highest reading 1214 C, 14 guard 4 faults on the stored gains B, same at every limit, the known G4SEED class, not the limit).

Harder overshoot (`r2.csv`, power x1.5, offsets -15, -25, -40 C, 72 rows): offsets of -25 C and more fault early on guard 4 for reasons that have nothing to do with the limit (the executor reads the calibration offset too). The one informative row: 1 zone, gains B, plan 1306.4 C, offset -25: highest reading 1320 C, **ok at 1355 and 1330, faulted by guard 5 at 1316 after 14.2 h**. Offset -15 with the same plan reads 1311 C (v4 1 zone) and 1315 C (v5 1 zone: 1 C under 1316, ok at every limit but 1305 where the plan is refused).

## 5. Question 4: all-zones autotune (`sim_tube_study`, `ownerreal`, nominal plant, `KILN_TUBE_KILNMAX`)

| stated level | at 1355 | at 1316 | at 1305 |
|---|---|---|---|
| cone 5, 1186 C | accepted, relay measured (flags 0x4010C), 13.2 h | unchanged (12.9 h) | not run (no effect expected) |
| cone 6, 1222 C | accepted, relay, Ti 285 s, 13.4 h | unchanged, Ti 275 s, 13.7 h | unchanged, Ti 285 s |
| cone 10, 1285 C | accepted at 1285, relay measured, Kp 0.0181 Ti 245 s (kind FULL), peak 1296 C | **accepted at 1285 but relay skipped** (RELAY_SKIPPED), gains from the dwell only, Kp 0.0129 Ti 7539 s (kind SKIPPED), peak 1290 C, saveable only on request | same as 1316 |
| cone 6, slow plant | T_test lowered to 1139 C by the climb detector at both limits | same | |

Cone 10 relay skip starts at limit < 1335 C: the same level at 1335 C keeps the relay (Ti 252 s); at 1330 C it does not (Ti 7519 s). Nothing is refused or lowered by the limit itself: stated levels up to L - 20 are accepted (1296 C at 1316).

## 6. Recommendation

Keep 1355 C (2471 F). Reasons: (1) it costs nothing in any simulated firing, so the lower limit adds no safety in them either; the sims never come closer than 5 C to 1316 with a noisy or overshooting kiln and trip once at 1316 on a 10 C overshoot of the hottest standard plan; (2) 1316 leaves 9.6 C above the 150 C/h, hold 0, cone 10 plan and removes the positive peak trim there (and most of it at 108 C/h, hold 0); (3) it removes the relay from the cone 10 autotune (a much weaker result); (4) it moves the Pico TCRANGE-near-ceiling window down to 1216 C. The cone 10 rating is a statement about the kiln; the guard 5 / S1 limit is a trip point, and the plan peak, overshoot and thermocouple noise (5 to 8 C steps) all have to fit under it. If the owner still wants a lower limit: **1335 C (2435 F)** keeps the cone 10 relay and leaves 28.6 C over the hottest plan.

## 7. Not checked

No real kiln. The stored owner-kiln models cannot reach cone 10 (the x1.5 power stand-in is an assumption). One noise seed. Reading noise modeled on the top zone only, constant +8 C step; overshoot only through a calibration offset (a controller-made overshoot was not found in any row). Cone 9 and cone 6 were checked by plan peak only, not simulated. Autotune: nominal and one slow plant, one seed, not at cone 5 for 1305, no target build, no web or LCD run, no one-zone autotune run. Pico behaviour is the host guard code inside `sim_realexec`; the TCRANGE window is from reading the code.

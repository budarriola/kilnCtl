#ifndef S2_COOL_FLOOR_H
#define S2_COOL_FLOOR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* S2-COOL. The Pico trips S2 ("over setpoint") when the hottest working thermocouple stays above max_zone_setpoint_c + 75 C
 * for 120 s with heat evidence (a relay commanded within its 150 s correlation window, K4 still on). The setpoint the ESP sends is
 * the live ramped target, so a ramp-0 free cool (target jumps to the segment target at once) or a programmed cool where a zone
 * lags more than 75 C above the falling target looked like an overshoot to the Pico.
 *
 * Fix (ESP side, only the setpoint SENT TO THE PICO; the Pico limits are untouched): when the gap target-below-hottest opened
 * BECAUSE THE TARGET FELL, send max(normal setpoint, M - S2_COOL_SLACK_C), where M is the largest of the per-zone trailing
 * minima of the zones' readings since arming. S2 then still trips on a real rise.
 *
 * Arming. The floor arms when target < hottest - 37.5 C. There is no "the gap opened by the target" test: in a hold rise the
 * floor arms at the crossing (target + 37.5) and the rise drop removes it again at about target + 47.5, below target + 75, so the
 * Pico's S2 keeps dev's timing for a rise.
 * Dropping. Once armed, if the hottest reading exceeds M by more than the rise-drop value (S2_COOL_RISE_DROP_C), OR any one zone
 * exceeds its own trailing minimum by more than that value while above target + 37.5 C (a welded zone that is not the hottest), the
 * kiln is heating itself during the cool: the floor is dropped and arming blocked until the hottest reading re-converges
 * (hottest <= target + 37.5 C) or the run ends. Clearing: re-convergence, a heating segment (live target more than
 * S2_COOL_RISE_CLEAR_C above its minimum; arming blocked until re-convergence or the target falls again), run not RUNNING/PAUSED,
 * the run elapsed time
 * going backwards (the status total_elapsed_s: a stop + start inside one 500 ms poll starts a new run at 0 s, so nothing carries over).
 * Seeding. A zone without a valid reading at arming takes, at its first valid frame later, min(its value, the hottest
 * reading at arming) as its minimum: a zone that rose while its TC was out is judged when it returns.
 * Per-zone minima are updated only on that zone's valid frames, so a momentary thermocouple dropout of the hottest zone never
 * lets the returning reading look like a rise. State is in .bss. */
#define S2_COOL_HALF_C 37.5f       /* half the Pico's 75 C overshoot margin */
#define S2_COOL_SLACK_C 5.0f       /* noise allowance below the trailing minimum (not J7 coverage) */
#define S2_COOL_RISE_CLEAR_C 2.0f  /* live-target rise that means a heating segment started */
#define S2_COOL_RISE_DROP_C 10.0f  /* rise-drop R. 6 C is the smallest whole degree with 0 S2 faults on the 48-row real-executor matrix (5: 1 fault, 4: 3, 3: 4, 2: 4); 10 adds margin for a real kiln relay-pulse rebound */
#define S2_COOL_MAX_ZONES 8u

/* Per frame: begin_frame(), then note(zone, reading_c) for every ACTIVE zone with a valid reading (J7 value included for a J7
 * zone), then update(run, run elapsed s, target, cap, R). Returns the setpoint floor to max() into every active zone's setpoint (capped at cap_c), or NAN. */
void s2_cool_floor_begin_frame(void);
void s2_cool_floor_note(uint8_t zone, float reading_c);
float s2_cool_floor_update(bool run_active, uint32_t run_elapsed_s, float target_c, float cap_c, float rise_drop_c);
void s2_cool_floor_reset(void);

#ifdef __cplusplus
}
#endif

#endif

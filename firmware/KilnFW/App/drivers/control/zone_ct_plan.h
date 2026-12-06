#ifndef ZONE_CT_PLAN_H
#define ZONE_CT_PLAN_H

/* Pure planner for the Pico's zone_ct_channel[] (0x0320+zone) from a derived CT map. Shared by the current sweep
 * (always_write=false: only plan when the identity pairing does not hold) and CT setup (always_write=true: always
 * produce the write, and park absent zones on a channel that carries a CT, so a channel with no CT has zero member
 * zones and is unfitted on the Pico). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZONE_CT_PLAN_N 3u

typedef struct {
    uint8_t derived_mask;                  /* bit c: channel c has a CT / a derived relay */
    uint8_t relay_for_ch[ZONE_CT_PLAN_N];
    uint8_t zone_for_ch[ZONE_CT_PLAN_N];
    uint8_t zone_multi_ch_mask;
    uint8_t thermo_count;                  /* present zones */
    bool always_write;
} zone_ct_plan_in_t;

typedef struct {
    uint8_t zone_ch[ZONE_CT_PLAN_N]; /* channel per zone */
    bool needed;                     /* must be pushed (always true when always_write) */
} zone_ct_plan_out_t;

/* False with `note` filled when a zone spans two channels, a present zone owns none, or always_write has no derived
 * channel to park absent zones on. */
bool zone_ct_plan(const zone_ct_plan_in_t *in, zone_ct_plan_out_t *out, char *note, size_t note_cap);

#ifdef __cplusplus
}
#endif
#endif

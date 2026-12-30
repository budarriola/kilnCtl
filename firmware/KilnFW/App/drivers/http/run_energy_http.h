// run_energy_http -- GET /api/run_energy (ROADMAP row COST, package e2). OPEN tier, read only, no secret.
//
//   {"v":1,"state":"ended","source":"measured","flags":0,"measured_low":false,"measured_high":false,"measured_below_nameplate":false,
//    "measured_untrusted":false,"nameplate_missing":false,"rebased":false,"overflow_48h":false,
//    "bucket_saturated":false,"bucket_s":900,"elapsed_s":3600,"ended_ago_s":120,"total_wh":8123,
//    "overflow_wh":0,"measured_s":3600,"estimated_s":0,"buckets":[2000,2100,2023,2000]}
//
// state: "none" (no run since boot), "running", "ended". The browser puts bucket i at wall time
// now - (ended_ago_s + elapsed_s - i * bucket_s) on its own clock; the device needs no clock.
// buckets: the Wh of each 15 minute bucket, oldest first, only the buckets in use (at most RUN_ENERGY_BUCKETS).
#ifndef RUN_ENERGY_HTTP_H
#define RUN_ENERGY_HTTP_H

#include <stddef.h>

#include "esp_err.h"
#include "run_energy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Worst case: 192 buckets of 5 digits and a comma, plus the fixed text with every field at its widest. Pinned by the host test. */
#define RUN_ENERGY_HTTP_JSON_MAX 2048u

/* Formats the snapshot. Returns the length written, or 0 when the buffer is too small (never truncates). */
size_t run_energy_http_format(const run_energy_snapshot_t *s, char *out, size_t cap);

esp_err_t run_energy_http_start(void);

#ifdef __cplusplus
}
#endif

#endif

// energy_rates_http -- the electricity rate schedule routes (ROADMAP row COST, package r1).
//
//   GET  /api/rates   OPEN  -- the schedule (cost is monitoring information shown to logged-out viewers;
//                              the schedule holds no secret):
//        {"v":1,"currency":"$","note":"...","default_price":4372,
//         "entries":[{"months":4095,"days":127,"start_min":960,"end_min":1260,"price":6150}, ...],
//         "max_entries":24,"price_unit":0.0001}
//        Worst case (24 entries, all escapes) is 2112 bytes, served from a 2560-byte PSRAM buffer.
//   POST /api/rates   ADMIN -- replaces the whole schedule, urlencoded form, at most 2048 bytes:
//        currency=$&note=...&default_price=4372&n=2&e0=4095,127,960,1260,6150&e1=...
//        (e<i> = months,days,start_min,end_min,price). All-or-nothing: 400 with a plain message naming the first
//        bad field and entry index (nothing saved); 400 for a missing or oversized body; 503 when the cfg
//        partition is unmounted; 409 while a backup restore runs or the stored file is unreadable/rejected
//        (store unreadable); 500 when the flash write failed; 200 {"ok":true}.
//        Editing rates does not affect control, so, like POST /api/settings/tz, it is allowed while a firing
//        or autotune runs (no mode gate, no 409).
// Rules for the record and the price matching rule: persist/energy_rates.h.
#ifndef ENERGY_RATES_HTTP_H
#define ENERGY_RATES_HTTP_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Boot wiring: loads the store (cfg must be mounted), then registers the two routes. A registration failure is
 * non-fatal; the store is live either way. */
esp_err_t energy_rates_http_start(void);

#ifdef __cplusplus
}
#endif

#endif // ENERGY_RATES_HTTP_H

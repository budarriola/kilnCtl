#include "persist_scratch.h" // persist_scratch_alloc(): PSRAM-first scratch (IRAMGATE)
#include "../common/json_escape_ctl.h"
#include "../common/unit_text.h" /* UT_ABS: the minimum-temperature detail follows the chosen unit */
#include "readiness_http.h"
#include "safety_trip_words.h"
#include "web_auth_store.h" // FS-02 storage-reset latch
#include "http_auth_disclosure_gate.h" // http_auth_may_disclose()
#include "http_auth_http.h" // kiln_http_register() -- WEB_AUTH_PLAN.md section 5
#include "http_auth_policy_iface.h" // http_auth_policy_web_enabled()

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#include "MAX31856.h"
#include "aux_outputs_cfg.h"
#include "boot_guard.h"
#include "cfg_fs.h"
#include "cfg_fs_mount.h"
#include "crash_report.h"
#include "ct_verify_store.h"
#include "hal_time.h" /* hal_time_now_us(): uptime for safety_link_never_up */
#include "dashboard_http.h"
#include "estop_verification.h"
#include "nvs_report.h"
#include "pico_auto_update_state.h"
#include "profiles_builtin.h"
#include "profiles_http.h"
#include "config_divergence.h"
#include "readiness_gate.h"
#include "ct_topology.h"
#include "safety_cfg_write.h" // ct staged latch
#include "safety_cfg_store.h"
#include "safety_ceiling_sync.h"
#include "startup_faults.h"
#include "ct_leak_alarm.h"
#include "web_encoding.h"
#include "wifi_prov.h"
#include "wifi_provision_http.h"
#include "zones_config_accessors.h"
#include "setup_wizard_progress.h" // WIZ2-R2 M4: the step 4 "zone added" mark

static const char *TAG = "readiness_http";

/* Embedded via EMBED_TXTFILES -- same convention as every other
 * *_page.html in this component. TODO.md 10.6a: embedded pre-gzipped
 * (gzip'd at configure time before idf_component_register runs), hence the
 * "_gz" in both the filename and the generated symbol. */
extern const uint8_t readiness_page_html_gz_start[] asm("_binary_readiness_page_html_gz_start");
extern const uint8_t readiness_page_html_gz_end[] asm("_binary_readiness_page_html_gz_end");

/* readiness_status_t (TODO.md 8.3's four required distinctions: "not_done",
 * "cannot_yet" per bullet 2, "deliberately_off" per bullet 3, and "ok") now
 * lives in readiness_http.h so readiness_commissioning_status() below can be
 * host-tested without esp_http_server. readiness_commissioning_status()
 * likewise lives there as a static inline, so the commissioning item's
 * decision can be tested (test_readiness_commissioning.c) without compiling
 * this file, which pulls in httpd and the whole NVS stack. */

static const char *status_name(readiness_status_t s)
{
    switch (s) {
    case READY_OK: return "ok";
    case READY_NOT_DONE: return "not_done";
    case READY_CANNOT_YET: return "cannot_yet";
    case READY_DELIBERATELY_OFF: return "deliberately_off";
    default: return "unknown";
    }
}

static void json_escape(const char *src, char *out, size_t out_cap)
{
    kiln_json_escape_ctl(src, out, out_cap);
}

/* Bytes held back from the item loop so that, however full the buffer gets,
 * there is always room for the "list was cut short" item below plus the "]}"
 * that closes the document. Sized against those two literals with margin, and
 * asserted against the real thing at the point of use. */
#define READINESS_TRUNC_RESERVE 288u

/* One uniform size for every item's local `detail` buffer. Previously each
 * item picked its own (64..180) by eye, and the recovery-mode item's 112 was
 * one such guess that a clean (non-ccache) build rejected outright: its
 * longest branch is 127 chars + NUL, so -Werror=format-truncation= failed the
 * whole build. Sized from a worst-case audit of EVERY branch of EVERY item,
 * expanding each conversion to its type's maximum width (%u -> 10 digits,
 * %04X -> 8, %s -> its longest literal alternative): the largest is 152 bytes
 * including the NUL (the recovery-mode branch), and three other items
 * (commissioning, safety_trip, safety_context) were also over their own
 * buffers at the range extremes even though today's real values fit. 192
 * clears all of them with ~40 bytes of headroom, so adding a clause to any
 * message does not silently re-open this. Deliberately NOT sized to the
 * current longest string plus one.
 *
 * append_item()'s detail_esc[] is intentionally left at 192 rather than
 * doubled to match: escaping only grows strings containing '"' or '\', which
 * none of these messages contain, json_escape() truncates safely (never
 * overruns), and this runs on the shared 8 KB httpd stack alongside
 * json[4096] -- see the httpd-stack-blob notes; growing frames here is not
 * free. */
/* Body buffer size. Heap-allocated in api_readiness_get_handler() -- see the
 * long comment there for why it must never become a stack array again. */
#define READINESS_JSON_CAP 7168u /* 5120 -> 7168 (WIZ-A1): "blocks_start" on every item (~21 B x ~27) plus the guard_max_ramp item and the
                                    * conditional guard_min_temp item (~400 B), with margin for long details. Heap (persist_scratch_alloc), not
                                    * stack; an item that still does not fit is reported as the visible "checklist incomplete" item, never dropped silently. */

#define READINESS_DETAIL_MAX 192

/* Appends one checklist item object to *o within cap, returning the new
 * offset (unchanged, i.e. truncated, if it would overflow -- same
 * "stop rather than corrupt" convention as every APPEND macro elsewhere in
 * this codebase, just as a plain function since this file builds the array
 * across many small per-item calls rather than one big format string).
 *
 * A dropped item must never be silently dropped: this checklist exists to
 * tell an operator what is NOT ready, so an item that falls off the end reads
 * exactly like an item that passed. *dropped is raised on any overflow and
 * the handler turns it into a visible READY_CANNOT_YET entry.
 *
 * Callers must only clear `first` when the offset actually moved. Clearing it
 * unconditionally meant a dropped FIRST item still armed the separator, and
 * the array opened `[,{...}` -- invalid JSON from a single overflow. */
static size_t append_item(char *json, size_t cap, size_t o, bool first, const char *key, const char *label,
                          readiness_status_t status, const char *detail, const char *fix_url,
                          bool *dropped)
{
    char detail_esc[192];
    json_escape(detail, detail_esc, sizeof(detail_esc));
    if (o >= cap) {
        *dropped = true;
        return o;
    }
    int n = snprintf(json + o, cap - o,
                     "%s{\"key\":\"%s\",\"label\":\"%s\",\"status\":\"%s\",\"detail\":\"%s\","
                     "\"fix_url\":\"%s\",\"blocks_start\":%s%s}",
                     first ? "" : ",", key, label, status_name(status), detail_esc, fix_url,
                     readiness_item_blocks_start(key, status) ? "true" : "false", readiness_item_class_json(key));
    if (n < 0 || (size_t)n >= cap - o) {
        json[o] = '\0'; /* drop the partial object snprintf just wrote */
        *dropped = true;
        return o; /* leave o unchanged -- caller's overflow guard */
    }
    return o + (size_t)n;
}

static esp_err_t api_readiness_get_handler(httpd_req_t *req)
{
    /* thermo_count gates several later items (bullet 2: "order and gate the
     * items rather than presenting a flat list of red crosses") -- read it
     * once up front rather than re-deriving the same gate per item. */
    uint8_t thermo_count = zones_config_get_thermo_count();

    /* 3072 -> 4096, 2026-09-08: four new items (crash_report, recovery_mode,
     * cfg_fs, safety_context) pushed the previous size close enough to
     * READINESS_TRUNC_RESERVE that the truncation notice could plausibly
     * fire on a board with long detail strings on every item.
     *
     * HEAP, not stack, 2026-09-09. This handler runs on the SHARED 8 KB httpd
     * task stack, and a 4096-byte local on it is exactly the "httpd stack
     * blob" class that has already cost this board two panics (see CLAUDE.md).
     * check_httpd_task_stack_budget caught it here at 5408 B against a 4832 B
     * ceiling once e8cfe344 replaced the 18 per-item detail buffers with a
     * uniform READINESS_DETAIL_MAX. The body buffer is the single largest
     * thing in the frame and it is needed exactly once, for the length of one
     * request, so it belongs on the heap; moving it there drops the frame by
     * ~4 KB and leaves real margin rather than squeaking under the ceiling.
     * Do NOT turn this back into an array, and do NOT "fix" a future overrun
     * of this check by shrinking READINESS_DETAIL_MAX -- e8cfe344's audit
     * found four items whose worst case exceeds the old per-item buffers
     * (recovery_mode 152, safety_context 136, safety_commissioned 130,
     * safety_trip 97), so truncating detail text again reintroduces a
     * -Werror=format-truncation build break. */
    char *json = persist_scratch_alloc(READINESS_JSON_CAP);
    if (!json) {
        /* Out of heap is a real, reportable condition on this board (see the
         * DRAM-exhaustion history), not something to paper over with a
         * half-built body. 503 tells the page to say so. */
        ESP_LOGE(TAG, "readiness body alloc (%u B) failed", (unsigned)READINESS_JSON_CAP);
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"error\":\"out of memory building readiness report\"}");
    }
    size_t o = 0;
    int n = snprintf(json, READINESS_JSON_CAP, "{\"items\":[");
    o = (n < 0 || (size_t)n >= READINESS_JSON_CAP) ? READINESS_JSON_CAP - 1 : (size_t)n;
    bool first = true;

    /* The item loop may only use the buffer up to item_cap; the rest is held
     * for the truncation notice and the closing "]}", so neither can itself be
     * the thing that gets truncated. */
    bool dropped = false;
    const size_t item_cap = READINESS_JSON_CAP - READINESS_TRUNC_RESERVE;

    /* 1. Network configured. AP-only is an explicit, recordable choice
     * (wifi_prov.c's mode model -- "AP only, forever, by user choice"), not
     * an unfinished home-network setup, so it is reported as deliberately
     * off rather than nagged. */
    {
        wifi_prov_mode_t mode = wifi_prov_get_mode();
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (mode == WIFI_PROV_MODE_AP) {
            st = READY_DELIBERATELY_OFF;
            snprintf(detail, sizeof(detail), "AP-only mode chosen -- no home network join attempted");
        } else {
            wifi_prov_saved_network_t saved[1];
            size_t saved_count = 0;
            wifi_prov_get_saved_networks(saved, 1, &saved_count);
            if (saved_count > 0) {
                st = READY_OK;
                snprintf(detail, sizeof(detail), "home network saved");
            } else {
                st = READY_NOT_DONE;
                snprintf(detail, sizeof(detail), "no network saved yet -- AP-only until one is added");
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "network", "Network configured", st, detail, "/wifi", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 2. Zone count and channel assignment. Gates almost everything below --
     * relay assignment, control mode, guard limits, calibration, and
     * autotune are all meaningless before the board knows how many zones
     * exist (bullet 2's example is literally this one). */
    {
        readiness_status_t st = thermo_count > 0 ? READY_OK : READY_NOT_DONE;
        char detail[READINESS_DETAIL_MAX];
        snprintf(detail, sizeof(detail), "%u of %u zones configured", thermo_count,
                 (unsigned)MAX31856_CHANNEL_COUNT);
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "thermo_count", "Zones (count and channel assignment)", st,
                        detail, "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 3. Relays assigned to zones. */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else {
            uint8_t assigned = 0, first_missing = 0xFFu;
            for (uint8_t i = 0; i < thermo_count; i++) {
                uint8_t mask = 0;
                (void)zones_config_get_relay_mask(i, &mask);
                zone_type_t zt = ZONE_TYPE_HEATER;
                (void)zones_config_get_zone_type(i, &zt);
                zone_control_mode_t cm = ZONE_CONTROL_MODE_OFF;
                (void)zones_config_get_control_mode(i, &cm);
                /* WIZ-A1 ruling 11: a heating zone with control on and no relay is NOT done. SPARE_RELAY_ONOFF_PLAN.md sec 10: a
                 * monitor-only zone (its relay converted to an aux output, recognised by the aux entry that names the zone) is
                 * complete as it stands, and so is a heater whose control is off. */
                bool converted = false;
                for (uint8_t r = 1; r <= KILN_IO_RELAY_COUNT && !converted; r++) {
                    aux_output_t ax;
                    converted = aux_outputs_cfg_get(r, &ax) && ax.enabled && ax.tc_zone == i;
                }
                if (readiness_zone_relay_ok(zt == ZONE_TYPE_HEATER, cm != ZONE_CONTROL_MODE_OFF, mask != 0, converted)) {
                    assigned++;
                } else if (first_missing == 0xFFu) {
                    first_missing = i;
                }
            }
            st = (assigned == thermo_count) ? READY_OK : READY_NOT_DONE;
            if (first_missing != 0xFFu) {
                snprintf(detail, sizeof(detail), "%u of %u zones have a relay assigned; zone %u has none, so it cannot heat. Choose one in Setup, step 6",
                         assigned, thermo_count, (unsigned)first_missing + 1u);
            } else {
                snprintf(detail, sizeof(detail), "%u of %u zones have a relay assigned", assigned, thermo_count);
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "relays_assigned", "Relays assigned to zones", st, detail,
                        "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 4. Control mode chosen per zone. NOTE: zone_control_mode_t's OFF
     * (0) is BOTH the zero-initialized default of an untouched zone AND a
     * legitimate operator choice ("a zone the board supports but the kiln
     * doesn't use" -- zones_http.h's own doc comment on the enum). There is
     * no separate "chosen" bit for this field the way there is for
     * max_temp_c/cross_zone_max_delta_c, so this item cannot honestly tell
     * "never touched" from "deliberately left off" -- it is reported ok as
     * soon as the zone exists, since every value the field can hold
     * (including 0) is a real, actionable mode. This is a known gap (see
     * TODO.md 8.3's honesty note); closing it would need a persisted
     * "mode explicitly set" flag this pass does not add. */
    {
        char detail[READINESS_DETAIL_MAX];
        /* Per zone, OFF is a legitimate choice and this item says so. If EVERY zone is OFF the board cannot heat at all, and
         * reporting that as "ok" is what let a bench firing run its full length with a climbing target and no relay ever
         * closing while this page said the board was ready. A heater zone with a relay that is OFF next to heating ones is
         * named (WIZ2-R2 M4): not_done only while step 4 still carries the "zone added" mark. */
        uint8_t heating = 0, off_heater_mask = 0;
        for (uint8_t i = 0; i < thermo_count && i < 8u; i++) {
            zone_control_mode_t m = ZONE_CONTROL_MODE_OFF;
            bool have = zones_config_get_control_mode(i, &m);
            zone_type_t zt = ZONE_TYPE_HEATER;
            (void)zones_config_get_zone_type(i, &zt);
            uint8_t rmask = 0;
            (void)zones_config_get_relay_mask(i, &rmask);
            if (have && m != ZONE_CONTROL_MODE_OFF) {
                heating++;
            } else if (zt == ZONE_TYPE_HEATER && rmask != 0u) {
                off_heater_mask |= (uint8_t)(1u << i);
            }
        }
        setup_wizard_step_t s4;
        bool zone_added = setup_wizard_progress_get_step(4, &s4) == ESP_OK && s4.state == SETUP_WIZ_STEP_PENDING &&
                          strcmp(s4.note, READINESS_STEP4_ZONE_ADDED_NOTE) == 0;
        readiness_status_t st = readiness_control_mode_status(thermo_count, heating, off_heater_mask, zone_added, detail,
                                                              sizeof(detail));
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "control_mode", "Control mode chosen per zone", st, detail,
                        "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 5. Guard limits (max_temp_c). TODO.md 96's reconciliation
     * (2026-09-06): max_temp_c == 0 on a zone that CANNOT heat
     * (control_mode == OFF) is a legitimate, permanent choice -- that zone
     * will never command a relay, so it needs no ceiling and is reported
     * deliberately_off. On a zone that CAN heat, max_temp_c == 0 means
     * "uncommissioned", and profile_executor_run()'s guard-5 refusal
     * (zones_config_accessors.h's doc comment on zones_config_get_temp_limits)
     * already refuses to start ANY firing while such a zone is active -- so
     * reporting that state as ok/deliberately_off here, as a prior version
     * of this item did, told the operator the board was ready when starting
     * a firing would immediately be refused. Such a zone is now reported
     * not_done instead. */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else {
            uint8_t set_count = 0, off_unset_count = 0, heating_unset_count = 0;
            for (uint8_t i = 0; i < thermo_count; i++) {
                float max_c = 0.0f, min_c = 0.0f;
                zones_config_get_temp_limits(i, &max_c, &min_c);
                if (max_c > 0.0f || !zone_needs_ceiling(i)) { /* WIZ-A1 ruling 7: a vent or fan without a thermocouple needs none */
                    set_count++;
                    continue;
                }
                zone_control_mode_t m = ZONE_CONTROL_MODE_OFF;
                if (zones_config_get_control_mode(i, &m) && m != ZONE_CONTROL_MODE_OFF) {
                    heating_unset_count++;
                } else {
                    off_unset_count++;
                }
            }
            st = readiness_guard_max_temp_status(thermo_count, set_count, heating_unset_count);
            if (st == READY_NOT_DONE) {
                snprintf(detail, sizeof(detail),
                         "%u zone(s) can heat but have no Max temp ceiling -- starting a firing will be refused",
                         (unsigned)heating_unset_count);
            } else if (st == READY_OK) {
                snprintf(detail, sizeof(detail), "all %u zones have an explicit Max temp ceiling",
                         thermo_count);
            } else {
                snprintf(detail, sizeof(detail),
                         "%u zone(s) have Max temp 0, but all are OFF and cannot heat",
                         (unsigned)off_unset_count);
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "guard_max_temp", "Guard limits (Max temp)", st, detail,
                        "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 5a. Maximum heating speed (WIZ-A1 ruling 12, CR MED-3 family). profile_executor_run() refuses a start on a driven heater zone whose
     * Max ramp rate is 0; this reports the same fact through the same accessor. Zones the executor does not drive (on/off devices,
     * monitor-only zones) and zones whose control is OFF are not counted: the item applies to the zones that heat. */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else {
            uint8_t considered = 0, ok = 0, first_missing = 0xFFu;
            for (uint8_t i = 0; i < thermo_count; i++) {
                zone_control_mode_t cm = ZONE_CONTROL_MODE_OFF;
                if (zone_is_on_off(i) || zone_is_monitor_only(i) || !zones_config_get_control_mode(i, &cm) ||
                    cm == ZONE_CONTROL_MODE_OFF) {
                    continue;
                }
                considered++;
                if (zones_config_max_ramp_is_set(i)) {
                    ok++;
                } else if (first_missing == 0xFFu) {
                    first_missing = i;
                }
            }
            st = readiness_zone_count_status(considered, ok);
            if (st == READY_NOT_DONE) {
                snprintf(detail, sizeof(detail),
                         "zone %u has no maximum heating speed -- starting a firing will be refused. Set it in Setup, step 7",
                         (unsigned)first_missing + 1u);
            } else if (st == READY_OK) {
                snprintf(detail, sizeof(detail), "all %u heating zones have a maximum heating speed", considered);
            } else {
                snprintf(detail, sizeof(detail), "no zone heats, so no heating speed is needed");
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "guard_max_ramp", "Guard limits (Max heating speed)", st, detail,
                        "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 5b. Minimum temperature above 0 (WIZ-A1 ruling 4). Listed only while a stored zone minimum is above 0 C: the guard trips at once at or
     * below it, so every cold firing would end in a fault. The zones POST refuses a new one; this names an older stored one. */
    {
        uint8_t bad_zone = 0xFFu;
        float bad_c = 0.0f;
        for (uint8_t i = 0; i < thermo_count && bad_zone == 0xFFu; i++) {
            float max_c = 0.0f, min_c = 0.0f;
            if (zones_config_get_temp_limits(i, &max_c, &min_c) && readiness_min_temp_is_bad(min_c)) {
                bad_zone = i;
                bad_c = min_c;
            }
        }
        if (bad_zone != 0xFFu) {
            char detail[READINESS_DETAIL_MAX];
            snprintf(detail, sizeof(detail),
                     "Zone %u has a minimum temperature of %.0f" UT_ABS ", above 0" UT_ABS ": every cold firing would end in a fault. "
                     "Set it to 0" UT_ABS " or lower in Setup, step 7",
                     (unsigned)bad_zone + 1u, (double)bad_c);
            size_t before_o = o;
            o = append_item(json, item_cap, o, first, "guard_min_temp", "Guard limits (Min temp)", READY_NOT_DONE, detail,
                            "/settings/zones", &dropped);
            if (o != before_o) {
                first = false;
            }
        }
    }

    /* 6. Cross-zone plausibility guard (guard 8). Same 0-is-deliberate
     * convention as max_temp_c above, per zones_http.h's doc comment on
     * cross_zone_max_delta_c -- and it needs >=2 zones reporting to mean
     * anything at all (zones_http.h: "stays inert on a single-zone kiln"). */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        /* WIZ-A1 ruling 12: the guard compares thermocouple zones with each other (an on/off device is not a peer, thermal_guard.c), so
         * it applies from two such zones up. One zone is a finished setup with the guard deliberately off, not one that waits for
         * something: CANNOT_YET kept the wizard at "Setup NOT complete" on every one-zone kiln. No zone at all still waits. */
        uint8_t peers = 0;
        for (uint8_t i = 0; i < thermo_count; i++) {
            if (!zone_is_on_off(i)) {
                peers++;
            }
        }
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else if (peers < 2) {
            st = READY_DELIBERATELY_OFF;
            snprintf(detail, sizeof(detail), "not used: it compares zones with each other, and this kiln has one zone");
        } else {
            uint8_t set_count = 0;
            for (uint8_t i = 0; i < thermo_count; i++) {
                float delta = 0.0f;
                if (!zone_is_on_off(i) && zones_config_get_cross_zone_delta(i, &delta) && delta > 0.0f) {
                    set_count++;
                }
            }
            if (set_count == 0) {
                st = READY_DELIBERATELY_OFF;
                snprintf(detail, sizeof(detail), "Cross-zone plausibility is 0 (guard disabled) on all zones");
            } else {
                st = READY_OK;
                snprintf(detail, sizeof(detail), "%u of %u zones have the guard configured", set_count,
                         peers);
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "guard_cross_zone", "Cross-zone plausibility guard", st,
                        detail, "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 7. Thermocouple calibration offsets. The storage cannot tell "never
     * looked at" from "looked at and correctly left at zero" -- cal_offset_c
     * has no separate reviewed bit -- and a thermocouple that reads true
     * genuinely needs no offset. So an all-zero result is NOT an unfinished
     * task: there is no action the operator must take, and reporting
     * not_done for it (as this item used to) told them to go do something
     * that does not exist.
     *
     * Chosen fix: report it accurately as an informational state and rename
     * the item after what is actually being reported. The alternative --
     * persisting a real "offsets reviewed" acknowledgement in kiln_nvs when
     * the zones page is saved -- would be strictly more informative, but it
     * buys a new NVS key, a migration for every board already in the field
     * (all of which would read back "never reviewed" and start nagging), and
     * a write coupling from zones_http.c into this module, all to add a
     * checkbox to a low-stakes, non-safety item that gates nothing. Not
     * worth it; if a "first-run walkthrough" ever needs that bit, that is
     * the feature to add it with.
     *
     * deliberately_off is the closest of the four existing states: nothing
     * is missing and no red cross is warranted. */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else {
            /* There is no standalone zones_config_get_cal() getter -- reuse
             * zones_config_apply_cal(), which returns raw_c + cal_offset_c
             * (zones_http.c), against a raw_c of 0 to recover the offset
             * itself without needing a new accessor. */
            uint8_t cal_count = 0;
            for (uint8_t i = 0; i < thermo_count; i++) {
                float cal = zones_config_apply_cal(i, 0.0f);
                if (cal != 0.0f) {
                    cal_count++;
                }
            }
            if (cal_count > 0) {
                st = READY_OK;
                snprintf(detail, sizeof(detail), "%u of %u zones have a calibration offset applied",
                         cal_count, thermo_count);
            } else {
                st = READY_DELIBERATELY_OFF;
                snprintf(detail, sizeof(detail),
                         "no offsets applied -- correct if your thermocouples read true");
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "calibration", "Thermocouple calibration offsets", st,
                        detail, "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 8. At least one profile available to fire. The 28 shipped schedules
     * (profiles_builtin.c) are as runnable as a user's own saved slots, so a
     * board straight out of the box already satisfies this -- counting only
     * user slots, as this item used to, told operators to go create a
     * profile while a full catalogue sat on the /profiles page. Hidden
     * built-ins do not count: hiding is the user's way of removing one from
     * their listings, and something they cannot see is not something they
     * can pick and fire.
     *
     * Renamed from "At least one fire profile saved" for the same reason:
     * the thing satisfying it is shipped, not saved. */
    {
        uint8_t saved = 0;
        for (uint8_t id = 0; id < PROFILES_MAX_COUNT; id++) {
            profile_t p;
            if (profiles_http_get(id, &p)) {
                saved++;
            }
        }
        uint16_t builtin_visible = 0;
        for (size_t i = 0; i < g_builtin_profile_count; i++) {
            uint8_t id = (uint8_t)(PROFILE_BUILTIN_ID_BASE + i);
            if (!profiles_builtin_is_hidden(id)) {
                builtin_visible++;
            }
        }
        bool any = (saved > 0) || (builtin_visible > 0);
        char detail[READINESS_DETAIL_MAX];
        if (!any) {
            snprintf(detail, sizeof(detail),
                     "no profiles saved and every shipped schedule has been removed");
        } else {
            snprintf(detail, sizeof(detail), "%u saved, %u shipped schedule%s available", saved,
                     (unsigned)builtin_visible, builtin_visible == 1 ? "" : "s");
        }
        readiness_status_t st = any ? READY_OK : READY_NOT_DONE;
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "profile_saved",
                        "At least one fire profile available", st, detail, "/profiles", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 9. Autotune run per zone, or gains entered by hand -- either counts,
     * per TODO.md 8.3's own wording ("or gains entered by hand"). */
    {
        readiness_status_t st;
        char detail[READINESS_DETAIL_MAX];
        if (thermo_count == 0) {
            st = READY_CANNOT_YET;
            snprintf(detail, sizeof(detail), "set up zones first");
        } else {
            /* WIZ-A1 ruling 12 (CR MED-3): the executor's own test, zones_config_pid_is_set() (profile_executor_run.c decision 71),
             * and only for the zones it asks it of: a driven heater under PID control. An on/off device, a monitor-only zone and
             * a BANGBANG or OFF zone have no gains to set, so they are not counted. A stored kiln model does not stand in for
             * gains: a start with gains 0 is refused whatever the model says. */
            uint8_t tuned = 0, considered = 0;
            for (uint8_t i = 0; i < thermo_count; i++) {
                zone_control_mode_t cm = ZONE_CONTROL_MODE_OFF;
                (void)zones_config_get_control_mode(i, &cm);
                if (zone_is_on_off(i) || zone_is_monitor_only(i) || (cm != ZONE_CONTROL_MODE_PID && cm != ZONE_CONTROL_MODE_PID_FUZZY)) {
                    continue;
                }
                considered++;
                if (zones_config_pid_is_set(i)) {
                    tuned++;
                }
            }
            st = readiness_zone_count_status(considered, tuned);
            if (st == READY_DELIBERATELY_OFF) {
                snprintf(detail, sizeof(detail), "no zone uses PID control, so no gains are needed");
            } else {
                snprintf(detail, sizeof(detail), "%u of %u PID zones have gains", tuned, considered);
            }
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "autotune", "Autotune run (or gains by hand)", st,
                        detail, "/settings/zones#azAutotuneCard", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10. Hardware present and answering. Mirrors /api/status's io_ready/
     * thermo_ready/safety_ready exactly (dashboard_http_get_hw_ready()). */
    {
        bool io_ready = false, thermo_ready = false, safety_ready = false;
        dashboard_http_get_hw_ready(&io_ready, &thermo_ready, &safety_ready);
        readiness_status_t st = (io_ready && thermo_ready && safety_ready) ? READY_OK : READY_NOT_DONE;
        char detail[READINESS_DETAIL_MAX];
        snprintf(detail, sizeof(detail), "io=%s thermo=%s safety=%s", io_ready ? "up" : "down",
                 thermo_ready ? "up" : "down", safety_ready ? "up" : "down");
        /* fix_url used to be "/" -- owner report: "the ready to fire hardware
         * connected item just takes me to the main page." "/" is a real,
         * registered route (wifi_provision_http.c's index_get_handler(), the
         * dashboard), so this never 404'd or looked broken; it just landed
         * somewhere that cannot help diagnose which of io/thermo/safety is
         * down. "/diagnostics" is the actual system-health hub for exactly
         * this (diagnostics_http.c: ESP + board-health info, plus links to
         * /diagnostics/thermo and /safety for the per-subsystem detail this
         * item's own `detail` string already breaks io/thermo/safety out
         * into). */
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "hardware", "Hardware present and answering", st, detail,
                        "/diagnostics", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10a. Safety processor commissioned. Added 2026-08-22: the whole
     * commissioning parameter set (trip thresholds, TC type, guard limits --
     * COMMISSIONING.md sec 2.1) could be entirely unset and this page still
     * showed every light green, because nothing here ever asked. That is the
     * worst possible omission on a readiness page: the safety processor is
     * the thing that stops a runaway, and an uncommissioned one has no
     * thresholds to trip on.
     *
     * cached_crc == 0 means "never fetched a config from the Pico" -- 0 is
     * never a real CRC, so it doubles as "never commissioned"
     * (safety_cfg_store.h's own note on the sentinel). A param reading
     * set == false is one the Pico has no value for; the sec-1 fields with
     * no compiled-in default read exactly this way until an operator sets
     * them, so any unset param means commissioning is genuinely incomplete
     * rather than merely un-refetched.
     *
     * Reported cannot_yet (not not_done) when the safety link is down: with
     * no link the ESP cannot tell an uncommissioned Pico from one it simply
     * has not talked to yet, and nagging about a task the operator cannot
     * perform right now is what READY_CANNOT_YET exists for. */
    {
        bool io_ready = false, thermo_ready = false, safety_ready = false;
        dashboard_http_get_hw_ready(&io_ready, &thermo_ready, &safety_ready);

        char detail[READINESS_DETAIL_MAX];
        uint16_t cached_crc = safety_cfg_store_cached_crc();
        size_t count = safety_cfg_store_param_count();

        /* ct_installed (param id 0x0109) gates whether ct_channel_map[0..2]
         * and i_normal_a[0..2] are applicable -- see
         * readiness_param_required_for_commissioning()'s comment. Default to
         * 1 (installed) per config_store.c's own safe-direction rule: an
         * unset/unfetched ct_installed must never relax the six CT params'
         * requirement, only an explicit 0 does. */
        uint8_t ct_installed_value = 1;
        /* ct_topology (0x031F): 0 (per_zone, the safe default) unless an
         * explicit, set value says otherwise -- see
         * readiness_param_required_for_commissioning()'s comment. Same
         * param id and idiom as zone_cfg_committed_ct_topology()
         * (zones_current_sweep_task.c) and dashboard_ct_topology_is_summed()
         * (dashboard_status_http.c). */
        uint8_t ct_topology_value = 0;
        bool k_ct_positive[3] = { false, false, false };
        uint8_t zone_ct_channel[3] = { 0, 0, 0 };
        bool zone_ct_map_set = false;
        for (size_t i = 0; i < count; i++) {
            safety_cfg_param_t p;
            if (!safety_cfg_store_get_by_index(i, &p)) {
                continue;
            }
            if (p.param_id == 0x0109u && p.set) {
                ct_installed_value = p.value.u8_val;
            } else if (p.param_id == 0x031Fu && p.set) {
                ct_topology_value = p.value.u8_val;
            } else if (p.param_id >= 0x0308u && p.param_id <= 0x030Au) {
                k_ct_positive[p.param_id - 0x0308u] = p.set && p.value.f32_val > 0.0f;
            } else if (p.param_id >= 0x0320u && p.param_id <= 0x0322u && p.set) {
                zone_ct_channel[p.param_id - 0x0320u] = p.value.u8_val;
                zone_ct_map_set = true;
            }
        }
        /* ctfx LOW-3: name the fitted-but-uncalibrated CT channel(s) that keep
         * the Pico's S9 warn-only. */
        /* Which CT channels are fitted uses the derived topology (ct_topology.h). Whether the map is REQUIRED mirrors
         * the Pico (config_params_all_required_set): the raw committed 0x031F, not the derived value -- e.g. map
         * {0,0,0} reads 0x031F=1 on the Pico (not identity) yet is not "summed" for fitted channels. */
        uint8_t raw_topology_value = ct_topology_value;
        ct_topology_value = ct_topology_committed_summed(NULL, NULL) ? 1u : 0u;
        uint8_t uncal_mask = readiness_uncalibrated_fitted_ct_mask(ct_installed_value, ct_topology_value,
                                                                   zone_ct_map_set, zone_ct_channel, k_ct_positive);

        size_t applicable = 0;
        size_t unset = 0;
        size_t excluded = 0;
        for (size_t i = 0; i < count; i++) {
            safety_cfg_param_t p;
            if (!safety_cfg_store_get_by_index(i, &p)) {
                continue;
            }
            if (!readiness_param_required_for_commissioning(p.param_id, ct_installed_value, raw_topology_value)) {
                excluded++;
                continue;
            }
            applicable++;
            if (!p.set) {
                unset++;
            }
        }

        readiness_status_t st = readiness_commissioning_status(safety_ready, cached_crc, unset, applicable);

        if (cached_crc == 0) {
            snprintf(detail, sizeof(detail), "%s",
                     safety_ready ? "no commissioning values have ever been read from the safety processor"
                                  : "safety link is down -- cannot tell uncommissioned from unread");
        } else if (unset == 0 && excluded == 0) {
            snprintf(detail, sizeof(detail), "all %u safety parameters have values (config_crc 0x%04X)",
                     (unsigned)count, (unsigned)cached_crc);
        } else if (unset == 0) {
            snprintf(detail, sizeof(detail),
                     "all %u applicable safety parameters have values (%u not applicable to this hardware "
                     "config, config_crc 0x%04X)",
                     (unsigned)applicable, (unsigned)excluded, (unsigned)cached_crc);
        } else {
            snprintf(detail, sizeof(detail), "%u of %u applicable safety parameters still have no value",
                     (unsigned)unset, (unsigned)applicable);
        }
        if (cached_crc != 0 && uncal_mask != 0u) {
            size_t dl = strlen(detail);
            snprintf(detail + dl, sizeof(detail) - dl,
                     "; fitted CT channel%s%s%s%s uncalibrated (no k_ct_v_per_a): S9 stays warn-only",
                     ((uncal_mask & (uncal_mask - 1u)) != 0u) ? "s" : "", (uncal_mask & 1u) ? " 0" : "",
                     (uncal_mask & 2u) ? " 1" : "", (uncal_mask & 4u) ? " 2" : "");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "safety_commissioned", "Safety processor commissioned", st,
                        detail, "/safety/commissioning", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10a2. Safety ceiling matches the ESP's. 2026-09-14 owner decision:
     * "the Pico ceiling must ALWAYS equal the ESP's, there should never be
     * a way that the pico is not armed" -- supersedes the older "never
     * TIGHTER than the ESP" invariant (safety_ceiling_policy.h). The write
     * path (safety_ceiling_sync_reconcile_on_link_up(), run every
     * safety_poll_task tick) already keeps the two converged in the
     * ordinary case; this item is the fail-safe backstop for every case it
     * cannot cover synchronously -- a lowering reconcile that could not
     * confirm (deliberately best-effort, non-blocking at the write layer),
     * a Pico that has not been fetched yet this boot, or any other reason
     * the two have drifted apart in EITHER direction. Divergence is
     * reported here, not silently logged, and blocks a firing start the
     * same way "Safety processor commissioned" already does. */
    {
        bool io_ready = false, thermo_ready = false, safety_ready = false;
        dashboard_http_get_hw_ready(&io_ready, &thermo_ready, &safety_ready);

        char divergence_reason[CONFIG_DIVERGENCE_REASON_MAX];
        bool diverged = safety_ceiling_sync_is_diverged(divergence_reason, sizeof(divergence_reason));
        readiness_status_t st = readiness_ceiling_match_status(safety_ready, diverged);
        char detail[READINESS_DETAIL_MAX];
        if (!diverged) {
            snprintf(detail, sizeof(detail), "%s", "the safety processor's ceiling matches the ESP's zone config");
        } else if (!safety_ready) {
            snprintf(detail, sizeof(detail), "%s",
                     "safety link is down -- cannot confirm the safety processor's ceiling");
        } else {
            /* Explicit width bound on the %s so the compiler can prove this
             * fits `detail` -- divergence_reason is itself sized to
             * CONFIG_DIVERGENCE_REASON_MAX (160), which combined with the
             * fixed suffix below can exceed READINESS_DETAIL_MAX (192) and
             * trips -Werror=format-truncation without the bound. */
            snprintf(detail, sizeof(detail), "%.130s (MISMATCH, heaters disabled)", divergence_reason);
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "safety_ceiling_match", "Safety ceiling matches the ESP's", st,
                        detail, "/safety/commissioning", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10a3. Pico auto-update. docs/PICO_AUTO_UPDATE.md owner decision:
     * "on an unrecoverable version mismatch the ESP refuses to fire until
     * matched" -- same shape as safety_ceiling_match immediately above (a
     * live verdict computed once elsewhere, displayed and blocked on here
     * without recomputing it). pico_auto_update_state_is_blocking() reads
     * true only once the boot-time auto-update path has exhausted its
     * attempt budget on an unrecoverable mismatch (docs/PICO_AUTO_UPDATE_
     * PLAN.md's ABANDONED_* causes); an in-progress retry is not blocking. */
    {
        bool blocked = pico_auto_update_state_is_blocking();
        bool warning = pico_auto_update_state_is_warning();
        /* check_readiness_gate_display_agreement.py requires this item's
         * rendered status to be computed by calling readiness_pico_update_
         * status() directly, not merely by a header helper that wraps it --
         * so the warning overlay is applied AFTER that call, never in place
         * of it. readiness_pico_update_status(blocked) alone already gives
         * READY_NOT_DONE iff blocked, matching the gate's own predicate
         * exactly; the warning can only ever promote an otherwise-OK result
         * to READY_CANNOT_YET, never touch a blocked result. */
        readiness_status_t st = readiness_pico_update_status(blocked);
        if (!blocked && warning) {
            st = READY_CANNOT_YET;
        }
        char detail[READINESS_DETAIL_MAX];
        if (blocked && pico_auto_update_state_is_post_install_hold()) {
            /* OTA review M3: the short post-install hold (bounded ~3 min), not a failed update. */
            snprintf(detail, sizeof(detail), "%.190s", pico_auto_update_state_reason());
        } else if (blocked) {
            snprintf(detail, sizeof(detail), "%s",
                     "safety processor firmware VERSION MISMATCH could not be auto-updated");
        } else if (warning) {
            /* 2026-09-20 owner decision (option c): budget-spent is a
             * WARNING, not a block -- see readiness_pico_update_display_
             * status()'s own comment. pico_auto_update_state_warning_reason()
             * already names the attempt count and commit. */
            snprintf(detail, sizeof(detail), "%.190s", pico_auto_update_state_warning_reason());
        } else if (pico_auto_update_state_decision_is_match()) {
            /* Bug found 2026-09-21 (bench triage): this branch used to be an
             * unconditional else claiming "matches" for every non-blocking,
             * non-warning outcome -- including LINK_DOWN, DEFER_FIRING, an
             * in-progress attempt, and the boot task never having decided
             * anything at all this boot. Only a genuine identity match earns
             * this sentence; every other case below reports the real
             * decision string instead. See pico_auto_update_state.h's
             * comment on pico_auto_update_state_set_last_decision(). */
            snprintf(detail, sizeof(detail), "%s", "the safety processor's firmware version matches");
        } else if (pico_auto_update_state_last_decision()[0] != '\0') {
            snprintf(detail, sizeof(detail), "%.190s", pico_auto_update_state_last_decision());
        } else {
            snprintf(detail, sizeof(detail), "%s",
                     "the safety processor's firmware version has not been evaluated yet this boot");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "pico_update", "Safety processor firmware version", st,
                        detail, "/ota", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10a4. CT attribution. docs/CT_ATTRIBUTION_VERIFICATION.md: proof
     * that each current clamp sits on the conductor the configuration names,
     * which is what the over-current guard's whole meaning rests on. Same
     * shape as the two items above -- one verdict, computed once by
     * ct_verify_current_fact(), displayed here and blocked on by
     * readiness_gate.c without either of them recomputing it.
     *
     * Every fact gets its OWN sentence. INCONCLUSIVE in particular must
     * never be worded like a pass: on this ~4 W bench fixture it is the only
     * outcome the hardware can produce (each zone draws about 23 mA against
     * a ~45 mA sweep noise floor), so an operator who reads it as "fine"
     * would be reading the normal case as proof, which is exactly the
     * unearned green verdict this feature exists to remove. */
    {
        readiness_ct_attribution_fact_t fact =
            (readiness_ct_attribution_fact_t)ct_verify_current_fact();
        readiness_status_t st = readiness_ct_attribution_status(fact);
        char detail[READINESS_DETAIL_MAX];
        switch (fact) {
        case READINESS_CT_ATTR_NOT_INSTALLED:
            snprintf(detail, sizeof(detail), "%s", "no current transformers are fitted, so there is nothing to attribute");
            break;
        case READINESS_CT_ATTR_PASS:
            snprintf(detail, sizeof(detail), "%s", "every zone's current appeared on the CT channel the config names");
            break;
        case READINESS_CT_ATTR_FAIL:
            snprintf(detail, sizeof(detail), "%s", "a zone's current appeared on the WRONG CT channel -- move the clamp and re-run the sweep");
            break;
        case READINESS_CT_ATTR_STALE:
            snprintf(detail, sizeof(detail), "%s", "the CT configuration changed since the last check -- re-run the sweep to re-take it");
            break;
        case READINESS_CT_ATTR_INCONCLUSIVE:
            snprintf(detail, sizeof(detail), "%s", "the load drew too little current to tell the channels apart -- NOT a pass, just no evidence");
            break;
        case READINESS_CT_ATTR_NEVER_RUN:
        default:
            snprintf(detail, sizeof(detail), "%s", "the CT attribution check has never run on this board");
            break;
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "ct_attribution", "CT clamp attribution", st,
                        detail, "/setup", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 10b. Safety processor trip status. 2026-09-08 live dry run
     * (docs/audits/setup_wizard_live_dryrun_2026-09-08.md) found the wizard
     * reporting complete=true, reasons=[] on a board with S5 actively
     * latched (diag_trip_mask nonzero): item 10 above only asks whether the
     * safety link is UP, never whether the processor on the other end is
     * currently refusing to let the board heat. See
     * readiness_safety_trip_status()'s doc comment in readiness_http.h for
     * the full reasoning; this is deliberately its own item rather than
     * folded into item 10, because "hardware answering" and "hardware
     * currently vetoing a firing" are different facts an operator needs to
     * tell apart from the detail string alone. */
    {
        bool link_up = false;
        uint16_t trip_mask = 0;
        dashboard_http_get_safety_trip(&link_up, &trip_mask);
        readiness_status_t st = readiness_safety_trip_status(link_up, trip_mask);
        char detail[READINESS_DETAIL_MAX];
        if (!link_up) {
            snprintf(detail, sizeof(detail), "safety link is down -- cannot tell tripped from unknown");
        } else if (trip_mask != 0u) {
            int n = snprintf(detail, sizeof(detail), "safety trip latched (diag_trip_mask 0x%04X): ",
                             (unsigned)trip_mask);
            if (n > 0 && (size_t)n < sizeof(detail)) {
                safety_trip_mask_words(trip_mask, detail + n, sizeof(detail) - (size_t)n);
            }
        } else {
            snprintf(detail, sizeof(detail), "no guard is currently tripped");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "safety_trip", "Safety processor trip status", st, detail,
                        "/safety", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 11. Storage sections compatible -- the zones_config_valid flag (TODO.md
     * 8.2) plus every NVS partition's present/mounted state (nvs_report.c). */
    {
        bool zones_valid = zones_config_is_valid();
        size_t nvs_count = 0;
        const nvs_report_section_t *sections = nvs_report_get(&nvs_count);
        bool all_mounted = true;
        char bad_name[32] = "";
        for (size_t i = 0; i < nvs_count; i++) {
            if (!sections[i].present || !sections[i].mounted) {
                all_mounted = false;
                strncpy(bad_name, sections[i].name, sizeof(bad_name) - 1);
                break;
            }
        }
        /* A stored zone-zone relay overlap loads (legal before B1) but blocks a firing start. */
        char zone_conflict[96];
        bool has_conflict = zones_valid && zones_config_get_live_conflict(zone_conflict, sizeof(zone_conflict));
        readiness_status_t st = readiness_zones_storage_status(zones_valid, all_mounted, has_conflict);
        char detail[READINESS_DETAIL_MAX];
        if (has_conflict) {
            snprintf(detail, sizeof(detail), "%s; fix on the zones page", zone_conflict);
        } else if (!zones_valid) {
            zones_cfg_load_fault_t zfault;
            bool has_fault = zones_config_get_load_fault(&zfault);
            readiness_zones_storage_detail(detail, sizeof(detail), has_fault, zfault.reason);
        } else if (!all_mounted) {
            snprintf(detail, sizeof(detail), "NVS partition '%s' is not present/mounted", bad_name);
        } else {
            snprintf(detail, sizeof(detail), "all storage sections mounted, zone config valid");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "storage", "Storage sections compatible", st, detail,
                        "/settings/zones", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 12. Unacknowledged crash report. 2026-09-08 follow-on to the
     * safety_trip item above: capability_preflight (tools/PcTools) already
     * refuses to start a run on a board with an unacknowledged crash, but
     * this page never asked, so readiness could show every light green
     * while a different layer was already refusing. See
     * readiness_crash_report_status()'s doc comment in readiness_http.h. */
    {
        crash_report_record_t rec;
        bool have_record = crash_report_get(&rec);
        bool acknowledged = have_record && rec.acknowledged != 0;
        readiness_status_t st = readiness_crash_report_status(have_record, acknowledged);
        char detail[READINESS_DETAIL_MAX];
        /* 2026-09-17 disclosure fix: see readiness_crash_report_detail()'s
         * doc comment in readiness_http.h for the full reasoning (why this
         * route stays OPEN, why the item's existence is never hidden, and
         * why may_disclose is a disjunction, not `&&`, with the enabled
         * check). 2026-09-17 adversarial-review follow-up: composed via the
         * shared http_auth_may_disclose() rather than spelled out inline --
         * see http_auth_disclosure_gate.h's header comment for why. Do not
         * re-inline the disjunction here. */
        bool may_disclose = http_auth_may_disclose(req);
        readiness_crash_report_detail(have_record, acknowledged, may_disclose,
                                      have_record ? rec.exc_cause_str : NULL,
                                      have_record ? rec.exc_task : NULL, detail, sizeof(detail));
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "crash_report", "Unacknowledged crash report", st, detail,
                        "/diagnostics", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 13. Recovery-mode boot. 2026-09-08 follow-on: a board in recovery mode
     * has skipped starting profile_executor/autotune_engine/rules_task
     * (boot_guard.h's RECOVERY_MODE_ENABLED gate) and cannot fire a profile
     * this boot no matter what every other item says. See
     * readiness_recovery_mode_status()'s doc comment in readiness_http.h. */
    {
        bool recovery = boot_guard_is_recovery_mode();
        readiness_status_t st = readiness_recovery_mode_status(recovery);
        char detail[READINESS_DETAIL_MAX];
        snprintf(detail, sizeof(detail), "%s",
                 recovery ? "this boot is in RECOVERY MODE -- profile executor, autotune, and rules are "
                            "not running; reflash or clear the boot-guard counter"
                          : "not in recovery mode");
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "recovery_mode", "Recovery-mode boot", st, detail,
                        "/diagnostics", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 14. Config filesystem (cfg_fs). Owner decision 2026-10-06: with cfg
     * unmounted every save route refuses (503), so this is NOT_DONE and the
     * detail names the remedy. Non-gating for firing, see
     * readiness_cfg_fs_status()'s doc comment in readiness_http.h. */
    {
        bool mounted = cfg_fs_is_available();
        readiness_status_t st = readiness_cfg_fs_status(mounted);
        char detail[READINESS_DETAIL_MAX];
        snprintf(detail, sizeof(detail), "%s",
                 readiness_cfg_fs_detail(mounted, cfg_fs_mount_format_confirmation_pending(),
                                         cfg_fs_skipped_for_recovery()));
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "cfg_fs", "Config filesystem (cfg_fs)", st, detail,
                        "/diagnostics", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15. Safety link command delivery. 2026-09-08 follow-on, the fourth
     * blind spot: a Pico that keeps answering GET_STATUS while its
     * PUSH_CONTEXT handling has wedged reads link_up=true and every item
     * above that only checks link_up reads clean. See
     * readiness_safety_context_status()'s doc comment in readiness_http.h
     * for why diag_context_age_100ms is the one honest signal for this and
     * why no round-trip command-ack equivalent exists to use instead. */
    {
        bool link_up = false, diag_ever_received = false;
        uint8_t context_age = 0;
        dashboard_http_get_safety_context_health(&link_up, &diag_ever_received, &context_age);
        readiness_status_t st = readiness_safety_context_status(link_up, diag_ever_received, context_age);
        char detail[READINESS_DETAIL_MAX];
        if (!link_up) {
            snprintf(detail, sizeof(detail), "safety link is down -- cannot tell delivery healthy from unknown");
        } else if (!diag_ever_received) {
            snprintf(detail, sizeof(detail),
                     "no DIAG frame received yet -- cannot tell command delivery healthy from unknown");
        } else if (st == READY_NOT_DONE) {
            snprintf(detail, sizeof(detail),
                     "safety processor has not applied a context update in %u.%us -- link answers status polls "
                     "but commands may not be landing",
                     (unsigned)(context_age / 10u), (unsigned)(context_age % 10u));
        } else {
            snprintf(detail, sizeof(detail), "safety processor is applying context updates normally");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "safety_context", "Safety link command delivery", st, detail,
                        "/safety", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15-bis. L7: the safety processor has never answered since boot (warning; not in the firing gate). */
    {
        bool link_up = false, ever_heard = false;
        dashboard_http_get_safety_link_heard(&link_up, &ever_heard);
        const uint32_t uptime_s = (uint32_t)(hal_time_now_us() / 1000000);
        readiness_status_t st = readiness_safety_link_never_up_status(link_up, ever_heard, uptime_s);
        char detail[READINESS_DETAIL_MAX];
        if (st == READY_NOT_DONE) {
            snprintf(detail, sizeof(detail),
                     "no frame from the safety processor since boot (%us up) -- check the Pico, its wiring and the link",
                     (unsigned)uptime_s);
        } else if (st == READY_CANNOT_YET) {
            snprintf(detail, sizeof(detail), "waiting for the first frame from the safety processor after boot");
        } else {
            snprintf(detail, sizeof(detail), "safety processor has answered since boot");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "safety_link_never_up", "Safety link up since boot", st, detail,
                        "/safety", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15a. H9 CT alarm -- current with every relay off. BLOCKS a firing (same
     * predicate readiness_gate.h calls). The detail carries the live channel
     * and peak; ct_leak_alarm_describe() never emits a quote or backslash. */
    {
        bool leak = ct_leak_alarm_is_active();
        readiness_status_t st = readiness_ct_leak_alarm_status(leak);
        char leak_detail[160];
        if (leak) {
            char what[96];
            ct_leak_alarm_describe(what, sizeof(what));
            snprintf(leak_detail, sizeof(leak_detail),
                     "%s; firing BLOCKED. Isolate mains, inspect contactor and SSRs", what);
        } else {
            snprintf(leak_detail, sizeof(leak_detail), "no CT current with every relay off");
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "ct_leak_alarm", "No current with relays off", st, leak_detail,
                        "/safety", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15a2. CT values left staged on the safety processor by a failed CT setup (advisory, only listed while
     * latched): the next commit from any writer would commit them, so writers are refused until the kiln is
     * power-cycled or CT setup runs again. */
    if (safety_cfg_write_ct_staged_latched()) {
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "ct_staged", "CT values staged on the safety processor",
                        READY_CANNOT_YET, safety_cfg_write_ct_staged_latch_text(), "/safety", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15b. Guard-9 startup failure -- BLOCKS a firing (owner decision
     * 2026-10-04; readiness_gate.h). Same predicate the gate calls. The PC-link
     * watchdog's startup failure is NOT here: it stays an advisory line in
     * item 15c below. */
    {
        bool g9_failed = startup_fault_is_set(STARTUP_FAULT_EXEC_WATCHDOG);
        readiness_status_t st = readiness_startup_guard9_status(g9_failed);
        const char *detail = g9_failed
            ? "guard 9 (executor stall watchdog) did not start this boot; firing is BLOCKED. "
              "Reboot the board; reflash if it repeats"
            : "guard 9 (executor stall watchdog) started this boot";
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "startup_guard9", "Guard 9 watchdog running", st, detail,
                        "/readiness", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 15c. Startup faults (ROADMAP.md M13 sweep, 2026-10-03). A task or init
     * step the operator depends on that failed to start used to leave only an
     * ESP_LOGE on the debug UART -- see startup_faults.h. The detail names the
     * failed subsystems; the first one's consequence and remedy follow, since
     * several at once is rare and the full list is in the names. 4096 -> 4608
     * for READINESS_JSON_CAP above paid for this item (heap, not stack). */
    {
        unsigned nfault = startup_fault_count();
        readiness_status_t st = readiness_startup_status(nfault);
        char detail[READINESS_DETAIL_MAX];
        if (nfault == 0u) {
            snprintf(detail, sizeof(detail), "every required task and subsystem started this boot");
        } else {
            /* Names are summarized straight into the tail of `detail` (no
             * second stack buffer: this handler runs on the shared 8 KB httpd
             * stack, see check_httpd_task_stack_budget). Worst case: 17 prefix
             * + 63 names + 4 separator + impact + NUL fits READINESS_DETAIL_MAX. */
            static const char k_prefix[] = "failed to start: ";
            const size_t plen = sizeof(k_prefix) - 1u;
            memcpy(detail, k_prefix, sizeof(k_prefix));
            (void)startup_fault_summarize(detail + plen, 64u);
            const char *impact = "reboot the board";
            for (unsigned i = 0; i < (unsigned)STARTUP_FAULT_COUNT; i++) {
                if (startup_fault_is_set((startup_fault_t)i)) {
                    impact = startup_fault_impact((startup_fault_t)i);
                    break;
                }
            }
            const size_t used = strlen(detail);
            snprintf(detail + used, sizeof(detail) - used, " -- %s", impact);
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "startup", "Required tasks started", st, detail,
                        "/readiness", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* 16. E-stop interlock verified. 2026-09-08 follow-on to 3b5ced00
     * (firmware-side E-stop is test-locked, polarity is now fixed, see
     * HARDWARE.md 5.2). The board only provides POLE 2 (GPIO9/R10/C3/J1) --
     * POLE 1, in series with the external line contactor's coil, is wiring
     * the OWNER adds and no firmware check can ever exercise it. This item
     * reports whether the OPERATOR has confirmed running the bench
     * verification procedure (firmware/SaftyFW/README.md) -- see
     * readiness_estop_verification_status()'s doc comment in
     * readiness_http.h for why this always reads NOT_DONE when unconfirmed --
     * and for why that is a CHECKLIST status, not an interlock: nothing
     * enforces this item, an operator can start a firing with it red. See
     * also
     * estop_verification.h for what records it (the board itself must have seen
     * the input pressed first, ESTOPWIRE 2027-01-01; a "kiln"/"all"-scope factory
     * reset clears it). The detail string also surfaces the one gap no layer
     * currently covers, so an operator learns it here rather than in an audit: a
     * WELDED line contactor (stuck closed) is undetectable by either pole. The
     * polarity is fixed (HIGH == pressed), so a cut signal line always reads as a stop. */
    {
        const char *old_words = estop_verification_safety_old_words();
        bool verified = estop_verification_allows_start(); /* the SAME verdict the start gate uses */
        readiness_status_t st = readiness_estop_verification_status(verified);
        char detail[READINESS_DETAIL_MAX];
        if (old_words != NULL) {
            snprintf(detail, sizeof(detail), "%s", old_words); /* ESTOPWIRE L2: the old safety processor must be updated first */
        } else if (verified) {
            snprintf(detail, sizeof(detail),
                     "confirmed by operator. Known gap: a welded contactor is undetectable");
        } else {
            /* WIZ-A1 ruling 8: one sentence, shared with the start refusal (readiness_gate.h); it leads to the wizard's own step. */
            snprintf(detail, sizeof(detail), "%s", READINESS_ESTOP_TEXT);
        }
        size_t before_o = o;
        o = append_item(json, item_cap, o, first, "estop_verified", "Emergency stop tested", st, detail,
                        "/setup#step=11", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* FS-02: login storage reset on a board that was set up before. Auth is failed closed. */
    if (readiness_auth_storage_item_listed(web_auth_store_storage_reset_latched(), web_auth_store_lcd_pin_pending())) {
        size_t before_o = o;
        bool latched_now = web_auth_store_storage_reset_latched();
        o = append_item(json, item_cap, o, first, "auth", "Login storage",
                        readiness_auth_storage_item_status(latched_now, web_auth_store_lcd_pin_pending()),
                        latched_now ? "login storage was reset; set admin (dashboards only until then)"
                                    : "LCD locked after storage reset; set LCD admin PIN or disable LCD lock",
                        "/settings", &dropped);
        if (o != before_o) {
            first = false;
        }
    }

    /* A zone-to-aux conversion that did not finish (power loss, or a rollback that could not
     * complete) leaves a persisted in-progress marker. Listed only while the marker exists, so a
     * normal board's checklist is unchanged. Advisory like every item outside the gate's four: it
     * says the zone/aux/profile state may be half moved and how to finish it. */
    {
        aux_convert_journal_t jr;
        if (aux_convert_journal_read(&jr)) {
            char detail[READINESS_DETAIL_MAX];
            snprintf(detail, sizeof(detail),
                     "zone %u to aux relay %u unfinished (stage %u of 4); resume: move_zone_to_aux=%u resume=1 relay=%u",
                     (unsigned)jr.zone + 1u, (unsigned)jr.relay, (unsigned)jr.stage, (unsigned)jr.zone,
                     (unsigned)jr.relay);
            size_t before_o = o;
            o = append_item(json, item_cap, o, first, "zone_aux_conversion", "Zone-to-aux conversion unfinished",
                            READY_NOT_DONE, detail, "/zones", &dropped);
            if (o != before_o) {
                first = false;
            }
        }
    }

    /* An operator reads this list to decide whether it is safe to fire. A
     * checklist that quietly came back short would show no red crosses and
     * look like a pass, so a dropped item is reported AS an item -- and as
     * READY_CANNOT_YET, because what those checks would have said is exactly
     * what is unknown. */
    if (dropped) {
        bool notice_dropped = false;
        o = append_item(json, READINESS_JSON_CAP, o, first,
                        "checklist_truncated", "Checklist incomplete", READY_CANNOT_YET,
                        "the board ran out of room to report every check -- items are missing "
                        "from this list, so treat it as inconclusive, not as a pass",
                        "/diagnostics", &notice_dropped);
        first = false;
        if (notice_dropped) {
            /* Would mean READINESS_TRUNC_RESERVE is too small for its own
             * notice -- a build-time sizing error, not a runtime condition. */
            ESP_LOGE(TAG, "readiness truncation notice did not fit -- raise READINESS_TRUNC_RESERVE");
        }
    }

    n = snprintf(json + o, READINESS_JSON_CAP - o, "]}");
    if (n < 0 || (size_t)n >= READINESS_JSON_CAP - o) {
        /* Unreachable while the reserve holds, but an unterminated body is
         * invalid JSON, and the page's fetch would throw and render nothing at
         * all -- so close the document by force rather than ship a fragment. */
        o = READINESS_JSON_CAP - 3;
        memcpy(json + o, "]}", 2);
        o += 2;
        ESP_LOGE(TAG, "readiness JSON had no room to close -- forced terminator");
    } else {
        o += (size_t)n;
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t send_err = httpd_resp_send(req, json, o);
    free(json);
    return send_err;
}

/* TODO.md 10.6a: content negotiation lives in web_encoding.h's shared
 * web_client_accepts_gzip() -- absent Accept-Encoding is legal and served
 * gzip (RFC 9110 s12.5.3); a header that explicitly excludes gzip gets an
 * uncompressed 406 rather than a body it cannot decode. */
static esp_err_t page_get_handler(httpd_req_t *req)
{
    if (!web_client_accepts_gzip(req)) {
        return web_send_gzip_not_acceptable(req, TAG, "readiness_page.html");
    }
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    web_set_asset_cache_headers(req);
    return httpd_resp_send(req, (const char *)readiness_page_html_gz_start,
                           (size_t)(readiness_page_html_gz_end - readiness_page_html_gz_start));
}

esp_err_t readiness_http_start(void)
{
    httpd_handle_t server = wifi_provision_http_get_server();
    if (!server) {
        ESP_LOGE(TAG, "no HTTP server -- wifi_provision_http_start() must run first");
        return ESP_ERR_INVALID_STATE;
    }

    static const httpd_uri_t page_uri = {
        .uri = "/readiness", .method = HTTP_GET, .handler = page_get_handler,
    };
    static const httpd_uri_t api_uri = {
        .uri = "/api/readiness", .method = HTTP_GET, .handler = api_readiness_get_handler,
    };
    esp_err_t err = kiln_http_register(server, &page_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/readiness) failed: %s", esp_err_to_name(err));
        return err;
    }
    err = kiln_http_register(server, &api_uri);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_register_uri_handler(/api/readiness) failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "readiness API up");
    return ESP_OK;
}

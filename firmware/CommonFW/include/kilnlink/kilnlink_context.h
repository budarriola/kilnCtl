#ifndef KILNLINK_CONTEXT_H
#define KILNLINK_CONTEXT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ESP -> Pico context broadcast, SAFETY_CMD_PUSH_CONTEXT = 0x07 --
 * docs/LINK_PROTOCOL.md sec 4. This is the payload carried inside a
 * kilnlink_frame_t (see kilnlink_frame.h); this file only serializes the
 * payload bytes, it knows nothing about the envelope around them.
 *
 * Freestanding C11, no allocation, no I/O, no globals, every decoder
 * bounds-checked -- CommonFW/README.md rules 1-6. Fields are serialized by
 * hand, field by field, little endian -- no packed structs cast onto the
 * wire (rule 5). */

#define KILNLINK_CONTEXT_CMD 0x07u

/* docs/LINK_PROTOCOL.md sec 4: "zone_count (N, 0-3)". */
#define KILNLINK_CONTEXT_MAX_ZONES 3u

/* 15 (fixed header) + N * 14 (per-zone block). */
#define KILNLINK_CONTEXT_ZONE_BLOCK_LEN 14u
#define KILNLINK_CONTEXT_FIXED_LEN 15u
#define KILNLINK_CONTEXT_MAX_LEN \
    (KILNLINK_CONTEXT_FIXED_LEN + KILNLINK_CONTEXT_MAX_ZONES * KILNLINK_CONTEXT_ZONE_BLOCK_LEN)

/* Top-level flags byte (offset 1). */
typedef enum {
    KILNLINK_CONTEXT_FLAG_PROFILE_RUNNING = 0x01u,
    KILNLINK_CONTEXT_FLAG_ANY_ZONE_FAULTED = 0x02u,
    KILNLINK_CONTEXT_FLAG_HEAT_REQUESTED = 0x04u,
    KILNLINK_CONTEXT_FLAG_CONTEXT_VALID = 0x08u,
    KILNLINK_CONTEXT_FLAG_SIM_PLANT = 0x10u,
    /* 2026-09-15 Opus re-review N1: KILNLINK_CONTEXT_FLAG_HEAT_REQUESTED
     * above is the LITERAL, instantaneous "is a zone relay commanded on
     * right now" state -- true PWM chopping means it reads false in every
     * off-window of a running firing. This flag instead means "the ESP
     * currently believes SOME heat owner holds (or is about to hold) a
     * claim, whether or not that claim is chopping the relay this instant":
     * the profile executor RUNNING or PAUSED, autotune (which also covers
     * CT sweep / relay-identification -- both route through
     * HEAT_ENABLE_CLAIMANT_AUTOTUNE, see heat_enable.h), or danger mode's
     * own K4 request. Set in safety_link_frames.c. Anything the ESP cannot
     * positively rule out is folded into "active" there, not left unset --
     * this flag exists to be OR'd into a fail-closed gate, never trusted
     * exclusively (see link_task.c's link_task_heat_is_safe_for_tc_type_
     * change() for the Pico-side consumer and its own independent,
     * Pico-local ground-truth checks). */
    KILNLINK_CONTEXT_FLAG_HEAT_OWNER_ACTIVE = 0x20u,
} kilnlink_context_flag_t;

/* Per-zone flags byte (zone block offset 1). */
typedef enum {
    KILNLINK_ZONE_FLAG_MEASURED_VALID = 0x01u,
    KILNLINK_ZONE_FLAG_ACTIVE = 0x02u,
    KILNLINK_ZONE_FLAG_RELAY_ON = 0x04u,
    KILNLINK_ZONE_FLAG_GUARD_TRIPPED = 0x08u,
    /* Protocol 19: the zone's sensor is the Pico's own J7 TC. The entry is
     * sent MEASURED_VALID clear; an ACTIVE one counts toward S2 only. Mirror:
     * SaftyFW snapshots.h CONTEXT_ZONE_FLAG_SOURCE_SAFETY_TC. */
    KILNLINK_ZONE_FLAG_SOURCE_SAFETY_TC = 0x10u,
} kilnlink_zone_flag_t;

typedef enum {
    KILNLINK_CONTEXT_OK = 0,
    KILNLINK_CONTEXT_ERR_BUFFER_TOO_SMALL, /* output buffer can't hold the encoded payload */
    KILNLINK_CONTEXT_ERR_TOO_SHORT,        /* fewer bytes than the fixed 15-byte header */
    KILNLINK_CONTEXT_ERR_WRONG_CMD,        /* byte 0 isn't KILNLINK_CONTEXT_CMD */
    KILNLINK_CONTEXT_ERR_ZONE_COUNT,       /* zone_count > KILNLINK_CONTEXT_MAX_ZONES */
    KILNLINK_CONTEXT_ERR_LENGTH_MISMATCH,  /* buffer length doesn't match 15 + zone_count*14 */
} kilnlink_context_status_t;

typedef struct {
    uint8_t zone_index;
    uint8_t flags; /* kilnlink_zone_flag_t bits */
    float setpoint_c;
    float measured_c; /* raw, uncalibrated */
    uint8_t sample_counter;
    uint8_t tc_type;
    uint8_t tc_fault;
    /* offset 13 (protocol 20): true conversion counter of the zone's thermocouple. u8, wraps. Counts the
     * converter conversions (DRDY-based) consumed into measured_c; never advances on timing alone. A pre-20
     * sender writes 0 here (formerly reserved), so a receiver must trust it only from a peer >= 20. */
    uint8_t conv_counter;
} kilnlink_zone_context_t;

typedef struct {
    uint8_t flags; /* kilnlink_context_flag_t bits */
    uint8_t boot_id;
    uint32_t seq;
    uint32_t uptime_ms;
    uint8_t relay_now_mask;
    uint8_t relay_recent_mask;
    uint8_t recent_window_s;
    uint8_t zone_count; /* 0..KILNLINK_CONTEXT_MAX_ZONES */
    kilnlink_zone_context_t zones[KILNLINK_CONTEXT_MAX_ZONES];
} kilnlink_context_t;

/* Serializes `ctx` (SAFETY_CMD_PUSH_CONTEXT payload, byte 0 = 0x07 included)
 * into `out`. Returns the number of bytes written (15 + ctx->zone_count*14),
 * or 0 on error -- check `*status`. `ctx->zone_count` must be <=
 * KILNLINK_CONTEXT_MAX_ZONES; a caller building this from live state is
 * responsible for clamping upstream (docs/LINK_PROTOCOL.md sec 4 caps it at
 * 3 by construction, not by this codec silently truncating). */
size_t kilnlink_context_encode(const kilnlink_context_t *ctx, uint8_t *out, size_t out_cap,
                               kilnlink_context_status_t *status);

/* Parses a PUSH_CONTEXT payload (as extracted from kilnlink_frame_t::payload,
 * i.e. NOT including the outer frame header/CRC) into `out`. `len` must be
 * exactly 15 + zone_count*14 for the zone_count encoded in the payload --
 * this is untrusted input from another processor across an isolated link
 * (CommonFW/README.md rule 6), so a payload whose length byte disagrees with
 * how many bytes actually arrived is rejected rather than partially parsed. */
kilnlink_context_status_t kilnlink_context_decode(const uint8_t *payload, size_t len,
                                                  kilnlink_context_t *out);

#ifdef __cplusplus
}
#endif

#endif /* KILNLINK_CONTEXT_H */

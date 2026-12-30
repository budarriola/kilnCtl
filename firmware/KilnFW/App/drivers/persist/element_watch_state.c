#include "element_watch_state.h"

#include <string.h>

#include "kiln/read_order.h" /* KILN_READ_ORDER_FENCE: a full fence (MSVC: compiler barrier on the host build) */

_Static_assert(sizeof(ew_out_t) == 8u, "the published struct is two 32-bit words");

/* Plain 32-bit words only (atomic by themselves on both cores; no C11 atomics, no lock initialiser, nothing in .dram0.data).
 * Published words: single writer (the telemetry task); readers retry while the sequence is odd or has moved.
 * Requests: a counter the requesters increment and the owner compares with the value it last saw. Two requesters racing may lose one
 * increment, never both, so the owner always sees a change. The same counter is the generation a queued write compares against. */
static volatile uint32_t s_seq;
static volatile uint32_t s_w0, s_w1;
static volatile uint32_t s_req;
static uint32_t s_seen; /* owner only */

bool element_watch_get(ew_out_t *out)
{
    if (out == NULL) return false;
    for (int tries = 0; tries < 8; tries++) {
        const uint32_t a = s_seq;
        KILN_READ_ORDER_FENCE();
        const uint32_t w[2] = {s_w0, s_w1};
        KILN_READ_ORDER_FENCE();
        if (s_seq == a && !(a & 1u)) {
            memcpy(out, w, sizeof(*out));
            return a != 0u;
        }
    }
    memset(out, 0, sizeof(*out));
    return false;
}

void element_watch_state_publish(const ew_out_t *out)
{
    uint32_t w[2];
    memcpy(w, out, sizeof(w));
    const uint32_t a = s_seq;
    s_seq = a + 1u;
    KILN_READ_ORDER_FENCE();
    s_w0 = w[0];
    s_w1 = w[1];
    KILN_READ_ORDER_FENCE();
    s_seq = a + 2u;
}

void element_watch_request_clear(void)
{
    s_req = s_req + 1u;
    KILN_READ_ORDER_FENCE();
}

void element_watch_restart(void)
{
    element_watch_request_clear();
}

bool element_watch_state_take_clear(void)
{
    const uint32_t r = s_req;
    KILN_READ_ORDER_FENCE();
    if (r == s_seen) return false;
    s_seen = r;
    return true;
}

uint32_t element_watch_state_gen(void)
{
    return s_req;
}

void element_watch_state_reset_for_test(void)
{
    s_seq = 0u;
    s_w0 = s_w1 = 0u;
    s_req = 0u;
    s_seen = 0u;
}

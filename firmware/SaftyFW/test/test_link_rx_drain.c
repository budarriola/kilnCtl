// test_link_rx_drain.c -- link_task must empty the RX ring every poll, not
// read one 64 B buffer per 10 ms (6.4 KB/s < 23 KB/s line rate: Pico OTA lost
// ~99% of UPDATE_DATA frames, 2026-11-29). See link_rx_drain.h.
#include <stddef.h>
#include <stdint.h>

#include "test_common.h"

#include "tasks/link_rx_drain.h"

static uint8_t s_src[1024];
static size_t s_src_len;
static size_t s_src_pos;
static size_t s_sunk;
static size_t s_reads;

static size_t fake_read(uint8_t *out, size_t max)
{
    s_reads++;
    size_t n = s_src_len - s_src_pos;
    if (n > max) {
        n = max;
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = s_src[s_src_pos + i];
    }
    s_src_pos += n;
    return n;
}

static void fake_sink(uint8_t b)
{
    (void)b;
    s_sunk++;
}

static void setup(size_t len)
{
    s_src_len = len;
    s_src_pos = 0;
    s_sunk = 0;
    s_reads = 0;
}

void run_test_link_rx_drain(void)
{
    uint8_t buf[64];

    // A full 256 B ring (the ISR ring size) is consumed in ONE poll.
    setup(255);
    size_t got = link_rx_drain(fake_read, fake_sink, buf, sizeof(buf));
    TEST_CHECK(got == 255u && s_sunk == 255u, "one poll drains a full 255 B ring");
    TEST_CHECK(s_src_pos == s_src_len, "nothing left in the ring after one poll");

    // Empty ring: a single read, nothing sunk.
    setup(0);
    got = link_rx_drain(fake_read, fake_sink, buf, sizeof(buf));
    TEST_CHECK(got == 0u && s_reads == 1u, "empty ring costs a single read");

    // Exactly one buffer: the full read forces a second (empty) read.
    setup(64);
    got = link_rx_drain(fake_read, fake_sink, buf, sizeof(buf));
    TEST_CHECK(got == 64u && s_reads == 2u, "a full buffer triggers one more read");

    // Bounded: a never-ending source stops after LINK_RX_DRAIN_MAX_ROUNDS.
    setup(sizeof(s_src));
    got = link_rx_drain(fake_read, fake_sink, buf, sizeof(buf));
    TEST_CHECK(got == 64u * LINK_RX_DRAIN_MAX_ROUNDS, "drain is bounded per poll");

    TEST_CHECK(link_rx_drain(NULL, fake_sink, buf, sizeof(buf)) == 0u, "NULL read is a no-op");
}

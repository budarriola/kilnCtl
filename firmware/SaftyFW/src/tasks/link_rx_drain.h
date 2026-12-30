// link_rx_drain.h -- pure "empty the UART RX ring each poll" loop for link_task.
//
// Found 2026-11-29 (Pico web OTA never completed): link_task read ONE
// LINK_RX_POLL_BUF (64 B) per 10 ms poll = 6.4 KB/s, while the ESP streams
// UPDATE_DATA at line rate (230400 baud = ~23 KB/s). The 256 B ISR ring
// overwrote its oldest bytes, nearly every 253 B frame was corrupted and
// dropped (the Pico had 0-3 of 607 chunks at UPDATE_END), and END was answered
// "not complete" forever. The fix is to keep reading until the ring is empty
// (bounded), so the sustainable RX rate is the line rate, not buf_len / poll.
#ifndef SAFTYFW_TASKS_LINK_RX_DRAIN_H
#define SAFTYFW_TASKS_LINK_RX_DRAIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Upper bound on read rounds per poll so a babbling line cannot hold link_task
// forever. 8 * 64 B = 512 B, twice the 256 B RX ring.
#define LINK_RX_DRAIN_MAX_ROUNDS 8u

typedef size_t (*link_rx_read_fn)(uint8_t *out, size_t max);
typedef void (*link_rx_byte_fn)(uint8_t b);

// Reads via `read` into `buf` (capacity buf_len) and feeds every byte to
// `sink`, repeating while a read returns a full buffer, at most
// LINK_RX_DRAIN_MAX_ROUNDS times. Returns total bytes consumed.
size_t link_rx_drain(link_rx_read_fn read, link_rx_byte_fn sink, uint8_t *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif

#endif

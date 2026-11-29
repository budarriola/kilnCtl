// link_rx_drain.c -- see link_rx_drain.h.
#include "link_rx_drain.h"

size_t link_rx_drain(link_rx_read_fn read, link_rx_byte_fn sink, uint8_t *buf, size_t buf_len)
{
    if (read == NULL || sink == NULL || buf == NULL || buf_len == 0u) {
        return 0u;
    }
    size_t total = 0u;
    for (unsigned round = 0; round < LINK_RX_DRAIN_MAX_ROUNDS; round++) {
        size_t n = read(buf, buf_len);
        for (size_t i = 0; i < n; i++) {
            sink(buf[i]);
        }
        total += n;
        if (n < buf_len) {
            break;
        }
    }
    return total;
}

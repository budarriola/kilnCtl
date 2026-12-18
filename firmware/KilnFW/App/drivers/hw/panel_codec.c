// panel_codec.c -- see panel_codec.h for what this is and why it exists.
#include "panel_codec.h"

#include <stdint.h>
#include <string.h>

void panel_codec_rgb565_to_rgb666(uint16_t color, uint8_t out[3])
{
    uint8_t r5 = (uint8_t)((color >> 11) & 0x1F);
    uint8_t g6 = (uint8_t)((color >> 5) & 0x3F);
    uint8_t b5 = (uint8_t)(color & 0x1F);
    out[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
    out[1] = (uint8_t)((g6 << 2) | (g6 >> 4));
    out[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
}

void panel_codec_rgb565_passthrough(uint16_t color, uint8_t out[2])
{
    /* FIXED 2026-09-04: this used to write LSB-first ("u16 little-endian on
     * the wire"), matching how ILI9488_blit_data's callers reconstruct a
     * uint16_t FROM LVGL's own in-memory buffer (LVGL's px_map bytes really
     * are little-endian on this little-endian CPU -- that reconstruction
     * step is correct and unrelated to this bug). But the byte order a
     * MIPI-DCS panel's RAMWR (2Ch) wants for a 16-bit-per-pixel SPI
     * interface is the wire convention, not the CPU's in-memory
     * convention: MSB (high byte, bits 15:8) first, then LSB -- the same
     * big-endian-on-the-wire convention every other MIPI panel driver
     * (Adafruit_GFX, TFT_eSPI, esp_lcd's own RGB565 panels) uses, and which
     * this codebase's comment had backwards, never bench-verified until a
     * real ST7796 module's colors proved it wrong (2026-09-04 camera
     * capture bisect, DISPLAY_ST7796_PLAN.md: neither BGR nor RGB matched
     * expected colors -- byte order was the 2026-09-04 bug, not MADCTL). The
     * BGR bit turned out to be a separate, later-found error: it was set to
     * RGB (0x00) that same day and only corrected to BGR (0x08) on
     * 2026-09-23 (st7796_panel.c). "passthrough" now means
     * "no channel/gamma transformation", not "identical byte layout to
     * LVGL's buffer" -- the name still fits, RGB565 in is still RGB565 out,
     * just correctly byte-ordered for the wire this panel actually reads. */
    out[0] = (uint8_t)(color >> 8);
    out[1] = (uint8_t)(color & 0xFF);
}

void panel_codec_build_caset(uint16_t x, uint16_t w, uint8_t out[4])
{
    uint16_t x1 = (uint16_t)(x + w - 1);
    out[0] = (uint8_t)(x >> 8);
    out[1] = (uint8_t)x;
    out[2] = (uint8_t)(x1 >> 8);
    out[3] = (uint8_t)x1;
}

void panel_codec_build_paset(uint16_t y, uint16_t h, uint8_t out[4])
{
    uint16_t y1 = (uint16_t)(y + h - 1);
    out[0] = (uint8_t)(y >> 8);
    out[1] = (uint8_t)y;
    out[2] = (uint8_t)(y1 >> 8);
    out[3] = (uint8_t)y1;
}

uint8_t panel_codec_madctl(const uint8_t madctl_by_rotation[4], uint8_t rotation, uint8_t color_order_bit)
{
    return (uint8_t)(madctl_by_rotation[rotation & 0x03] | color_order_bit);
}

bool panel_codec_rotation_swaps_dimensions(uint8_t rotation)
{
    return (rotation & 0x01) != 0;
}

bool panel_codec_rect_in_bounds(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                 uint16_t bounds_w, uint16_t bounds_h)
{
    if (w == 0 || h == 0) return false;
    /* 32-bit arithmetic so x = 0xFFFF, w = 2 cannot wrap into range. */
    return ((uint32_t)x + w) <= bounds_w && ((uint32_t)y + h) <= bounds_h;
}

size_t panel_codec_chunk_pixels(size_t chunk_bytes, size_t scratch_bytes, size_t bytes_per_pixel)
{
    if (bytes_per_pixel == 0) return 0;
    size_t clamped = (chunk_bytes > scratch_bytes) ? scratch_bytes : chunk_bytes;
    return clamped / bytes_per_pixel;
}

bool panel_codec_init_step(const uint8_t *seq, size_t len, size_t *offset,
                            uint8_t *out_cmd, const uint8_t **out_params,
                            uint8_t *out_param_len)
{
    if (!seq || !offset || !out_cmd || !out_params || !out_param_len) return false;
    size_t i = *offset;
    if (i + 2 > len) return false; /* no cmd+len byte pair left (also end-of-buffer) */
    uint8_t cmd = seq[i];
    uint8_t plen = seq[i + 1];
    if (i + 2 + (size_t)plen > len) return false; /* declared params run past the buffer */

    *out_cmd = cmd;
    *out_params = (plen > 0) ? &seq[i + 2] : NULL;
    *out_param_len = plen;
    *offset = i + 2 + plen;
    return true;
}

bool panel_codec_blit_overruns(uint32_t pixels, uint32_t pixels_total, uint32_t pixels_done)
{
    /* pixels_done is never > pixels_total in the real driver, but guard the
     * subtraction anyway so a caller that got that invariant wrong sees an
     * overrun rather than a huge wrapped "remaining" count. */
    if (pixels_done >= pixels_total) return pixels > 0;
    uint32_t remaining = pixels_total - pixels_done;
    return pixels > remaining;
}

/* may_alias so the 32-bit access of a byte buffer is not a strict-aliasing
 * violation (GCC/Clang attribute; MSVC host build has no aliasing opts). */
#if defined(__GNUC__)
typedef uint32_t __attribute__((may_alias)) swap16_word_t;
#else
typedef uint32_t swap16_word_t;
#endif

void panel_codec_swap16_buf(uint8_t *dst, const uint8_t *src, size_t n_pixels)
{
    size_t i = 0;
    /* Aligned fast path: two pixels per 32-bit word, lane swap by shifts and
     * masks (no memcpy/__bswapsi2 calls -- on Xtensa at -Os those are ROM
     * callx8 calls and made the old word version slower than the byte loop).
     * Endian-independent: each 16-bit lane's two bytes are exchanged. */
    if ((((uintptr_t)src | (uintptr_t)dst) & 3u) == 0u) {
        const swap16_word_t *s = (const swap16_word_t *)src;
        swap16_word_t *d = (swap16_word_t *)dst;
        for (size_t w = 0; w < n_pixels / 2; w++) {
            uint32_t v = s[w];
            uint32_t lo = v & 0x00FF00FFu;
            uint32_t hi = (v >> 8) & 0x00FF00FFu;
#if defined(__GNUC__)
            /* Empty asm keeps GCC's bswap pass from fusing this into a
             * __bswapsi2 ROM call (verified in the Xtensa disassembly). */
            __asm__("" : "+r"(lo), "+r"(hi));
#endif
            d[w] = (lo << 8) | hi;
        }
        i = (n_pixels / 2) * 2;
    }
    /* Fallback: unaligned buffers, and the odd tail pixel. */
    for (; i < n_pixels; ++i) {
        dst[i * 2] = src[i * 2 + 1];
        dst[i * 2 + 1] = src[i * 2];
    }
}

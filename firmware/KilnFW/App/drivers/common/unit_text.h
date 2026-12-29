// unit_text.h -- temperatures inside prose (AUDIT5 LOW-1).
//
// Owner rule 2026-12-05: every temperature a person sees follows the chosen unit (C or F); storage and the link stay
// Celsius. Only two texts carry the markers below: the safety trip cause and the live-edit refusal. Both are built
// in C by snprintf, kept in state and shown LATER on the LCD, so the number carries its kind and the LCD renderer
// (unit_text_render) rewrites it where it is shown. Every other exit (JSON, log, PC link, web pages) is plain C:
// the JSON escapers drop the marker byte, so the web never sees one and has no renderer for it. Guard,
// autotune and start-refusal texts are NOT marked.
//
//     "%.1f" UT_ABS     a real reading / limit / setpoint     -> C*9/5+32
//     "%.1f" UT_DELTA   a difference, a rate (/hr, /min)      -> C*9/5, NO +32
//
// UT_ABS is the two bytes 0x01 'C', UT_DELTA is 0x02 'C'. A text nobody renders still reads "123.4C" (the marker
// byte is invisible), which is the old behaviour. unit_text_render() with fahrenheit=false only strips the marker.
// Number format kept: same count of decimals as written. Output is always NUL-terminated and never overruns.
//
#ifndef KILNCTL_UNIT_TEXT_H
#define KILNCTL_UNIT_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UT_ABS "\x01" "C"
#define UT_DELTA "\x02" "C"

#ifdef __cplusplus
extern "C" {
#endif

static inline void unit_text_render(const char *src, char *dst, size_t cap, bool fahrenheit)
{
    if (!dst || cap == 0) {
        return;
    }
    size_t o = 0;
    dst[0] = '\0';
    if (!src) {
        return;
    }
    size_t i = 0;
    while (src[i] != '\0' && o + 1 < cap) {
        char c = src[i];
        bool neg = (c == '-' && src[i + 1] >= '0' && src[i + 1] <= '9');
        if ((c >= '0' && c <= '9') || neg) {
            size_t j = i + (neg ? 1u : 0u);
            while (src[j] >= '0' && src[j] <= '9') j++;
            int decimals = 0;
            if (src[j] == '.' && src[j + 1] >= '0' && src[j + 1] <= '9') {
                j++;
                while (src[j] >= '0' && src[j] <= '9') {
                    j++;
                    decimals++;
                }
            }
            if ((src[j] == '\x01' || src[j] == '\x02') && src[j + 1] == 'C') {
                bool abs_kind = (src[j] == '\x01');
                if (fahrenheit) {
                    char numbuf[32];
                    size_t nl = j - i;
                    if (nl < sizeof(numbuf)) {
                        for (size_t k = 0; k < nl; k++) numbuf[k] = src[i + k];
                        numbuf[nl] = '\0';
                        double v = 0.0;
                        v = strtod(numbuf, NULL);
                        v = v * 9.0 / 5.0 + (abs_kind ? 32.0 : 0.0);
                        char out[40];
                        int n = snprintf(out, sizeof(out), "%.*fF", decimals, v);
                        if (n > 0 && o + (size_t)n < cap) {
                            for (int k = 0; k < n; k++) dst[o++] = out[k];
                            i = j + 2;
                            continue;
                        }
                    }
                }
                /* Celsius (or no room): copy the number, drop the marker byte, keep the C. */
                while (i < j && o + 1 < cap) dst[o++] = src[i++];
                i = j + 1; /* skip the marker; the 'C' is copied by the next loop turn */
                continue;
            }
            while (i < j && o + 1 < cap) dst[o++] = src[i++];
            continue;
        }
        if (c == '\x01' || c == '\x02') { /* stray marker (cut text): invisible */
            i++;
            continue;
        }
        dst[o++] = c;
        i++;
    }
    dst[o] = '\0';
}

/* In place, for a caller that owns the buffer (`cap` = its size): no scratch buffer, a few dozen bytes of stack.
 * Each "<number><marker>C" is replaced where it stands (the tail is moved); a text with no marker is left untouched.
 * If a converted number would not fit, that one keeps Celsius and loses only its marker; a stray marker is dropped.
 * Never overruns, always NUL-terminated. */
static inline void unit_text_render_inplace(char *buf, size_t cap, bool fahrenheit)
{
    if (!buf || cap == 0) {
        return;
    }
    buf[cap - 1] = '\0';
    size_t i = 0;
    while (buf[i] != '\0') {
        char c = buf[i];
        if (c == '\x01' || c == '\x02') { /* stray marker */
            memmove(buf + i, buf + i + 1, strlen(buf + i + 1) + 1);
            continue;
        }
        bool neg = (c == '-' && buf[i + 1] >= '0' && buf[i + 1] <= '9');
        if (!((c >= '0' && c <= '9') || neg)) {
            i++;
            continue;
        }
        size_t j = i + (neg ? 1u : 0u);
        while (buf[j] >= '0' && buf[j] <= '9') j++;
        int decimals = 0;
        if (buf[j] == '.' && buf[j + 1] >= '0' && buf[j + 1] <= '9') {
            j++;
            while (buf[j] >= '0' && buf[j] <= '9') {
                j++;
                decimals++;
            }
        }
        if (!((buf[j] == '\x01' || buf[j] == '\x02') && buf[j + 1] == 'C')) {
            i = j > i ? j : i + 1; /* plain number: skip it whole */
            continue;
        }
        bool abs_kind = (buf[j] == '\x01');
        char out[40];
        size_t rl = 0;
        if (fahrenheit && (j - i) < 24u) {
            char numbuf[24];
            for (size_t k = 0; k < j - i; k++) numbuf[k] = buf[i + k];
            numbuf[j - i] = '\0';
            double v = strtod(numbuf, NULL);
            v = v * 9.0 / 5.0 + (abs_kind ? 32.0 : 0.0);
            int n = snprintf(out, sizeof(out), "%.*fF", decimals, v);
            rl = (n > 0 && (size_t)n < sizeof(out)) ? (size_t)n : 0u;
        }
        size_t tail_from = j + 2; /* after "<marker>C" */
        size_t tail_len = strlen(buf + tail_from);
        if (rl > 0 && i + rl + tail_len < cap) {
            memmove(buf + i + rl, buf + tail_from, tail_len + 1);
            memcpy(buf + i, out, rl);
            i += rl;
        } else {
            /* Celsius: drop only the marker byte, keep "<number>C" */
            memmove(buf + j, buf + j + 1, strlen(buf + j + 1) + 1);
            i = j + 1;
        }
    }
}

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_UNIT_TEXT_H

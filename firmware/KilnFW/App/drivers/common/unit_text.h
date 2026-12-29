// unit_text.h -- temperatures inside prose (AUDIT5 LOW-1).
//
// Owner rule 2026-12-05: every temperature a person sees follows the chosen unit (C or F); storage and the link stay
// Celsius. A text built in C by snprintf and shown LATER carries the kind of each number as a marker, and the exit that
// shows it converts. Who writes markers and where each text ends: docs/WEBUNIT_TEXTS.md (pinned by
// tools/PcTools/tests/test_unit_marker_exits.py). Exits:
//   LCD, plain-text web answers   unit_text_render_inplace()
//   JSON for the pages            kiln_json_escape_ctl() (json_escape_ctl.h)
//   stored records                keep the marker (unit_text_trim_cut() at a shorter field)
//   PC link, log lines, telemetry plain Celsius: the marker byte is dropped (unit_text_strip_markers())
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

/* Machine exits (PC link, log lines): drop the marker bytes of the first `len` bytes in place, the text stays Celsius.
 * Returns the new length; does not write a terminator. No scratch buffer, no float formatting: safe on a small stack. */
static inline size_t unit_text_strip_markers(char *buf, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        if ((buf[i] == '\x01' || buf[i] == '\x02') && (i + 1 == len || buf[i + 1] == 'C')) {
            continue;
        }
        buf[o++] = buf[i];
    }
    return o;
}

/* WEBUNIT: after a hard cut of `full` into `buf` (strncpy to a smaller field), never leave a number cut in the middle:
 * if the cut fell inside "<number><marker>C" (or between the marker and its C), the written part of that number goes. */
static inline void unit_text_trim_cut(char *buf, const char *full)
{
    size_t n = strlen(buf);
    if (!full || strlen(full) <= n) {
        return;
    }
    const char *q = full + n;
    const char *r = q;
    while ((*r >= '0' && *r <= '9') || *r == '.') r++;
    int in_num = (*r == '\x01' || *r == '\x02') && r[1] == 'C' && (r != q || (n > 0 && buf[n - 1] >= '0' && buf[n - 1] <= '9'));
    int after_marker = (n > 0 && (buf[n - 1] == '\x01' || buf[n - 1] == '\x02')) || (*q == 'C' && n > 0 && (full[n - 1] == '\x01' || full[n - 1] == '\x02'));
    if (!in_num && !after_marker) {
        return;
    }
    if (n > 0 && (buf[n - 1] == '\x01' || buf[n - 1] == '\x02')) buf[--n] = '\0';
    while (n > 0 && ((buf[n - 1] >= '0' && buf[n - 1] <= '9') || buf[n - 1] == '.')) buf[--n] = '\0';
    if (n > 0 && buf[n - 1] == '-') buf[--n] = '\0';
}

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_UNIT_TEXT_H

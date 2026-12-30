// json_escape_ctl.h -- the ONE JSON string escaper for HTTP emitters (F5,
// WEB_UI_XSS_AUDIT_2026-10-09). Escapes '"' and '\\' and emits \u00XX for
// control bytes (< 0x20) and DEL (0x7f), so a stored name or an on-air SSID
// holding a raw control byte can never make a JSON document unparseable.
// out_cap includes the NUL. When the escaped text does not fit it is cut at a
// character boundary (output always valid JSON, never a half escape).
#ifndef KILNCTL_JSON_ESCAPE_CTL_H
#define KILNCTL_JSON_ESCAPE_CTL_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* WEBUNIT: a unit marker (unit_text.h: 0x01 abs / 0x02 delta right before a 'C') is rendered HERE, at the one JSON
 * exit every web route shares: the number in front of it is rewritten to the user's unit (kiln_json_fahrenheit, kept
 * by unit_pref.c) and the marker dropped, so a page cannot forget it. kiln_json_escape_ctl_plain() is the machine
 * exit (backup, package, anything stored or sent over a link): marker dropped, plain Celsius "123.4C". */
#if defined(_MSC_VER)
#define KILN_JSON_SHARED_FLAG __declspec(selectany)
#else
#define KILN_JSON_SHARED_FLAG __attribute__((weak))
#endif
KILN_JSON_SHARED_FLAG volatile unsigned char kiln_json_fahrenheit = 0; /* 1 = user chose F; written by unit_pref.c */

static inline int kiln_json_unit_marker_at(const char *p)
{
    return (p[0] == 0x01 || p[0] == 0x02) && p[1] == 'C';
}

#ifdef __cplusplus
extern "C" {
#endif

static inline void kiln_json_escape_ctl_mode(const char *src, char *out, size_t out_cap, int fahrenheit)
{
    static const char hex[] = "0123456789abcdef";
    size_t o = 0;
    int cut = 0;
    if (out_cap == 0) {
        return;
    }
    const char *p = src;
    for (; *p != '\0'; p++) {
        if (kiln_json_unit_marker_at(p)) {
            if (fahrenheit) {
                /* the number was just written (plain ASCII, one byte each): take it back and write the converted one */
                size_t s = o;
                while (s > 0 && ((out[s - 1] >= '0' && out[s - 1] <= '9') || out[s - 1] == '.')) s--;
                if (s < o) {
                    if (s > 0 && out[s - 1] == '-') s--;
                    char num[24];
                    size_t nl = o - s;
                    if (nl < sizeof(num)) {
                        memcpy(num, out + s, nl);
                        num[nl] = '\0';
                        int decimals = 0;
                        const char *dot = strchr(num, '.');
                        if (dot) decimals = (int)strlen(dot + 1);
                        double v = strtod(num, NULL) * 9.0 / 5.0 + (p[0] == 0x01 ? 32.0 : 0.0);
                        char conv[40];
                        int n = snprintf(conv, sizeof(conv), "%.*f", decimals, v);
                        if (n > 0 && (size_t)n < sizeof(conv)) {
                            if (s + (size_t)n + 2 > out_cap) { /* number + 'F' + NUL must fit whole, else no number at all */
                                o = s;
                                cut = 1;
                                break;
                            }
                            memcpy(out + s, conv, (size_t)n);
                            o = s + (size_t)n;
                            out[o++] = 'F';
                            p++; /* skip the 'C' */
                            continue;
                        }
                    }
                }
            }
            continue; /* Celsius: marker dropped, the number and the 'C' stay */
        }
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            if (o + 3 > out_cap) {
                cut = 1;
                break;
            }
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20 || c == 0x7f) {
            if (o + 7 > out_cap) {
                cut = 1;
                break;
            }
            out[o++] = '\\';
            out[o++] = 'u';
            out[o++] = '0';
            out[o++] = '0';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 0xf];
        } else {
            if (o + 2 > out_cap) {
                cut = 1;
                break;
            }
            out[o++] = (char)c;
        }
    }
    if (cut) {
        /* a cut inside (or right before the end of) a number: drop its written part, never leave "12" of "123.4C" */
        const char *q = p;
        while ((*q >= '0' && *q <= '9') || *q == '.') q++;
        if ((q != p && kiln_json_unit_marker_at(q)) || (p > src && (p[-1] == 0x01 || p[-1] == 0x02) && *p == 'C')) {
            while (o > 0 && ((out[o - 1] >= '0' && out[o - 1] <= '9') || out[o - 1] == '.')) o--;
            if (o > 0 && out[o - 1] == '-') o--;
        }
    }
    out[o] = '\0';
}

/* The web exit: renders markers in the user's unit. */
static inline void kiln_json_escape_ctl(const char *src, char *out, size_t out_cap)
{
    kiln_json_escape_ctl_mode(src, out, out_cap, kiln_json_fahrenheit ? 1 : 0);
}

/* The machine exit: markers dropped, plain Celsius. */
static inline void kiln_json_escape_ctl_plain(const char *src, char *out, size_t out_cap)
{
    kiln_json_escape_ctl_mode(src, out, out_cap, 0);
}

#ifdef __cplusplus
}
#endif

#endif // KILNCTL_JSON_ESCAPE_CTL_H

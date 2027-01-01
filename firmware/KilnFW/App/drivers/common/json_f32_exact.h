// json_f32_exact.h -- print a stored float so that reading the text back gives the SAME float (WIZ-A1, ruling 2).
//
// A page shows a rounded number but posts back the text it was handed when the user did not touch the box, so any
// value a page reads and may post back must survive print -> parse unchanged. 6 significant digits are used when they
// give the float back exactly (0.02 prints "0.02", 1300 prints "1300"); otherwise 9, which always does
// (1287.77783). Returned by value so it can sit in a printf argument list:
//
//     snprintf(buf, cap, "\"max_temp_c\":%s", F32_EXACT(z->max_temp_c));
//
// (the temporary lives to the end of the full expression). Worst case is "-1.23456789e-05": 15 characters.
#ifndef KILNCTL_JSON_F32_EXACT_H
#define KILNCTL_JSON_F32_EXACT_H

#include <stdio.h>
#include <stdlib.h>

typedef struct {
    char s[20];
} f32_exact_txt_t;

static inline f32_exact_txt_t f32_exact_txt(float v)
{
    f32_exact_txt_t t;
    snprintf(t.s, sizeof(t.s), "%.6g", (double)v);
    if (strtof(t.s, NULL) != v) {
        snprintf(t.s, sizeof(t.s), "%.9g", (double)v);
    }
    return t;
}

#define F32_EXACT(x) (f32_exact_txt(x).s)

#endif

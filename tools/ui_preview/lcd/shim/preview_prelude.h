/* Force-included (/FI) into every UI and stand-in translation unit. GCC-isms and the lvgl_port.h replacement. */
#ifndef PREVIEW_PRELUDE_H
#define PREVIEW_PRELUDE_H
#define __attribute__(x)
#include <time.h>
#define localtime_r(t, r) (localtime_s((r), (t)) == 0 ? (r) : NULL)
#define gmtime_r(t, r) (gmtime_s((r), (t)) == 0 ? (r) : NULL)
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
/* The real drivers/ui/lvgl_port.h pulls in the panel SPI driver; this header takes its include guard first. */
#include "lvgl_port.h"
/* MSVC /experimental:c11atomics mis-expands atomic_load() used as a call argument; the UI only loads atomic_bool. */
#include <stdatomic.h>
#include <stdbool.h>
static inline bool preview_atomic_load_bool(atomic_bool *p) { return atomic_load(p); }
#undef atomic_load
#define atomic_load(p) preview_atomic_load_bool(p)
#endif

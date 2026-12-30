// ident_floor.h -- the dead-time floor shared by the identification fit (pid_autotune) and the thermal guard that
// derives a climb window from a stored dead time. A leaf header on purpose: thermal_guard must not depend on the
// autotune module (layering), and the two must agree on the one number.
#pragma once

/* A0b: L is never reported under 60 s (or two sample periods in the fit): a zero or tiny L is a fit artifact, not a
 * plant. Stored models from before the floor are raised to it by the guard, not disabled. */
#define AUTOTUNE_L_FLOOR_MIN_S 60.0f

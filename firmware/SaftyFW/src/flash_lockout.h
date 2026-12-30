// flash_lockout.h -- persistent per-core flash lockout tasks (see flash_lockout.c).
#pragma once
#include <stdbool.h>

// Create the two persistent lockout tasks (one pinned to each core). Call once from
// main() before vTaskStartScheduler(). Returns false if either create failed (flash
// writes after the scheduler starts are then REFUSED with PICO_ERROR_NOT_PERMITTED, never the
// leaking SDK path nor a one-core IRQ mask; before the scheduler the IRQ-only path stays).
bool flash_lockout_init(void);

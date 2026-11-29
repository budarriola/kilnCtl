// flash_lockout.h -- persistent per-core flash lockout tasks (see flash_lockout.c).
#pragma once
#include <stdbool.h>

// Create the two persistent lockout tasks (one pinned to each core). Call once from
// main() before vTaskStartScheduler(). Returns false if either create failed (flash
// writes then fall back to IRQ-disable-only on this core, never the leaking SDK path).
bool flash_lockout_init(void);

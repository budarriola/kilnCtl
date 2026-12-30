#pragma once
#include "../../../../firmware/KilnFW/App/test/stubs/esp_heap_caps.h"
static inline void *heap_caps_calloc(size_t n, size_t sz, uint32_t caps) { void *p = heap_caps_malloc(n * sz, caps); if (p) memset(p, 0, n * sz); return p; }
/* Made-up but plausible figures for the Diagnostics page (no real heap on the PC). */
static inline size_t heap_caps_get_free_size(uint32_t caps) { return (caps & MALLOC_CAP_SPIRAM) ? 7340032u : 148480u; }
static inline size_t heap_caps_get_largest_free_block(uint32_t caps) { return (caps & MALLOC_CAP_SPIRAM) ? 7208960u : 98304u; }
static inline size_t heap_caps_get_minimum_free_size(uint32_t caps) { return (caps & MALLOC_CAP_SPIRAM) ? 7200000u : 121344u; }
#ifndef MALLOC_CAP_DMA
#define MALLOC_CAP_DMA (1 << 3)
#endif
static inline size_t heap_caps_get_total_size(uint32_t caps) { return (caps & MALLOC_CAP_SPIRAM) ? 8388608u : 335872u; }

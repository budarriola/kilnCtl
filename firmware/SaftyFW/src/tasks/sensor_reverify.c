// sensor_reverify.c -- see sensor_reverify.h.
#include "sensor_reverify.h"

static volatile uint32_t s_note_gen = 0;
static volatile uint32_t s_verified_gen = 0;
static uint32_t s_cfg_gen = 0;
static uint32_t s_samples = 0;

void sensor_reverify_note(void)
{
    s_note_gen = s_note_gen + 1u;
}

void sensor_reverify_on_configure(void)
{
    s_cfg_gen = s_note_gen;
    s_samples = 0;
}

void sensor_reverify_on_sample(bool ok)
{
    if (!ok) {
        s_samples = 0;
        return;
    }
    if (s_samples < SENSOR_REVERIFY_SAMPLES_NEEDED) {
        s_samples++;
    }
    if (s_samples >= SENSOR_REVERIFY_SAMPLES_NEEDED) {
        s_verified_gen = s_cfg_gen;
    }
}

bool sensor_reverify_pending(void)
{
    return s_note_gen != s_verified_gen;
}

void sensor_reverify_reset_for_test(void)
{
    s_note_gen = 0;
    s_verified_gen = 0;
    s_cfg_gen = 0;
    s_samples = 0;
}

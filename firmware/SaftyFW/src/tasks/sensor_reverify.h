// sensor_reverify.h -- "the safety MAX31856 may not match the committed
// sensor configuration" latch. Pure, host-testable, no RTOS/SDK dependency.
//
// WHY: after a tc_type change reaches the chip (or is skipped because heat was
// not safe), max31856_tc_type_verified() can still read true from the OLD
// configure(), and safety_core_set_tc_type_apply_in_progress() only covers the
// apply itself. A REQUEST_ENABLE right after it could therefore energize before
// the reconfigured channel has produced one verified reading. This latch makes
// safety_core_request_enable() refuse until thermo_task has (a) started a
// configure() after the last note and (b) published SENSOR_REVERIFY_SAMPLES_NEEDED
// consecutive valid, verified samples. It has NO timeout: if verification never
// succeeds, enable stays refused and the existing sensor-fault path handles it.
//
// Concurrency: note_gen has one writer (link_task); cfg_gen/verified_gen/
// samples have one writer (thermo_task). pending = (note_gen != verified_gen)
// is derived, so a note landing mid-verification can never be lost.
#ifndef SAFTYFW_TASKS_SENSOR_REVERIFY_H
#define SAFTYFW_TASKS_SENSOR_REVERIFY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The first sample after a configure may come from a conversion already in
// flight under the old registers; the second cannot.
#define SENSOR_REVERIFY_SAMPLES_NEEDED 2u

// link_task: the sensor configuration changed (or a reapply was skipped).
void sensor_reverify_note(void);
// thermo_task: immediately before every max31856_configure() call.
void sensor_reverify_on_configure(void);
// thermo_task: once per published snapshot. ok = snapshot valid AND tc type verified.
void sensor_reverify_on_sample(bool ok);
// safety_core: true while enable must be refused.
bool sensor_reverify_pending(void);
// Test seam.
void sensor_reverify_reset_for_test(void);

#ifdef __cplusplus
}
#endif

#endif

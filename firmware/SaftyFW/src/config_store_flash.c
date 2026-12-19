// config_store_flash.c -- the flash I/O and ARMED-check glue for
// config_store.h's pure record logic. Rebased (docs/HW_ABSTRACTION.md
// Phase 3 item 2, 2026-09-06) onto hal_flash.h: real flash access now goes
// through hal_flash_read()/hal_flash_erase()/hal_flash_program()/
// hal_flash_safe_execute() instead of pico-sdk's XIP_BASE pointer read /
// flash_range_erase() / flash_range_program() / flash_safe_execute()
// directly. This is what makes this file host-testable for the first time
// (see test/test_config_store_flash.c) -- the pico backend
// (hal_flash_pico.c) still wraps the exact same pico-sdk calls this file
// used to make itself; the host backend (fake_flash.c) models an in-memory
// sector image instead. No change to what is preserved: the ARMED gate
// (config_store_decide_write() against relay_owner_get_state()), the
// seq/CRC round-robin log, and the format-version REFUSE policy are all
// still expressed at this layer, untouched by the rebase -- only the flash
// primitive calls underneath moved.
//
// Region binding: this file's two hal_flash_region_t's are bound once,
// lazily, to the config store's A and B sectors -- base ==
// flash_layout.h's real SAFTYFW_CONFIG_STORE_FLASH_OFFSET /
// SAFTYFW_CONFIG_STORE_FLASH_OFFSET_B, size == SAFTYFW_CONFIG_STORE_FLASH_
// SIZE for each (see ensure_region() below) -- so every offset used
// elsewhere in this file against one of them is 0-based within THAT sector,
// not a whole-device offset. Binding at the REAL flash_layout.h offsets
// (rather than 0 on host, matching pico) is deliberate: it lets this file be
// identical on both backends, at the cost of the host fake needing to be
// sized to accept those real offsets (see firmware/hwAbstraction/host/
// fake_flash.h's FAKE_FLASH_MAX_SIZE_BYTES comment, bumped for exactly this).
//
// --- A/B sectors (flash_endurance_review_2026-09-07.md R2) -----------------
//
// The ORIGINAL single-sector design's failure mode: config_store_write()'s
// 8th write into a sector must erase that whole sector before it can program
// slot 0 again (config_store_next_write_needs_erase()) -- and between that
// erase and the next successful program, the sector held ZERO valid copies
// of the safety config. A power cut there lost TC type, abs_max_temp_c, CT
// cal outright. Nothing about the CRC/seq scan itself was ever unsafe; the
// gap was structural -- there was only ever one place to look.
//
// The fix adds a second sector (B) and never lets there be a moment with no
// valid copy anywhere:
//
//   - WRITE: config_store_plan_write() (config_store.c, pure) decides, from
//     the currently-cached (sector, slot), whether the next write fits in
//     the SAME sector (7 out of 8 writes -- no erase, byte-identical to the
//     old behaviour) or must SWITCH to the other sector (the 8th write --
//     erase that other sector, then program its slot 0).
//   - ATOMICITY: a switch never touches the sector holding the current
//     record. config_store_write_cb() below is handed only ONE
//     hal_flash_region_t (`args.region`, the target sector) -- it has no
//     way to erase or reprogram the other one even if it wanted to. So at
//     every instant during the erase-then-program pair -- including a crash
//     mid-erase, mid-program, or anywhere between the two -- the sector that
//     was NOT targeted still holds its full, untouched, CRC-valid record.
//     There is no separate "which sector is active" pointer stored anywhere
//     to tear: see the next bullet.
//   - ARBITRATION: read_latest_or_default() reads BOTH sectors, every time,
//     and config_store_find_latest_multi_ex() (config_store.c, pure) keeps
//     the single highest-`seq`, CRC-valid record across all 16 slots. A
//     torn/interrupted write in the target sector simply fails its own CRC
//     check and is skipped, exactly like any other corrupt slot always was
//     -- the reader then finds the OTHER sector's still-valid, lower-seq
//     record instead, with no special-casing needed for "was this a
//     switch-in-progress". The corrupt/superseded sector is not logged as a
//     distinct case (it looks, and is treated, exactly like any other
//     partially-written slot config_store_unpack_ex() already understands).
//   - MIGRATION: sector A keeps its original offset (SAFTYFW_CONFIG_STORE_
//     FLASH_OFFSET, unmoved) and its original 8-slot append-only format
//     (unchanged) -- a board already running the old single-sector firmware
//     IS running "A/B with B still erased/empty" already, with no data to
//     move and no migration step to run. The first boot of this firmware on
//     such a board reads sector A's existing highest-seq record exactly as
//     before (config_store_find_latest_multi_ex() finds nothing valid in the
//     still-blank sector B, same as an ordinary fresh sector) and proceeds
//     unaffected; TC type and abs_max_temp_c are not defaulted or lost.
//   - WEAR: each sector now absorbs erases only half as often (an erase
//     happens once every 8 writes, alternating sectors), which is the free
//     side effect the endurance review named -- not the reason this exists.
//
// Caches the current record in a static, so config_store_get_tc_type()/
// config_store_is_calibration_missing() are cheap, lock-free reads for
// hot-path callers (main.c at boot, and eventually thermo_task) rather than
// re-scanning flash every call. config_store_boot_load() must run once,
// early in main()'s boot sequence, before anything reads the cache.
#include "config_store.h"
#include "discrete_pin_policy.h"

#include <stdio.h>
#include <string.h>

#include "hal_barrier.h"
#include "hal_flash.h"

#include "flash_layout.h" // bootloader/ -- SAFTYFW_CONFIG_STORE_FLASH_OFFSET/_SIZE
#include "max31856.h"      // MAX31856_TC_TYPE_K -- asserted to match CONFIG_STORE_DEFAULT_TC_TYPE
#include "tasks/console_uart.h" // console_uart_puts() -- the boot-time "record REJECTED" log line
#include "tasks/log_task.h" // log_task_log() -- ram_integrity repair/recurrence lines
#include "tasks/relay_owner.h" // relay_owner_get_state() -- the ARMED check

// Compile-time cross-check: config_store.h's CONFIG_STORE_DEFAULT_TC_TYPE is
// duplicated as a literal rather than #including max31856.h (see
// config_store.h's comment on why), so this catches the two ever drifting
// apart instead of silently defaulting to the wrong type.
typedef char config_store_default_tc_type_matches_max31856
    [(CONFIG_STORE_DEFAULT_TC_TYPE == MAX31856_TC_TYPE_K) ? 1 : -1];

// Same cross-check pattern for the other tc_type literal config_store.h
// duplicates: CONFIG_STORE_TC_TYPE_MAX_REAL must track MAX31856_TC_TYPE_T
// (the highest real, linearized thermocouple type) or config_store_unpack()'s
// voltage-mode clamp would silently protect the wrong boundary.
typedef char config_store_tc_type_max_real_matches_max31856
    [(CONFIG_STORE_TC_TYPE_MAX_REAL == MAX31856_TC_TYPE_T) ? 1 : -1];

// config_store.h's CONFIG_STORE_FLASH_RC_* literals used to be cross-checked
// here at compile time against pico/error.h's `enum pico_error_codes`
// directly. That check was deleted, not moved: no caller feeds a raw pico rc
// to config_store_flash_rc_reason() any more, so numeric agreement with the
// SDK enum is no longer a requirement anywhere. This file only sees the
// hal_status_t hal_flash_safe_execute() returns, translated to a
// CONFIG_STORE_FLASH_RC_* value by hal_status_to_config_store_flash_rc()
// below so config_store_flash_rc_reason()'s existing three named strings
// keep working unchanged.
static hal_status_t hal_status_to_config_store_flash_rc(hal_status_t status, int *out_rc)
{
    switch (status) {
        case HAL_OK:
            *out_rc = CONFIG_STORE_FLASH_RC_OK;
            break;
        case HAL_TIMEOUT:
            *out_rc = CONFIG_STORE_FLASH_RC_TIMEOUT;
            break;
        case HAL_NOT_READY:
            *out_rc = CONFIG_STORE_FLASH_RC_NOT_PERMITTED;
            break;
        default:
            // Catch-all, matching hal_flash_pico.c's own HAL_IO default case
            // ("PICO_ERROR_INSUFFICIENT_RESOURCES and anything not named
            // above") -- symmetric with that mapping so the round trip
            // through hal_status_t loses no distinction config_store_flash_
            // rc_reason() itself makes.
            *out_rc = CONFIG_STORE_FLASH_RC_INSUFFICIENT_RESOURCES;
            break;
    }
    return status;
}

// Lazily bound the first time either read_latest_or_default() or
// config_store_write() needs it -- see the file header comment above for
// what this region covers and why the offset is the same on both backends.
//
// A/B sectors (flash_endurance_review_2026-09-07.md R2): s_region is sector
// A (the legacy single sector, unmoved -- SAFTYFW_CONFIG_STORE_FLASH_OFFSET),
// s_region_b is sector B (flash_layout.h's new
// SAFTYFW_CONFIG_STORE_FLASH_OFFSET_B, immediately following it in the same
// 64K reserved region). Indexed as s_regions[0]/[1] wherever code needs to
// pick "the sector config_store_plan_write()/find_latest_multi_ex() named",
// so the sector-index values those pure functions return map directly to an
// array index here with no translation.
static hal_flash_region_t s_region;
static hal_flash_region_t s_region_b;
static hal_flash_region_t *s_regions[SAFTYFW_CONFIG_STORE_NUM_SECTORS];
static bool s_region_ready = false;

static bool ensure_region(void)
{
    if (s_region_ready) {
        return true;
    }
    if (hal_flash_region_init(&s_region, SAFTYFW_CONFIG_STORE_FLASH_OFFSET,
                               SAFTYFW_CONFIG_STORE_FLASH_SIZE) != HAL_OK) {
        return false;
    }
    if (hal_flash_region_init(&s_region_b, SAFTYFW_CONFIG_STORE_FLASH_OFFSET_B,
                               SAFTYFW_CONFIG_STORE_FLASH_SIZE) != HAL_OK) {
        return false;
    }
    s_regions[0] = &s_region;
    s_regions[1] = &s_region_b;
    s_region_ready = true;
    return true;
}

static config_store_record_t s_cached_record;

// 2026-09-15 (Opus review item 4): the last record actually LANDED IN FLASH
// -- distinct from s_cached_record above, which config_store_write_volatile()
// (item 15) also updates for a RAM-only install while ARMED. Before this,
// config_store_write_ex()'s "is this a tc_type-ONLY change" comparison ran
// against s_cached_record, so a prior volatile install's other (non-tc_type)
// param changes were already sitting in s_cached_record; a SUBSEQUENT
// tc_type-only-looking write compared against that RAM state instead of what
// is actually on flash, so config_store_only_tc_type_differs() saw no other
// difference and let the write through while ARMED -- silently persisting
// the earlier volatile install's other params to flash under the ARMED
// tc_type-only carve-out, which exists ONLY for tc_type. Updated in exactly
// two places: config_store_boot_load() (seeded from what boot actually
// found on flash) and config_store_write_ex() on a confirmed successful
// flash write (never by config_store_write_volatile(), never on a refused/
// failed write) -- so this always reflects flash truth, never RAM-only
// state. Same single-writer contract as s_cached_record (link_task, core 0
// only); read only from that same context, so no seqlock is needed for it
// either -- nothing on SAFTYFW_CORE_TRIP_PATH ever reads this.
static config_store_record_t s_persisted_record;

// CRC of s_persisted_record as of its last write, same lockstep contract as
// s_cached_record_crc below: written at both of s_persisted_record's own two
// write sites (config_store_boot_load() and a confirmed successful
// config_store_write_ex()), using the same config_store_record_crc() pure
// helper. This is the RAM-integrity check's *last resort*: when
// s_cached_record's own CRC fails, the repair reads s_persisted_record as
// the known-good copy, but that copy lives in ordinary RAM too and can be
// corrupted by the exact same class of fault (stray write, overrun) that
// corrupted s_cached_record. Without this CRC, that corruption would go
// undetected and get restored INTO s_cached_record as if it were good.
// Read and written only from link_task (core 0), same as s_persisted_record
// itself; config_store_check_ram_integrity() below is the only reader.
static uint32_t s_persisted_record_crc;

// CRC of s_cached_record as of its last legitimate install (boot load, a
// committed write, or a volatile install) -- see config_store_seqlock_
// write()'s own comment on why that single function is the one place this
// is kept in lockstep with s_cached_record. Read and written only from
// link_task (core 0); config_store_check_ram_integrity() below is the only
// reader.
static uint32_t s_cached_record_crc;

// How many times config_store_check_ram_integrity() has found and repaired
// a mismatch. Monotonic; see config_store.h's getter comment.
static uint32_t s_ram_integrity_fail_count;

// First-vs-second-detection tracking for the "reload + WARN on first,
// TRIP on recurrence" posture SAFETY_MODEL.md section 4 requires (2026-09-23
// Opus review of the original config_check_period_s work, which wrongly
// installed config_store_default() unconditionally -- config_store_default()
// zeroes abs_max_temp_c, silently disabling S1 while possibly energized,
// SAFETY_MODEL.md's own worked example for why this check exists at all).
// Link_task (core 0) only -- bookkeeping for THIS function alone, no other
// reader.
static bool s_ram_integrity_fault_seen_this_boot;

// Cross-core: set true only on the SECOND (recurrence) detection within a
// boot, read every tick by safety_core.c (core 1 / SAFTYFW_CORE_TRIP_PATH)
// via config_store_ram_integrity_recurrence_pending() to latch
// SAFETY_TRIP_CONFIG_CORRUPT. `volatile bool` is sufficient here (not a
// seqlock): single writer (link_task, core 0), single reader (safety_core,
// core 1), plain aligned byte, matching s_fallback_active's own precedent
// for a simple cross-core flag in this file. Cleared only by a fresh boot
// (config_store_boot_load()) -- deliberately NOT clearable by an explicit
// CLEAR_TRIP: safety_guards_try_clear() refuses to clear
// SAFETY_TRIP_CONFIG_CORRUPT while this flag is still set (config_store.h's
// own doc comment on this function: "only a reboot, never a CLEAR_TRIP, can
// make a config_store this untrustworthy trustworthy again"), so a
// CLEAR_TRIP against a live S16 trip is a no-op and the very next tick
// re-trips. Only a power cycle can make this trip clearable again.
static volatile bool s_ram_integrity_recurrence_pending;

// --- Seqlock for s_cached_record (2026-09-09) -------------------------------
//
// Why: config_store_write() (called only from link_task, pinned to
// SAFTYFW_CORE_LINK_PATH / core 0) updates s_cached_record with a plain
// struct assignment; every getter below (config_store_get_full_record(),
// config_store_get_tc_type(), etc.) reads it with no synchronisation at
// all, and those getters are called from safety_core/thermo_task/
// current_task, all pinned to SAFTYFW_CORE_TRIP_PATH / core 1 -- including
// the guard/trip path. hal_flash_safe_execute() only fences both cores
// during the actual erase/program; `s_cached_record = to_write;` itself
// runs AFTER that fence is released, fully unguarded. Confirmed live, not
// theoretical: `safety_config_version` was observed moving 131 -> 132
// (config_crc changing under it) while a heating run was reading guard
// thresholds from this same cache.
//
// The owner-chosen fix is a seqlock, specifically BECAUSE the trip path
// must never block waiting on the writer: the writer bumps a counter to
// odd before touching the struct and to the next even value after: readers
// snapshot the counter, copy the struct, then re-check the counter --
// retrying if it changed (writer overlapped the copy) or was odd (writer
// mid-update). No reader ever waits on the writer, and the writer never
// waits on a reader.
//
// s_seq_counter must be volatile (stop the compiler reordering/caching its
// own accesses) AND paired with HAL_DMB() (stop the CPU/bus reordering
// what either core's OTHER core observes) -- volatile alone is a compiler-
// level guarantee only, and this is a cross-core, not just cross-task,
// hazard on RP2040's two independent Cortex-M0+ cores. See hal_barrier.h
// for why a barrier is needed here at all and which backend is used.
static volatile uint32_t s_seq_counter = 0u; // even == stable, odd == write in progress

// Bounded retry count for config_store_seqlock_read() below. The trip path
// (S1/S6a/etc via safety_core.c) must never spin unboundedly on a writer
// that is, by construction, a rare, deliberate write -- one commissioning
// commit or one APPLY_CONFIG_VOLATILE frame at a time, never a hot-path
// stream -- so this is small on purpose, not tuned against any measured
// worst case.
//
// CORRECTION (2026-09-14 review, Finding C): earlier revisions of this
// comment, and of CONFIG_STORE_FALLBACK_SEQLOCK_MAX_RETRIES below, called
// this write "ARMED-refused-anyway" -- true before config_store_write_
// volatile() (item 15) existed, since config_store_write() really was the
// only writer and it always refused while ARMED. It is no longer true: a
// volatile install now DOES land while ARMED (that is its entire purpose).
// The "rare, deliberate, one-write-at-a-time" half of the justification
// still holds -- a volatile install is still a single seqlock write per
// wire frame, not a burst -- so the retry-exhaustion analysis is unaffected,
// but nothing here should still be read as depending on ARMED refusing the
// write.
#define CONFIG_STORE_SEQLOCK_MAX_RETRIES 4u

// Fallback used when config_store_seqlock_read() exhausts its retries (see
// that function's own comment for why a value one commit "behind" is safe
// for a guard threshold specifically).
//
// FIX (2026-09-09, opus review of b202fe56/5671ee03): this was originally a
// single s_last_good_record struct that EVERY successful reader -- on
// EITHER core -- wrote to right after taking its own stable copy. That
// premise ("only ever touched from inside config_store_seqlock_read(),
// which already holds a stable, freshly-copied struct") is true of the
// WRITE's *source*, but says nothing about the write's *destination*:
// s_last_good_record itself was unsynchronised, so a core-1 trip-path
// reader landing on the exhausted-retries path could read it while a
// core-0 reader was mid-write to that same ~512 B struct -- a torn read on
// the one path this whole seqlock exists to protect. Multiple concurrent
// readers were never exercised by the original host test (single reader
// thread), which is how this got through.
//
// Fix shape: make the fallback WRITER-owned, so no reader ever writes to
// it -- readers only ever read config_store_seqlock_write()'s output, never
// each other's. It is a double buffer, not a single struct.
//
// SECOND FIX (2026-09-09, opus review of the fix above): the paragraph this
// replaces claimed "whichever buffer a reader is pointed at by
// s_fallback_active is, by construction, never being written while that
// reader is copying it" -- true for ONE writer commit during a reader's
// copy, but false across TWO. Scenario: reader latches idx==0 (buffer 0
// active), begins copying s_fallback_buf[0], and is preempted. Writer
// commit #1 targets the OTHER slot (1), then flips active to 1. Writer
// commit #2 now targets fb_other = 1 - 1 = 0 -- the exact slot the
// suspended reader is still mid-copy of -- and flips active back to 0. The
// reader resumes and finishes copying a struct that was torn by commit #2,
// and a naive "is s_fallback_active still == idx?" recheck would not catch
// it either: the index legitimately returned to the same value (classic
// ABA), even though the buffer underneath was overwritten in between.
//
// A bare 0/1 index cannot be recheckable against a torn read of the slot it
// names; a monotonically-increasing generation counter can, because a
// SECOND writer commit during a reader's window necessarily increments it
// (there is no way for the generation counter itself to return to a
// previously-seen value the way the 0/1 index can), so a mismatch is a
// reliable signal to retry no matter how many commits happened during the
// read.  This is a seqlock over the fallback double buffer, using exactly
// the same protocol as s_seq_counter/s_cached_record above -- odd means
// "writer touching the fallback buffer/index right now", even means
// stable -- with its own small bounded retry count (writes here are rare,
// single-frame writes -- commissioning commits or item-15 volatile
// installs -- same rationale as CONFIG_STORE_SEQLOCK_MAX_RETRIES above; see
// that constant's own comment for the 2026-09-14 correction that this is no
// longer "ARMED-refused-anyway" but the one-write-at-a-time rate is
// unaffected). If even this second-level retry is exhausted (only reachable
// under a pathologically fast, continuous stream of writer commits -- never
// the real rare-single-frame-write shape this store actually sees),
// config_store_seqlock_read() reports "no stable snapshot"
// exactly like the never-loaded case, and every caller already has a safe
// default for that (see each getter below) -- fail closed, never hand out a
// possibly-torn struct.
static config_store_record_t s_fallback_buf[2];
static volatile uint32_t s_fallback_active = 0u; // index into s_fallback_buf currently stable/readable
static volatile uint32_t s_fallback_gen = 0u; // even == stable, odd == fallback buffer/index write in progress
static bool s_fallback_valid = false; // see config_store_boot_load(): seeded true at boot once a
                                       // confirmed-safe boot record exists, not left false until
                                       // the first commissioning write (opus review finding B)
#define CONFIG_STORE_FALLBACK_SEQLOCK_MAX_RETRIES 4u

// Test-only instrumentation (opus review 2026-09-09): the multi-reader race
// test asserted zero torn reads but had no way to prove the exhausted-
// primary-retries fallback path in config_store_seqlock_read() ever actually
// ran -- "0 torn" is equally consistent with "the fallback was exercised and
// never tore" and "the fallback was never reached at all", and only the
// former is evidence the test claims to be. Incremented every time a reader
// falls through to the fallback branch below; a test asserting this is
// non-zero is the difference between a real regression test and a vacuous
// one. Not gated behind a test-only build flag: a plain counter increment is
// negligible cost even in production, and keeping it live means it is always
// available for a future diagnostics hook too.
static volatile uint32_t s_fallback_taken_count = 0u;

uint32_t config_store_test_fallback_taken_count(void)
{
    return s_fallback_taken_count;
}

void config_store_test_fallback_taken_count_reset(void)
{
    s_fallback_taken_count = 0u;
}

// 2026-09-10, opus review finding B: both of these TEST-ONLY hooks used to
// be compiled into every build, including target firmware actually flashed
// to the board -- unconditionally, on the trip path, and in ordinary
// corruptible .bss. s_fallback_test_force is read in
// config_store_seqlock_read()'s primary retry loop CONDITION below: non-
// zero makes every config read on the trip path skip the primary seqlock
// entirely and serve a one-commit-stale fallback record. s_fallback_
// test_hook is an indirect function-pointer call reached from the same
// function. Neither was ever #ifdef-gated, and in the flashed ELF
// s_fallback_test_force sat one byte away from s_fallback_valid -- this
// project has had four separate stack-overflow incidents this year smash
// nearby statics, one of them a FreeRTOS StaticSemaphore_t.
//
// Both are now gated behind SAFTYFW_HOST_TEST_BUILD, defined ONLY by
// test/build_host_tests.ps1's cl.exe invocation (see that script) -- never
// defined by CMakeLists.txt's arm-none-eabi target build, so neither symbol
// nor the indirect call it enables exists in flashed firmware at all. The
// host tests that depend on them (test_config_store_flash.c) keep working
// unchanged, since the host build always defines the macro.
//
// config_store_test_fallback_taken_count()/_reset() above stay UNGATED and
// live in every build: s_fallback_taken_count is a plain counter (no
// control-flow effect, no function pointer, cost is one non-atomic
// increment already paid on every fallback read), and it is what proved
// the multi-reader ABA regression test above was actually exercising the
// fallback path rather than vacuously passing -- see that static's own
// comment. Removing it would trade a real regression-detection tool for a
// hazard reduction it does not need.
#ifdef SAFTYFW_HOST_TEST_BUILD

// TEST-ONLY deterministic race injection (2026-09-09): the real ABA window
// this fix closes is a handful of instructions wide on real hardware, and
// proved impractical to hit reliably even with real, heavily-loaded OS
// threads on a fast host (the multi-reader race test above still only
// demonstrates "no torn read seen in this run", never a guarantee the
// narrowest interleaving was tried). This hook is called, if set, from
// inside config_store_seqlock_read()'s fallback branch AFTER the index has
// been read but BEFORE the struct copy -- exactly where a real writer
// commit landing "during" the copy would have to land. A test can install a
// hook that itself calls config_store_write() (single-threaded, fully
// deterministic) to force exactly the two-commits-during-one-copy scenario
// the fix above exists to survive. Compiled out of target firmware entirely
// (see SAFTYFW_HOST_TEST_BUILD comment above) rather than merely NULL there.
static void (*s_fallback_test_hook)(void) = NULL;

void config_store_test_set_fallback_hook(void (*hook)(void))
{
    s_fallback_test_hook = hook;
}

// TEST-ONLY (2026-09-09): forces config_store_seqlock_read() straight past
// the primary seqlock into the fallback branch below, skipping its retry
// loop entirely. A single-threaded test has no concurrent writer to make
// the primary loop actually fail (it always sees a stable, even sequence
// immediately), so this is the only way to deterministically reach and
// exercise the fallback path's own ABA-closing seqlock without real thread
// races. Compiled out of target firmware entirely (see
// SAFTYFW_HOST_TEST_BUILD comment above) rather than merely false there.
static bool s_fallback_test_force = false;

void config_store_test_force_fallback_path(bool force)
{
    s_fallback_test_force = force;
}

// TEST-ONLY (2026-09-23): manufactures the exact RAM corruption
// config_store_check_ram_integrity() exists to catch -- flips one byte of
// the live cached record WITHOUT touching s_cached_record_crc or going
// through config_store_seqlock_write(), i.e. changes the record underneath
// the tracked CRC the same way bit rot, an overrun, or a wild write would.
// See config_store.h's declaration for why this is gated the same as the
// fallback-race hooks above.
void config_store_test_corrupt_cached_record(void)
{
    uint8_t *raw = (uint8_t *)&s_cached_record;
    raw[0] ^= 0xFFu;
}

// TEST-ONLY (2026-09-23, s_persisted_record CRC hardening): see
// config_store.h's declaration for intent. Same shape as the cached-record
// hook above, just against s_persisted_record and leaving
// s_persisted_record_crc untouched.
void config_store_test_corrupt_persisted_record(void)
{
    uint8_t *raw = (uint8_t *)&s_persisted_record;
    raw[0] ^= 0xFFu;
}

#endif // SAFTYFW_HOST_TEST_BUILD

// TEST-ONLY (2026-09-09): resets the fallback double buffer's state
// (validity, active index, generation counter, and both slots) back to its
// true cold-boot condition. Needed because these are static globals that,
// on real hardware, are reinitialised by a genuine power cycle but on this
// host test binary otherwise persist for the life of the whole test
// executable -- without this, a test running after ANY earlier test in the
// same binary has already called config_store_write() would find
// s_fallback_valid already true from that earlier call, masking a
// regression in config_store_boot_load()'s own seeding of it (opus review
// finding B; see test_fallback_seeded_at_boot_before_any_write()).
void config_store_test_reset_fallback_state(void)
{
    memset(s_fallback_buf, 0, sizeof(s_fallback_buf));
    s_fallback_active = 0u;
    s_fallback_gen = 0u;
    s_fallback_valid = false;
    s_fallback_taken_count = 0u;
}

// Snapshot s_cached_record into *out under the seqlock above, retrying up
// to CONFIG_STORE_SEQLOCK_MAX_RETRIES times if the writer is (or was)
// concurrently updating it. Returns true and fills *out on success --
// either a freshly stable snapshot, or (retries exhausted) the last
// snapshot this function ever confirmed stable. Returns false only when
// NEITHER a fresh nor a fallback snapshot exists yet (nothing has been read
// since boot) -- callers already handle that the same way they handle
// !s_loaded.
//
// Safety of the exhausted-retries fallback for a guard threshold
// specifically: a value one commissioning write "behind" is still a value
// that was fully committed and passed config_params_validate_ranges() --
// it is stale by at most one write, never torn/nonsensical, and the write
// that could make it stale is itself rare (one commissioning commit or one
// item-15 volatile install at a time, not a hot-path event -- see
// CONFIG_STORE_SEQLOCK_MAX_RETRIES's own comment for why this is no longer
// "ARMED-refused-anyway" but is still rare). Blocking the trip path until
// the writer finishes, or handing it a torn struct, are both worse than
// reading a threshold that is briefly one write old.
static bool config_store_seqlock_read(config_store_record_t *out)
{
    for (unsigned attempt = 0;
#ifdef SAFTYFW_HOST_TEST_BUILD
         !s_fallback_test_force &&
#endif
         attempt < CONFIG_STORE_SEQLOCK_MAX_RETRIES; attempt++) {
        uint32_t seq1 = s_seq_counter;
        // Barrier: this core must not read the struct below using a stale
        // cached view taken BEFORE it observed seq1 -- forces "read seq1"
        // to actually complete, as seen by this core, before the struct
        // read that follows.
        HAL_DMB();
        if (seq1 & 1u) {
            continue; // writer is mid-update -- retry rather than read torn data
        }
        config_store_record_t copy = s_cached_record;
        // Barrier: the struct copy above must be complete, as observed by
        // this core, before the re-read of the counter below -- otherwise
        // the CPU could reorder the seq2 read ahead of (part of) the struct
        // copy, defeating the whole "did the writer move during my copy"
        // check.
        HAL_DMB();
        uint32_t seq2 = s_seq_counter;
        if (seq1 == seq2) {
            *out = copy;
            return true;
        }
        // seq changed between the two reads (or is now odd): the copy may
        // be torn. Retry.
    }
    if (s_fallback_valid) {
        // Reader-side counterpart of the writer-owned double buffer above,
        // now its own seqlock (see s_fallback_gen's comment above for why a
        // bare index recheck cannot catch two writer commits landing during
        // one reader's copy -- classic ABA). Bounded retries, same rationale
        // as the primary seqlock's CONFIG_STORE_SEQLOCK_MAX_RETRIES.
        for (unsigned fb_attempt = 0; fb_attempt < CONFIG_STORE_FALLBACK_SEQLOCK_MAX_RETRIES;
             fb_attempt++) {
            uint32_t gen1 = s_fallback_gen;
            // Barrier: this core must not read the index/buffer below using a
            // stale cached view taken before it observed gen1.
            HAL_DMB();
            if (gen1 & 1u) {
                continue; // writer is mid-update of the fallback buffer -- retry
            }
            uint32_t idx = s_fallback_active;
            // Barrier: idx must be observed before the struct copy below --
            // otherwise the CPU could hoist part of the copy ahead of the
            // index read.
            HAL_DMB();
            // Copy split into two halves with the TEST-ONLY hook (see its
            // own comment above) run in between, purely so a test can
            // deterministically land a writer commit (or two, for ABA)
            // WHILE this copy is in progress -- exactly the window a real
            // concurrent writer would have to hit, rather than merely
            // before or after it. Functionally equivalent to one whole-
            // struct copy when no hook is installed (the production case).
            config_store_record_t copy;
            uint8_t *copy_bytes = (uint8_t *)&copy;
            const uint8_t *src_bytes = (const uint8_t *)&s_fallback_buf[idx];
            size_t split_at = offsetof(config_store_record_t, tc_type) <
                                       offsetof(config_store_record_t, estop_active_level)
                                   ? (offsetof(config_store_record_t, tc_type) +
                                      offsetof(config_store_record_t, estop_active_level)) /
                                         2u
                                   : sizeof(copy) / 2u;
            memcpy(copy_bytes, src_bytes, split_at);
#ifdef SAFTYFW_HOST_TEST_BUILD
            if (s_fallback_test_hook != NULL) {
                s_fallback_test_hook(); // TEST-ONLY, see its own comment above
            }
#endif
            memcpy(copy_bytes + split_at, src_bytes + split_at, sizeof(copy) - split_at);
            // Barrier: the struct copy above must be complete, as observed by
            // this core, before the re-read of the generation counter below.
            HAL_DMB();
            uint32_t gen2 = s_fallback_gen;
            if (gen1 == gen2) {
                *out = copy;
                s_fallback_taken_count++;
                return true;
            }
            // Generation moved (or is now odd): one or more writer commits
            // landed during this copy -- possibly into the very slot `idx`
            // named, even if s_fallback_active has since returned to a
            // value equal to idx again (ABA). Retry rather than trust it.
        }
        // Exhausted even the fallback's own retries -- only reachable under
        // continuous writer activity far outside this store's real usage
        // pattern (rare, deliberate, single-frame commissioning commits or
        // item-15 volatile installs -- see CONFIG_STORE_SEQLOCK_MAX_RETRIES's
        // own comment for why this is no longer "ARMED-refused-anyway").
        // Fail closed: report "no stable snapshot" rather than
        // risk handing out a torn struct; every caller already has a safe
        // default for exactly this return value.
    }
    return false; // never had a stable snapshot -- caller's !s_loaded path applies
}

// Writer-side counterpart to config_store_seqlock_read() above: bump the
// counter to odd, write the struct, bump to the next even value. Called from
// config_store_write() AND, since item 15, config_store_write_volatile()
// (2026-09-14 review: this comment used to say "only from config_store_
// write()", which stopped being true the moment the volatile path landed --
// corrected here rather than left stale). Both callers are themselves only
// ever reached from link_task (core 0), as sequential cases of the same
// dispatch switch in link_task_handle_raw_frame() -- there is still exactly
// one writer, so this needs no writer-side mutual exclusion of its own, only
// the barriers that make the update visible to READERS on the other core in
// the right order.
static void config_store_seqlock_write(const config_store_record_t *rec)
{
    uint32_t seq = s_seq_counter;
    s_seq_counter = seq + 1u; // odd: tell readers a write is in progress
    // Barrier: the struct write below must not be reordered/hoisted ahead
    // of the counter going odd, as observed by another core -- otherwise a
    // reader could see the OLD (even) counter value while already reading
    // partially-updated struct bytes.
    HAL_DMB();
    s_cached_record = *rec;
    // Tracks the CRC of s_cached_record as of THIS write, for config_store_
    // check_ram_integrity()'s periodic re-CRC (config_check_period_s). This
    // is the one function every legitimate updater of s_cached_record goes
    // through (config_store_write(), config_store_write_volatile(), and
    // config_store_boot_load()'s own equivalent plain assignment before the
    // scheduler starts) -- keeping the record and its tracked CRC updated
    // together here, in one place, is deliberate: see CLAUDE.md's "reset
    // one side of a pair" bug class for what goes wrong when a value and a
    // derived expectation of it are updated from two different call sites
    // instead of one. Only ever read back from link_task (core 0), the same
    // single-writer/single-reader context as this whole function, so it
    // needs no seqlock of its own.
    s_cached_record_crc = config_store_record_crc(rec);
    // Barrier: the struct write above must be complete, as observed by
    // another core, before the counter is published as even again --
    // otherwise a reader could see "even" and trust a struct that has not
    // actually finished landing in SRAM from this core's perspective.
    HAL_DMB();
    s_seq_counter = seq + 2u; // even again: stable, safe for readers

    // Writer-owned fallback double buffer (see s_fallback_buf's comment
    // above): commit *rec into the slot NOT currently marked active, then
    // flip the index -- now wrapped in its own seqlock (s_fallback_gen) so
    // a reader that catches TWO of these commits during one copy can
    // detect it (see s_fallback_gen's comment for the ABA this closes).
    // This function remains the sole writer (link_task, core 0 only) -- no
    // writer-side mutual exclusion is needed, only publishing the update to
    // readers on the other core in the right order, same as the primary
    // seqlock above.
    uint32_t fb_gen = s_fallback_gen;
    s_fallback_gen = fb_gen + 1u; // odd: fallback buffer/index write in progress
    HAL_DMB();
    uint32_t fb_idx = s_fallback_active;
    uint32_t fb_other = 1u - fb_idx;
    s_fallback_buf[fb_other] = *rec;
    // Barrier: the buffer write above must be complete, as observed by
    // another core, before the index flip below is published -- otherwise
    // a reader could see the new index and copy a fallback slot that has
    // not actually finished landing in SRAM yet.
    HAL_DMB();
    s_fallback_active = fb_other;
    // Barrier: the index flip above must be complete, as observed by
    // another core, before the generation counter is published as even
    // again -- otherwise a reader could see "even" and trust an index/
    // buffer pair that has not actually finished landing in SRAM yet.
    HAL_DMB();
    s_fallback_gen = fb_gen + 2u; // even again: stable, safe for readers
    s_fallback_valid = true;
}

static size_t s_cached_slot = CONFIG_STORE_NO_SLOT;
// Which of s_regions[0]/[1] (sector A/B) s_cached_slot indexes into. Only
// meaningful once s_cached_slot != CONFIG_STORE_NO_SLOT; config_store_plan_
// write() ignores it entirely in the NO_SLOT case (starts fresh at sector 0),
// same "don't trust a stale index against a sentinel" discipline as
// s_cached_slot's own callers already follow.
static size_t s_cached_sector = 0;
static bool s_loaded = false;
// True iff the sector held a structurally-intact (magic/CRC/format_version
// all valid) record that config_params_validate_ranges() refused, and no
// OTHER slot in the sector was good -- config_store.h's "Load-time rejection
// diagnostics" case 2, distinct from an ordinary never-committed board (case
// 1, this stays false). See config_store_is_config_rejected()'s own comment.
static bool s_load_rejected = false;
// PS2-03: a record with a seq above the loaded one was refused at boot (too-new
// format after a rollback, or a range rule). s_refused_seq_floor is the highest
// refused seq; the next write seq is placed above it.
static bool s_newer_refused = false;
static uint32_t s_refused_seq_floor = 0u;
static bool s_load_i_present_clamped = false; // M-b
static bool s_load_tc_offset_clamped = false; // review LOW-A: winning record's tc_offset_c was clamped at load

// Module-scope, not a local: SAFTYFW_CONFIG_STORE_FLASH_SIZE is 4096 bytes
// (one erase sector, bootloader/flash_layout.h), and read_latest_or_default()'s
// only caller, config_store_boot_load(), runs from main.c's boot sequence
// step 4 -- before vTaskStartScheduler() -- on core0's pre-scheduler boot
// stack. That stack is pico-sdk's default PICO_STACK_SIZE (0x800 == 2048
// bytes; not overridden anywhere in this project's CMakeLists.txt), so a
// 4096-byte local array here would be a guaranteed overflow of the ENTIRE
// boot stack on its own, independent of whatever else that stack frame
// holds -- not merely tight against a margin baseline. config_store_boot_load()
// is documented (config_store_flash.c's own header comment, "must run once,
// pre-scheduler") to run exactly once before any task exists, so there is no
// concurrent caller to serialize against; a single static buffer is safe.
static uint8_t s_read_sector[SAFTYFW_CONFIG_STORE_NUM_SECTORS][SAFTYFW_CONFIG_STORE_FLASH_SIZE];

// Reads BOTH sectors and hands them to config_store_find_latest_multi_ex(),
// which is the actual arbiter (config_store.h's "A/B sector arbitration"
// comment) -- this function is now just the flash-I/O half of that: no
// erase/switch state lives here, only whatever the two sectors' own bytes
// say right now. `*out_sector` is filled with which sector the winning
// record came from (0 or 1), untouched on a CONFIG_STORE_NO_SLOT return.
static size_t read_latest_or_default(config_store_record_t *out_rec,
                                      size_t *out_sector,
                                      config_store_reject_info_t *out_reject)
{
    // ensure_region()/hal_flash_read() failing here is treated the same as
    // an unreadable/blank sector always was: "a missing part must not abort
    // boot" (max31856_configure()'s own doc comment) applies to
    // configuration exactly as much as to a missing sensor -- fall back to
    // config_store_default() rather than propagate the failure. A read
    // failure on EITHER sector is treated the same way -- there is no
    // partial-arbitration path that trusts one sector's bytes while
    // distrusting the other's read status.
    if (!ensure_region() ||
        hal_flash_read(&s_region, 0, s_read_sector[0], sizeof(s_read_sector[0])) != HAL_OK ||
        hal_flash_read(&s_region_b, 0, s_read_sector[1], sizeof(s_read_sector[1])) != HAL_OK) {
        config_store_default(out_rec);
        return CONFIG_STORE_NO_SLOT;
    }
    const uint8_t *sectors[SAFTYFW_CONFIG_STORE_NUM_SECTORS] = {s_read_sector[0], s_read_sector[1]};
    size_t sector_index = 0;
    size_t latest = config_store_find_latest_multi_ex(sectors, &sector_index, out_rec, out_reject);
    if (latest == CONFIG_STORE_NO_SLOT) {
        config_store_default(out_rec);
    } else {
        *out_sector = sector_index;
    }
    return latest;
}

// Reads the config store once, at boot, before the scheduler/other tasks
// start (same "call this before anything reads the cache" contract as
// spi_owner_init()/relay_owner_start() have in main.c's boot sequence). On a
// blank or corrupt sector this leaves the cache holding config_store_default()
// -- "a missing part must not abort boot" (max31856_configure()'s own doc
// comment) applies to configuration exactly as much as to a missing sensor.
//
// 2026-08-27 fail-open fix: that fallback is silent and correct for an
// ordinary fresh board, but WRONG to leave silent when the sector instead
// held a committed record that config_params_validate_ranges() just refused
// -- see config_store.h's "Load-time rejection diagnostics" block comment.
// That case gets a loud console_uart_puts() line naming the specific field
// and rule that failed (not just "validation failed" -- someone has to debug
// this from a log line alone, on a board with no other output channel this
// early in boot), and s_load_rejected latches so config_store_is_config_
// rejected() can report it to any later consumer. console_uart_puts() is
// safe to call here: console_uart_init() already ran (main.c step ~2, well
// before this function's own call site at step 4) and this is still
// pre-scheduler, the same context console_uart.h's own header comment
// documents as safe.
void config_store_boot_load(void)
{
    config_store_reject_info_t reject_info;
    memset(&reject_info, 0, sizeof(reject_info));

    s_cached_slot = read_latest_or_default(&s_cached_record, &s_cached_sector, &reject_info);
    s_load_rejected = (s_cached_slot == CONFIG_STORE_NO_SLOT) && reject_info.rejected;
    s_refused_seq_floor = reject_info.refused_any ? reject_info.max_refused_seq : 0u;
    s_newer_refused = reject_info.refused_any &&
                      (s_cached_slot == CONFIG_STORE_NO_SLOT ||
                       reject_info.max_refused_seq > s_cached_record.seq);
    s_load_tc_offset_clamped = (s_cached_slot != CONFIG_STORE_NO_SLOT) && reject_info.tc_offset_clamped;
    s_load_i_present_clamped = (s_cached_slot != CONFIG_STORE_NO_SLOT) && reject_info.i_present_clamped;
    s_persisted_record = s_cached_record; // opus review item 4: seed flash-truth from what boot found
    // Seed the periodic RAM-integrity check's tracked CRC from the same
    // boot-loaded record -- config_store_seqlock_write() is not the path
    // taken here (this runs pre-scheduler, single core, same "plain
    // assignment is correct" reasoning as s_fallback_buf[0] just below), so
    // it has to be set explicitly, in the same place s_cached_record itself
    // is seeded, rather than left to default-initialise to 0 and falsely
    // read as a mismatch the first time config_store_check_ram_integrity()
    // ever runs.
    s_cached_record_crc = config_store_record_crc(&s_cached_record);
    // Same seeding for s_persisted_record's own CRC -- see its declaration's
    // comment for why the "known-good copy" also needs its own integrity
    // check, not just s_cached_record.
    s_persisted_record_crc = config_store_record_crc(&s_persisted_record);

    // A fresh boot is exactly what clears the ram_integrity first/second-
    // detection bookkeeping and the recurrence-trip request -- see their own
    // doc comments ("cleared only by a fresh boot"). On real hardware these
    // statics are already zero from a genuine power-on reset; this line
    // exists for the host-test binary, which calls config_store_boot_load()
    // repeatedly within one process and would otherwise carry a prior test's
    // corruption count/recurrence flag into the next (the same class of
    // cross-test static leakage config_store_test_reset_fallback_state()
    // exists to close for the fallback buffer).
    s_ram_integrity_fault_seen_this_boot = false;
    s_ram_integrity_recurrence_pending = false;
    s_ram_integrity_fail_count = 0u;

    // Opus review finding B (2026-09-09): seed the writer-owned fallback
    // buffer from the boot-time record instead of leaving s_fallback_valid
    // false until the first-ever config_store_write(). Before this, a
    // core-1 reader that exhausted the primary seqlock's retries during the
    // window between boot and the first commissioning write got `false`
    // back from config_store_seqlock_read() and fell through to each
    // getter's own accessor default (calibration_missing=true, etc) instead
    // of the perfectly good record this function just loaded and validated
    // -- a real availability regression (nuisance-trip direction only,
    // since every one of those defaults is itself fail-safe) with no
    // matching justification: s_cached_record here is exactly as trustworthy
    // as any later config_store_write() commit (same validation path,
    // config_store_find_latest_multi_ex()/config_params_validate_ranges()
    // via read_latest_or_default() above, or config_store_default() when
    // nothing was ever committed). No concurrent reader exists yet at this
    // point (config_store_boot_load() runs pre-scheduler, single core, same
    // contract this function's header comment already documents), so a
    // plain assignment -- not the seqlock -- is correct and sufficient here.
    s_fallback_buf[0] = s_cached_record;
    s_fallback_active = 0u;
    s_fallback_valid = true;

    if (s_load_rejected) {
        // Two calls, not one. The single formatted line this replaced did not
        // fit: -Wformat-truncation proved at compile time that the fixed
        // consequence text alone needed 167 bytes of a buffer with 111-113
        // left after the field and rule strings, so the part an operator most
        // needs -- what the board is now DOING about it -- is exactly the part
        // that would have been cut off. The consequence text is a constant, so
        // it does not belong in a format buffer at all.
        char line[256];
        // %s on a possibly-NULL field/rule can't happen here: config_store_
        // unpack_ex() only ever sets rejected == true alongside non-NULL
        // field/rule (config_store.c's two RANGE-check call sites always
        // pass real out_field/out_rule pointers to config_params_validate_
        // ranges()), but "?" is printed instead of trusting that invariant
        // silently, matching this codebase's general preference for a
        // defensive fallback over an unverified assumption -- see e.g.
        // config_store.c's REC_OFF_SAFETY_TC_INSTALLED comment for the same
        // discipline applied to a wire byte instead of a pointer.
        snprintf(line, sizeof(line),
                 "SaftyFW: config_store REJECTED a committed record at load "
                 "(seq=%lu): field '%s' -- %s\r\n",
                 (unsigned long)reject_info.seq, reject_info.field ? reject_info.field : "?",
                 reject_info.rule ? reject_info.rule : "?");
        console_uart_puts(line);
        console_uart_puts("SaftyFW: falling back to compiled defaults: "
                          "abs_max_temp_c=0 (S1 will NOT trip until recommissioned), "
                          "calibration_missing stays true, config_crc reports 0 "
                          "(UNCOMMISSIONED).\r\n");
    }

    if (s_newer_refused && !s_load_rejected) {
        // PS2-03: loud, not silent. The loaded record is older than one this
        // build refused (rollback, or a range rule); abs_max/limits may differ.
        // Reachable via config_store_newer_record_refused().
        char line[160];
        snprintf(line, sizeof(line),
                 "SaftyFW: WARN config_store loaded seq=%lu but REFUSED a newer record "
                 "(seq=%lu); recommission/verify limits\r\n",
                 (unsigned long)s_cached_record.seq, (unsigned long)s_refused_seq_floor);
        console_uart_puts(line);
    }

    if (s_load_tc_offset_clamped) {
        // Review LOW-A: loud, not silent. A stored offset beyond the write
        // bound was clamped; the Pico thermocouple may read cooler than the
        // sensor (S1 trips late) until the offset is re-commissioned.
        char line[160];
        snprintf(line, sizeof(line),
                 "SaftyFW: config_store tc_offset_c CLAMPED at load: stored %.1f C -> %.1f C "
                 "(re-commission the safety TC offset)\r\n",
                 (double)reject_info.tc_offset_stored_c, (double)s_cached_record.tc_offset_c);
        console_uart_puts(line);
    }

    if (s_load_i_present_clamped) {
        char line[160];
        snprintf(line, sizeof(line),
                 "SaftyFW: config_store i_present_a CLAMPED at load: stored %.1f A -> %.1f A "
                 "(re-commission the present current)\r\n",
                 (double)reject_info.i_present_stored_a, (double)s_cached_record.i_present_a);
        console_uart_puts(line);
    }

    s_loaded = true;
}

bool config_store_i_present_was_clamped(void)
{
    return s_loaded && s_load_i_present_clamped;
}

bool config_store_tc_offset_was_clamped(void)
{
    return s_loaded && s_load_tc_offset_clamped;
}

bool config_store_is_config_rejected(void)
{
    return s_loaded && s_load_rejected;
}

bool config_store_newer_record_refused(void)
{
    return s_loaded && s_newer_refused;
}

uint32_t config_store_refused_seq_floor(void)
{
    return s_loaded ? s_refused_seq_floor : 0u;
}

uint8_t config_store_get_tc_type(void)
{
    if (!s_loaded) {
        // Defensive: a caller that runs before config_store_boot_load() gets
        // the safe default rather than uninitialised/zeroed memory -- same
        // "safe defaults over silence" discipline the rest of this module
        // follows. This is not the intended call order (main.c always loads
        // first) but a defensive default costs nothing and a wrong tc_type
        // is exactly the kind of silent hazard docs/THERMOCOUPLE.md section 2
        // warns about.
        return CONFIG_STORE_DEFAULT_TC_TYPE;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return CONFIG_STORE_DEFAULT_TC_TYPE;
    }
    return snap.tc_type;
}

bool config_store_get_persisted_check_period_s(uint32_t *out)
{
    if (!s_loaded || out == NULL) {
        return false;
    }
    *out = s_persisted_record.config_check_period_s;
    return true;
}

uint8_t config_store_get_persisted_tc_type(void)
{
    if (!s_loaded) {
        // Same defensive default as config_store_get_tc_type() above, and
        // for the same reason: before boot_load() s_persisted_record is
        // zeroed and 0 is not a valid MAX31856_TC_TYPE_*.
        return CONFIG_STORE_DEFAULT_TC_TYPE;
    }
    // No seqlock, unlike config_store_get_tc_type() above: s_persisted_
    // record is link_task/core-0-only by the single-writer contract
    // documented at its declaration, and nothing on SAFTYFW_CORE_TRIP_PATH
    // reads it.
    return s_persisted_record.tc_type;
}

uint16_t config_store_get_tc_sheath_tau_s(void)
{
    if (!s_loaded) {
        return 0u; // safe default: no compensation until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return 0u;
    }
    return snap.tc_sheath_tau_s;
}

float config_store_get_tc_offset_c(void)
{
    if (!s_loaded) {
        return 0.0f; // safe default: no correction until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return 0.0f;
    }
    return snap.tc_offset_c;
}

bool config_store_is_calibration_missing(void)
{
    if (!s_loaded) {
        return true; // safe default: missing until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return true;
    }
    return snap.calibration_missing;
}

bool config_store_is_abs_max_temp_disabled(void)
{
    if (!s_loaded) {
        return true; // safe default: report disabled until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return true;
    }
    return snap.abs_max_temp_c <= 0.0f; // safety_guards.c's own "ships disabled" test, S1
}

bool config_store_is_rate_guard_disabled(void)
{
    if (!s_loaded) {
        return true; // safe default: report disabled until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return true;
    }
    return snap.max_rate_c_per_min <= 0.0f; // safety_guards.c's own "ships disabled" test, S8
}

bool config_store_is_tc_type_set(void)
{
    if (!s_loaded) {
        return false; // safe default: treat as uncommissioned until proven otherwise
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return false;
    }
    return (snap.fields_set & CONFIG_STORE_SET_TC_TYPE) != 0u;
}

uint8_t config_store_get_estop_active_level(void)
{
    if (!s_loaded) {
        // Same "safe defaults over silence" discipline as
        // config_store_get_tc_type() above, and here the safe default is
        // not merely conventional: ACTIVE_HIGH is the only polarity under
        // which a broken E-stop line reads as STOP. A caller running before
        // the store is loaded must not be handed the polarity that cannot
        // detect a lost signal.
        return DISCRETE_PIN_POLICY_ESTOP_ACTIVE_HIGH;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return DISCRETE_PIN_POLICY_ESTOP_ACTIVE_HIGH;
    }
    return snap.estop_active_level;
}

void config_store_get_ct_cal(config_store_ct_channel_cal_t out[CONFIG_STORE_CT_CAL_NUM_CHANNELS])
{
    if (!s_loaded) {
        // Defensive, same reasoning as config_store_get_tc_type() above: a
        // caller that runs before config_store_boot_load() gets
        // config_store_default()'s shape (every channel calibrated ==
        // false) rather than uninitialised/zeroed memory that happens to
        // look the same today but is not guaranteed to.
        config_store_record_t def;
        config_store_default(&def);
        memcpy(out, def.ct_cal, sizeof(def.ct_cal));
        return;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        config_store_record_t def;
        config_store_default(&def);
        memcpy(out, def.ct_cal, sizeof(def.ct_cal));
        return;
    }
    memcpy(out, snap.ct_cal, sizeof(snap.ct_cal));
}

// SAFETY_CMD_FW_VERSION's config_version/config_crc fields (LINK_PROTOCOL.md
// sec 4), wired to the real cache now that config_store exists -- see
// link_task.c's link_task_send_fw_version(), which used to hard-code both to
// 0 with a "no config_store yet" comment.
// Return value added 2026-09-14 (review Finding C): callers that must tell
// "genuinely unconfigured" apart from "could not get a stable snapshot right
// now" -- currently only safety_core.c's item-16 backstop -- need this;
// see this function's own doc comment in config_store.h for the full
// reasoning. Every existing call site predates this change and simply
// ignores the return value, which is safe: their behavior (fall back to the
// safe default either way) is unchanged.
bool config_store_get_full_record(config_store_record_t *out)
{
    if (!out) {
        return false;
    }
    if (!s_loaded) {
        config_store_default(out);
        return false;
    }
    if (!config_store_seqlock_read(out)) {
        config_store_default(out);
        return false;
    }
    return true;
}

// See config_store.h's header comment. Meant to be ticked from link_task at
// config_check_period_s cadence (config_check_period_s == 0 disables it --
// link_task.c's own gate, not this function's).
bool config_store_check_ram_integrity(void)
{
    config_store_record_t snap;
    if (!config_store_get_full_record(&snap)) {
        // Not loaded yet, or a transient seqlock-retry exhaustion -- not a
        // corruption finding either way. config_store_get_full_record()
        // already filled *snap* with config_store_default() in this branch,
        // which is NOT what s_cached_record_crc was computed against, so
        // comparing here would be comparing the wrong thing, not merely a
        // stale one. Try again next period.
        return true;
    }
    if (config_store_ram_integrity_ok(&snap, s_cached_record_crc)) {
        return true;
    }

    // Mismatch: the cached record no longer hashes to the CRC it was given
    // at its last legitimate install, i.e. it changed underneath this check
    // without going through config_store_seqlock_write() -- RAM corruption,
    // not a legitimate update (every legitimate update path keeps the pair
    // in lockstep, per that function's own comment).
    //
    // 2026-09-23 (Opus review of the original config_check_period_s work):
    // this used to install config_store_default() unconditionally.
    // config_store_default() zeroes abs_max_temp_c, which silently disables
    // S1 (safety_guards.c reads abs_max_temp_c straight off the record --
    // it has no separate "is this a real threshold" check), and the install
    // went through config_store_seqlock_write() directly, bypassing
    // config_store_write_ex()'s "refuse while ARMED" gate -- installing a
    // brand-new record, defaults or not, into a board that may be energized
    // right now. Neither is acceptable for a corruption REPAIR, which must
    // never itself make the board less safe than the corruption already did.
    //
    // Correct repair: restore from s_persisted_record, the RAM mirror of
    // flash truth (updated only by config_store_boot_load() and a confirmed
    // successful flash write, never by a RAM-only volatile install -- see
    // its own doc comment above). That is real, already-committed
    // configuration, not compiled defaults, so a genuine abs_max_temp_c
    // survives a RAM-corruption repair intact. Restoring the WHOLE record
    // (seq included) also keeps s_cached_record's seq in lockstep with
    // s_persisted_record's, so config_store_is_volatile_dirty() correctly
    // reads false afterward -- a repair is not a volatile install and must
    // not be mistaken for one.
    //
    // calibration_missing is forced true on the restored copy regardless of
    // what was persisted: SAFETY_MODEL.md section 4 says "reload from flash,
    // report calibration_missing", and this repair is exactly the class of
    // event that report exists for -- something wrote over RAM that no
    // config path should ever be able to reach.
    //
    // First detection this boot: reload only (WARN via calibration_missing,
    // already an existing signal safety_core.c/the LCD read). Second
    // (recurrence) detection: also latch s_ram_integrity_recurrence_pending,
    // which safety_core.c's SAFETY_TRIP_CONFIG_CORRUPT (S16) check reads
    // every tick -- "corrupted once is a fluke worth a warning; corrupted
    // twice in one boot means something is actively stomping RAM and the
    // record can no longer be trusted enough to keep running on."
    s_ram_integrity_fail_count++;

    // 2026-09-23 (s_persisted_record CRC hardening, coordinator-required
    // follow-up to the above): s_persisted_record is RAM too, and RAM is
    // exactly what just got proven untrustworthy this tick -- restoring FROM
    // a corrupted "known-good" copy would silently install the corruption
    // instead of catching it. Check it the same way, with the same pure
    // helper, before trusting it as a repair source. Do NOT re-read flash
    // here: read_latest_or_default() uses two full-sector static buffers
    // scoped to boot only, too much DRAM to reserve for a periodic link_task
    // tick.
    if (!config_store_ram_integrity_ok(&s_persisted_record, s_persisted_record_crc)) {
        // No known-good copy exists: s_cached_record just failed, and the
        // only fallback RAM copy has also failed. A WARN-and-repair here
        // would repair FROM corruption. Skip straight to requesting the
        // trip -- this boot's config_store can no longer be trusted at all,
        // regardless of first/second-detection bookkeeping.
        s_ram_integrity_recurrence_pending = true;
        char both_failed_line[160]; // worst-case count digits: 149 bytes formatted
        snprintf(both_failed_line, sizeof(both_failed_line),
                 "ram_integrity: BOTH cached and persisted copies failed CRC (count %lu) -- "
                 "no known-good copy, requesting trip immediately, no repair attempted",
                 (unsigned long)s_ram_integrity_fail_count);
        log_task_log(LOG_LEVEL_ERROR, "config", both_failed_line);
        return false;
    }

    config_store_record_t repaired = s_persisted_record;
    repaired.calibration_missing = true;

    bool discarded_volatile_install = (snap.seq != s_persisted_record.seq);

    // config_store_seqlock_write() already updates s_cached_record_crc
    // itself (its own comment above explains why every legitimate updater
    // goes through it for exactly this reason) -- a second assignment here
    // was redundant (2026-09-23 Opus review advisory).
    config_store_seqlock_write(&repaired);

    // 128, not 96: the longest formatted message below (the "repaired from
    // persisted RAM mirror" wording, worst-case count digits) needs 113
    // bytes -- the old 96-byte buffer silently truncated at count >= 10
    // (2026-09-23 Opus review advisory).
    char line[128];
    if (discarded_volatile_install) {
        snprintf(line, sizeof(line),
                 "ram_integrity repair discarded a live volatile install (seq %lu != persisted %lu)",
                 (unsigned long)snap.seq, (unsigned long)s_persisted_record.seq);
        log_task_log(LOG_LEVEL_WARN, "config", line);
    }

    if (s_ram_integrity_fault_seen_this_boot) {
        s_ram_integrity_recurrence_pending = true;
        snprintf(line, sizeof(line),
                 "ram_integrity corruption RECURRED this boot (count %lu) -- restored, requesting trip",
                 (unsigned long)s_ram_integrity_fail_count);
        log_task_log(LOG_LEVEL_ERROR, "config", line);
    } else {
        s_ram_integrity_fault_seen_this_boot = true;
        snprintf(line, sizeof(line),
                 "ram_integrity corruption detected, repaired from persisted RAM mirror (count %lu), calibration_missing set",
                 (unsigned long)s_ram_integrity_fail_count);
        log_task_log(LOG_LEVEL_WARN, "config", line);
    }
    return false;
}

bool config_store_ram_integrity_recurrence_pending(void)
{
    return s_ram_integrity_recurrence_pending;
}

uint32_t config_store_get_ram_integrity_fail_count(void)
{
    return s_ram_integrity_fail_count;
}

uint8_t config_store_get_config_version(void)
{
    if (!s_loaded) {
        return 0;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return 0;
    }
    // config_store_seq_to_version() (config_store.c, pure/host-tested) is
    // the actual mapping -- see its own header comment in config_store.h for
    // why this can no longer be a bare truncating `& 0xFFu`: that collided
    // with the "never loaded" sentinel (0) every 256th commit.
    return config_store_seq_to_version(snap.seq);
}

// See config_store.h's own doc comment for the contract. Deliberately reads
// s_cached_record only through config_store_seqlock_read() (never a plain
// struct read) so a trip-path caller can never observe a torn cache -- the
// same discipline every other cache getter in this file follows;
// s_persisted_record needs no such guard, per its own single-writer,
// core-0-only comment above.
bool config_store_is_volatile_dirty(void)
{
    if (!s_loaded) {
        return false;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return false;
    }
    return snap.seq != s_persisted_record.seq;
}

uint8_t config_store_get_persisted_config_version(void)
{
    if (!s_loaded) {
        return 0;
    }
    return config_store_seq_to_version(s_persisted_record.seq);
}

uint16_t config_store_get_config_crc(void)
{
    if (!s_loaded) {
        return 0;
    }
    config_store_record_t snap;
    if (!config_store_seqlock_read(&snap)) {
        return 0;
    }
    // See config_store.h's own header comment on this function for the full
    // reasoning: seq == 0 is the same sentinel config_store_get_config_
    // version() already treats as "no CRC-verified record was ever
    // committed" (never written, OR committed-then-rejected-at-load), and
    // this getter must report the same "not confirmed" answer for the same
    // reason config_store_confirm_crc_ok() does -- KilnFW's safety_page.html/
    // diagnostics_page.html test THIS field, alone, for "UNCOMMISSIONED".
    // Returning the default record's own real (non-zero) packed CRC here,
    // as this function did before this fix, made a never-committed OR
    // rejected-at-load board read back as commissioned on both pages.
    if (snap.seq == 0u) {
        return 0u;
    }
    return (uint16_t)(config_store_record_crc(&snap) & 0xFFFFu);
}

typedef struct {
    hal_flash_region_t *region; // s_regions[plan.sector_index] -- the ONLY
                                 // sector this callback touches; the other
                                 // one (holding the still-current record
                                 // whenever needs_erase is true) is never
                                 // passed here at all, so there is no way for
                                 // this callback to erase or program the
                                 // sector a crash must still be able to fall
                                 // back on.
    size_t  next_write_slot;
    bool    needs_erase;
    uint8_t record[CONFIG_STORE_RECORD_LEN];
    hal_status_t result; // persist/save logging audit (2026-09-06): this file's
                          // own header comment used to argue the erase/program
                          // status could never be anything but HAL_OK here, and
                          // discarded it -- but update_task.c's near-identical
                          // update_metadata_write_cb() was fixed the same day
                          // ("discarding it would let a failed erase/program
                          // still report success up the call chain") for the
                          // exact same shape of call. hal_flash_safe_execute()'s
                          // own HAL_OK only means the callback RAN, not that the
                          // op it ran succeeded, so this must be captured and
                          // checked by config_store_write() too -- see that
                          // function below.
} config_store_write_args_t;

// Read-only check: are all CONFIG_STORE_RECORD_LEN bytes at `slot_index`
// within `region` still erased (0xFF)? Used two ways below: (1) before
// programming, to refuse writing over a torn/leftover slot instead of
// silently AND-corrupting it (see hal_flash_program()'s doc comment on
// AND-programming semantics); (2) is reused conceptually by the read-back
// verify in config_store_write_cb(), which compares against the actual
// intended bytes rather than merely "still erased". hal_flash_read() carries
// no execution-context restriction (hal_flash.h), so this may be called from
// ordinary task context, outside any hal_flash_safe_execute() callback.
static bool config_store_flash_slot_is_erased(hal_flash_region_t *region, size_t slot_index)
{
    uint8_t buf[CONFIG_STORE_RECORD_LEN];
    if (hal_flash_read(region, (uint32_t)slot_index * CONFIG_STORE_RECORD_LEN, buf,
                        sizeof(buf)) != HAL_OK) {
        return false; // fail closed: an unreadable slot is not provably erased
    }
    for (size_t i = 0; i < sizeof(buf); i++) {
        if (buf[i] != 0xFFu) {
            return false;
        }
    }
    return true;
}

// KILNLINK_ROBUSTNESS_AUDIT_2026-10-09 L3: true iff `to_write`, with the
// persisted record's seq in place of its own, packs to exactly the bytes in
// the slot the persisted record was loaded from or last written to. False
// when there is no valid persisted record, or the slot cannot be read --
// both fall through to a real write. Static buffers: 2 x 512 bytes would
// otherwise sit on link_task's stack, and only link_task writes this store.
static uint8_t s_noop_packed[CONFIG_STORE_RECORD_LEN];
static uint8_t s_noop_flash[CONFIG_STORE_RECORD_LEN];

static bool config_store_write_is_noop(const config_store_record_t *to_write)
{
    if (s_cached_slot == CONFIG_STORE_NO_SLOT || s_persisted_record.seq == 0u ||
        s_cached_sector >= SAFTYFW_CONFIG_STORE_NUM_SECTORS) {
        return false;
    }
    config_store_record_t probe = *to_write;
    probe.seq = s_persisted_record.seq;
    config_store_pack(&probe, s_noop_packed);
    if (hal_flash_read(s_regions[s_cached_sector], (uint32_t)s_cached_slot * CONFIG_STORE_RECORD_LEN,
                       s_noop_flash, sizeof(s_noop_flash)) != HAL_OK) {
        return false;
    }
    return memcmp(s_noop_packed, s_noop_flash, sizeof(s_noop_flash)) == 0;
}

static void config_store_write_cb(void *param)
{
    config_store_write_args_t *a = (config_store_write_args_t *)param;
    a->result = HAL_OK;
    if (a->needs_erase) {
        a->result = hal_flash_erase(a->region, 0, SAFTYFW_CONFIG_STORE_FLASH_SIZE);
        if (a->result != HAL_OK) {
            return; // do not attempt the program half over a failed erase
        }
    }
    a->result = hal_flash_program(a->region,
                                   (uint32_t)a->next_write_slot * CONFIG_STORE_RECORD_LEN,
                                   a->record, CONFIG_STORE_RECORD_LEN);
    if (a->result != HAL_OK) {
        return;
    }

    // Read-back verify (D2 fix, docs/audits/
    // rp2040_config_store_write_atomicity_2026-09-14.md): hal_flash_program()
    // returning HAL_OK means only "the program instruction sequence ran", not
    // "flash now holds the bytes we asked for" -- hal_flash_program()'s own
    // AND-programming doc comment says a non-erased target byte silently
    // becomes `existing & new`, and both hal_flash_program() and this
    // callback would otherwise report success regardless. This is the same
    // "a write's return code alone cannot be trusted" lesson
    // boot_guard_mark_healthy() (main_boot_early.c) learned the hard way for
    // an NVS write that reported HAL_OK while the persisted value never
    // actually changed -- read-back verification is the fix there too.
    // Compare against the exact record bytes just asked to be written, not
    // merely "is this slot non-erased now": a partially-landed program can
    // still leave some bits erased while others are wrong.
    uint8_t verify[CONFIG_STORE_RECORD_LEN];
    hal_status_t verify_status =
        hal_flash_read(a->region, (uint32_t)a->next_write_slot * CONFIG_STORE_RECORD_LEN, verify,
                       CONFIG_STORE_RECORD_LEN);
    if (verify_status != HAL_OK || memcmp(verify, a->record, CONFIG_STORE_RECORD_LEN) != 0) {
        // Do not claim success: the slot's on-flash bytes disagree with what
        // was just asked to be written. HAL_IO is the existing catch-all
        // config_store_flash_rc_reason() already maps to "insufficient
        // resources" (see hal_status_to_config_store_flash_rc() above) -- the
        // caller sees a real failure reason, not a silent "ok".
        a->result = HAL_IO;
    }
}

// Writes `rec` as the new current config record. Refused while ARMED unless
// heat is confirmed off (config_store_write_ex() with a heat_safe evaluated by
// the caller; this heat_safe-less overload never claims it, so it is always
// refused while ARMED) -- checked here,
// against relay_owner_get_state(), not left to the caller, so every write
// path gets the same guarantee regardless of who calls this. Returns false
// and sets `*out_reason` to a human-readable explanation on refusal (ARMED)
// or on a flash_safe_execute() failure; the caller is expected to surface
// that string over HTTP/PC UART the same way other refusal reasons in this
// codebase are (see config_store_write_decision_reason()).
//
// Wire handlers (SET_CONFIG, SET_CT_CAL, COMMIT_CONFIG) all call
// config_store_write_ex() with a live heat_safe instead; this overload is
// the conservative one for callers with no heat evaluation.
bool config_store_write(const config_store_record_t *rec, const char **out_reason)
{
    // 2026-09-15 (Opus review item 6): this overload has no heat_safe input
    // at all -- it must never delegate an ARMED tc_type-only-looking change
    // to config_store_write_ex(rec, false, out_reason), since that `false`
    // would be read by config_store_decide_write_ex() as "heat state
    // checked and found NOT safe," producing CONFIG_STORE_WRITE_REFUSED_
    // ARMED_HEAT_ON -- a specific safety claim ("heat is on") this path
    // never actually determined. Checked here, ahead of the delegation, so
    // that specific case gets its own honest, distinct refusal reason
    // instead. Every other case (not ARMED, or ARMED with more than just
    // tc_type differing) is unaffected by heat_safe's value either way, so
    // delegating below is still correct for them.
    bool armed = relay_owner_get_state() == RELAY_OWNER_STATE_ARMED;
    bool tc_type_only_change = config_store_only_tc_type_differs(&s_persisted_record, rec);
    if (armed && tc_type_only_change) {
        if (out_reason != NULL) {
            *out_reason = config_store_write_decision_reason(CONFIG_STORE_WRITE_REFUSED_ARMED_HEAT_UNKNOWN);
        }
        return false;
    }
    return config_store_write_ex(rec, false, out_reason, NULL);
}

static bool config_store_heat_possible(void);

bool config_store_write_ex(const config_store_record_t *rec, bool heat_safe, const char **out_reason,
                            config_store_write_decision_t *out_decision)
{
    bool armed = relay_owner_get_state() == RELAY_OWNER_STATE_ARMED;
    // Opus review item 4: compare against what is actually persisted on
    // flash, not s_cached_record -- see s_persisted_record's own doc comment
    // for why the RAM record can already carry an unpersisted volatile
    // install's other param changes at this point.
    bool tc_type_only_change = config_store_only_tc_type_differs(&s_persisted_record, rec);
    // 2026-09-18 CT-auto-zero deadlock fix: a single channel's
    // zero_counts/k_ct_v_per_a-only change is the second (and, today, only
    // other) narrow-change shape this decision accepts -- see
    // config_store_only_ct_cal_differs()'s header comment (config_store.h)
    // for the safety argument. The two comparators compare disjoint field
    // sets, so at most one of them can be true for a real change, and ORing
    // them is safe. A record identical to the persisted one makes BOTH false
    // (each requires its own field to differ), so an identical write is
    // treated like any other full-record write by the decision below: allowed
    // while idle, refused while ARMED. Identical writes do happen (a
    // COMMIT_CONFIG with nothing staged, a repeated SET_CONFIG or SET_CT_CAL,
    // KILNLINK_ROBUSTNESS_AUDIT_2026-10-09 L3); an allowed one is answered
    // without a flash write further down.
    bool ct_cal_only_change = config_store_only_ct_cal_differs(&s_persisted_record, rec);
    bool narrow_change_only = tc_type_only_change || ct_cal_only_change;
    config_store_write_decision_t decision =
        config_store_decide_write_ex(armed, narrow_change_only, heat_safe);
    if (decision != CONFIG_STORE_WRITE_OK) {
        if (out_reason != NULL) {
            // 2026-09-15 (Opus re-review N4): a MIXED change while ARMED
            // (tc_type differs AND at least one other field also differs)
            // used to fall through to the same generic ARMED string as
            // every other refusal, giving no hint that a tc_type-ONLY
            // change would have been allowed through. Name the actual
            // shape of the refusal here instead, ahead of the generic
            // reason lookup, so the caller/log/wire path sees the real
            // reason for exactly this decision value.
            if (decision == CONFIG_STORE_WRITE_REFUSED_ARMED &&
                s_persisted_record.tc_type != rec->tc_type) {
                *out_reason = "refused: relay is ARMED and this change also modifies field(s) "
                              "other than thermocouple type -- only thermocouple type may "
                              "change while ARMED";
            } else {
                *out_reason = config_store_write_decision_reason(decision);
            }
        }
        if (out_decision != NULL) {
            *out_decision = decision;
        }
        return false;
    }

    if (!ensure_region()) {
        // Same NOT_PERMITTED family as a flash_safe_execute() failure below
        // -- the region has never bound (e.g. this is somehow called before
        // any successful boot_load), which is exactly the "safe execution
        // isn't possible at all" class config_store_flash_rc_reason()
        // already names, not a transient timeout.
        if (out_reason != NULL) {
            *out_reason = config_store_flash_rc_reason(CONFIG_STORE_FLASH_RC_NOT_PERMITTED);
        }
        if (out_decision != NULL) {
            *out_decision = CONFIG_STORE_WRITE_FLASH_FAILURE;
        }
        return false;
    }

    config_store_record_t to_write = *rec;
    to_write.format_version = CONFIG_STORE_FORMAT_VERSION;
    // PS2-03: above both the live seq and any refused record seq, so a write
    // made under a rolled-back image can never lose to the newer image
    // refused record after a roll-forward.
    to_write.seq = ((s_cached_record.seq > s_refused_seq_floor) ? s_cached_record.seq
                                                                 : s_refused_seq_floor) + 1u;
    // CT_CHANNEL_MASK.md step 3: keep the legacy ct_topology byte in
    // sync with zone_ct_channel on every write, so a board downgraded to
    // firmware that cannot see zone_ct_channel still reads a meaningful
    // topology (a genuine split collapsing to SUMMED, never PER_ZONE).
    // Applied to the copy that is actually persisted/published, not to
    // the caller's record, and after the write decision above so it can
    // never turn a refusal into a write.
    config_store_backfill_legacy_ct_topology(&to_write);

    // KILNLINK_ROBUSTNESS_AUDIT_2026-10-09 L3: a record whose bytes are
    // exactly what the current slot already holds is not written again.
    // Without this, every replayed COMMIT_CONFIG / SET_CONFIG / SET_CT_CAL
    // programmed a fresh slot (and erased a sector every eighth time, under
    // hal_flash_safe_execute(), which stalls both cores). Placed after the
    // write decision above, so it can never turn a refusal into a success.
    // The comparison is against the slot's real flash bytes, packed with the
    // persisted seq -- not against the RAM mirror -- so it only ever skips a
    // write whose result is provably already on flash; anything else
    // (different content, a migrated older-format record, an unreadable slot)
    // takes the full write path below, erased-slot check and read-back
    // included.
    if (config_store_write_is_noop(&to_write)) {
        // Same RAM effect a real write of this content would have: the
        // cached record becomes flash truth again, which also drops a prior
        // volatile install (config_store_is_volatile_dirty() goes false).
        config_store_record_t same = to_write;
        same.seq = s_persisted_record.seq;
        config_store_seqlock_write(&same);
        s_persisted_record = same;
        s_persisted_record_crc = config_store_record_crc(&s_persisted_record);
        if (out_reason != NULL) {
            *out_reason = "ok (unchanged, no flash write)";
        }
        if (out_decision != NULL) {
            *out_decision = CONFIG_STORE_WRITE_OK;
        }
        return true;
    }

    // config_store.h's "A/B sector arbitration" -- this plan names which
    // sector this write actually targets, and whether that sector needs an
    // erase first. When it is a sector SWITCH (needs_erase == true), the
    // target is always the OTHER sector from s_cached_sector -- the one
    // holding the still-valid current record is passed to config_store_
    // write_cb() only as a value already captured in s_cached_record, never
    // as `args.region`, so this callback cannot erase or reprogram it no
    // matter when a crash interrupts it.
    config_store_write_plan_t plan = config_store_plan_write(s_cached_sector, s_cached_slot);

    // D2 fix (docs/audits/rp2040_config_store_write_atomicity_2026-09-14.md):
    // config_store_plan_write()/config_store_next_write_slot() (config_store.c,
    // pure) pick the next slot purely by arithmetic (latest+1, wrapping),
    // trusting that a slot never yet written since the sector's last erase is
    // still blank. A prior write torn by a power cut mid-program breaks that
    // assumption: the torn slot fails its own CRC at the next boot scan (so
    // config_store_find_latest_multi_ex() correctly skips it and s_cached_slot
    // lands on the last GOOD slot before it), but the torn slot's bytes are
    // still sitting there, non-erased. The very next write would then land
    // back on that exact slot (latest_good + 1 == the torn one) and PROGRAM
    // over it -- hal_flash_program()'s AND-programming semantics mean any bit
    // the new record needs to be 1 that the torn write already cleared to 0
    // stays 0, silently corrupting the new record while every flash call
    // still reports HAL_OK. Guard against this here, not in the pure layer,
    // because only this file can actually read flash to find out: if the
    // plan does not already call for an erase, but the slot it is about to
    // program into is not actually still erased, treat it exactly like the
    // sector-full case -- switch to the OTHER sector and erase it first. The
    // sector holding the current, still-valid record (s_cached_sector) is
    // never the one erased here, so the same "never touch the sector holding
    // the live record" atomicity guarantee this file's header comment
    // describes for the ordinary 8th-write case holds for this path too. The
    // s_cached_slot == CONFIG_STORE_NO_SLOT case (never a CRC-valid record
    // anywhere) has no "other" sector to protect, so it simply erases sector
    // 0, the only sector plan_write ever targets from NO_SLOT.
    if (!plan.needs_erase &&
        !config_store_flash_slot_is_erased(s_regions[plan.sector_index], plan.slot_index)) {
        plan.sector_index =
            (s_cached_slot == CONFIG_STORE_NO_SLOT) ? 0u : ((s_cached_sector == 0u) ? 1u : 0u);
        plan.slot_index = 0;
        plan.needs_erase = true;
    }

    // PS2-04: an erase (log wrap, or the torn-slot fallback just above)
    // runs under hal_flash_safe_execute(), which locks core 1 out for the
    // whole sector erase (~45 ms typical, ~400 ms worst case), stopping the
    // guards and the relay owner while the relay may be energized. The
    // narrow tc_type / ct_cal writes are allowed while ARMED only when they
    // are a single page program; one that needs an erase waits for disarm.
    // Owner decision 2026-11-29: an erase under ARMED is allowed when heat is
    // safe (K4 de-energized, ESP confirms no run). Re-check the Pico's own
    // probe here, in the same call as the lockout: REQUEST_ENABLE is handled
    // on this same link task so it cannot interleave, and core 1 (relay
    // owner) is locked out for the erase itself. No registered probe means
    // fail closed (config_store_heat_possible() falls back to ARMED).
    if (config_store_armed_erase_refused(armed, plan.needs_erase, heat_safe,
                                         (armed && plan.needs_erase) ? config_store_heat_possible()
                                                                      : false)) {
        if (out_reason != NULL) {
            *out_reason =
                config_store_write_decision_reason(CONFIG_STORE_WRITE_REFUSED_ARMED_NEEDS_ERASE);
        }
        if (out_decision != NULL) {
            *out_decision = CONFIG_STORE_WRITE_REFUSED_ARMED_NEEDS_ERASE;
        }
        return false;
    }

    config_store_write_args_t args;
    args.region = s_regions[plan.sector_index];
    args.next_write_slot = plan.slot_index;
    args.needs_erase = plan.needs_erase;
    args.result = HAL_NOT_READY; // overwritten by the callback if it ever runs
    config_store_pack(&to_write, args.record);

    hal_status_t status = hal_flash_safe_execute(config_store_write_cb, &args, 1000u);
    // Both must succeed: `status` reports whether the callback ran at all
    // (lockout handshake), args.result reports whether the erase/program it
    // ran actually landed -- see config_store_write_args_t's own result field
    // comment for why neither check alone is sufficient (a HAL_OK `status`
    // with a failed args.result used to be silently reported as success).
    if (status != HAL_OK || args.result != HAL_OK) {
        // Surface WHICH failure mode this was, not a single opaque string --
        // see config_store_flash_rc_reason()'s header comment (config_store.h)
        // for why "the other core never answered the lockout" (TIMEOUT) and
        // "safe execution isn't possible at all" (NOT_PERMITTED) must not be
        // reported identically: one is a transient/bench condition, the
        // other is a firmware init-order bug. hal_flash_safe_execute()
        // already made this same distinction (hal_status_t); translated back
        // to the legacy CONFIG_STORE_FLASH_RC_* value so config_store_flash_
        // rc_reason()'s existing strings need no change.
        hal_status_t failing_status = (status != HAL_OK) ? status : args.result;
        int rc;
        (void)hal_status_to_config_store_flash_rc(failing_status, &rc);
        if (out_reason != NULL) {
            *out_reason = config_store_flash_rc_reason(rc);
        }
        if (out_decision != NULL) {
            *out_decision = CONFIG_STORE_WRITE_FLASH_FAILURE;
        }
        return false;
    }

    // Seqlock write, not a plain struct assignment (2026-09-09): every
    // reader above runs on the OTHER core (SAFTYFW_CORE_TRIP_PATH) with no
    // other synchronisation against this update -- see the seqlock block
    // near s_cached_record's declaration for the full reasoning.
    // s_cached_slot/s_cached_sector are NOT part of this: they are read
    // only by this same function (config_store_plan_write() above, next
    // call), never by a reader on the other core, so they need no seqlock
    // protection of their own.
    config_store_seqlock_write(&to_write);
    s_cached_slot = plan.slot_index;
    s_cached_sector = plan.sector_index;
    s_newer_refused = false; // PS2-03: this record now supersedes the refused one
    s_persisted_record = to_write; // opus review item 4: this landed in flash -- update flash-truth
    s_persisted_record_crc = config_store_record_crc(&s_persisted_record);
    if (out_reason != NULL) {
        *out_reason = "ok";
    }
    if (out_decision != NULL) {
        *out_decision = CONFIG_STORE_WRITE_OK;
    }
    return true;
}

// 2026-10-09 guard-fixes review HIGH-1/MED-1: the volatile-install gate.
//
// WHEN the gate applies ("heat possible"): the installer registers a probe
// (config_store_set_heat_possible_probe(), link_task registers one built on
// the same fail-closed signal as the tc_type gate: K4 energized, a recent
// REQUEST_ENABLE(true), a stale/absent ESP context, or any ESP heat flag).
// Without a registered probe the gate falls back to the old, stricter-than-
// needed "relay_owner is ARMED" rule, so a host build or a boot-order slip
// never silently opens it. GRACE/INIT/TRIPPED cannot energize K4, so they
// never trigger the gate by themselves. (With the probe registered, a stale
// or absent ESP context also counts as heat possible, so in GRACE/idle right
// after boot, before the first context frame, the gate DOES apply and an
// early ESP config replay that loosens a field is refused until context
// arrives -- fail-closed and intended; do not "fix" the code to the old text.)
//
// WHAT the gate refuses: config_store_volatile_would_loosen_safety()
// (config_store.c) -- ANY trip-relevant field that differs from the running
// record, except an explicit allowlist of non-safety fields and provable
// tightenings. Fail-closed: a field added later is refused by default.
static config_store_heat_possible_probe_t s_heat_possible_probe = NULL;

void config_store_set_heat_possible_probe(config_store_heat_possible_probe_t probe)
{
    s_heat_possible_probe = probe;
}

static bool config_store_heat_possible(void)
{
    if (s_heat_possible_probe != NULL) {
        return s_heat_possible_probe();
    }
    return relay_owner_get_state() == RELAY_OWNER_STATE_ARMED;
}

// KILN_PROFILES_PLAN.md item 15 -- see config_store.h's own doc comment on
// this function for the full contract. Deliberately does NOT call
// config_store_decide_write() (no flash-stall/ARMED-flash-I/O check -- this
// path never reaches config_store_write()'s flash I/O, so it never needs
// relay_owner_get_state() for THAT reason) and does NOT touch s_regions/
// hal_flash_safe_execute()/s_cached_slot/s_cached_sector -- nothing here is
// persisted.
//
// It DOES consult the heat-possible gate above for a second reason
// (2026-09-14 review Finding A, widened 2026-10-09): while heat is possible,
// refuse any install that changes a trip-relevant field (fail-closed, see
// config_store_volatile_would_loosen_safety() in config_store.c). This is
// not the same gate config_store_decide_write() runs (that one refuses ALL
// writes while ARMED, for a flash-stall reason that does not apply here).
// Idle and de-energized, every install is allowed.
//
// The only side effect on success is the seqlock-guarded update of
// s_cached_record, exactly the field every guard and every config_store_
// get_*()/config_store_confirm_crc_ok() reader already treats as "the
// live config" regardless of whether it came from flash or from here.
bool config_store_write_volatile(const config_store_record_t *rec, const char **out_reason)
{
    if (rec == NULL) {
        if (out_reason != NULL) {
            *out_reason = config_store_flash_rc_reason(CONFIG_STORE_FLASH_RC_NOT_PERMITTED);
        }
        return false;
    }

    config_store_record_t to_write = *rec;
    to_write.format_version = CONFIG_STORE_FORMAT_VERSION;
    to_write.seq = s_cached_record.seq + 1u;
    // CT_CHANNEL_MASK.md step 3: keep the legacy ct_topology byte in
    // sync with zone_ct_channel on every write, so a board downgraded to
    // firmware that cannot see zone_ct_channel still reads a meaningful
    // topology (a genuine split collapsing to SUMMED, never PER_ZONE).
    // Applied to the copy that is actually persisted/published, not to
    // the caller's record. 2026-10-09 review INFO: done BEFORE the heat-
    // possible comparison below, so a stale legacy ct_topology in the
    // caller's record is not refused spuriously -- the comparison sees
    // exactly the bytes that would be installed.
    config_store_backfill_legacy_ct_topology(&to_write);

    if (config_store_heat_possible() &&
        config_store_volatile_would_loosen_safety(&s_cached_record, &to_write)) {
        if (out_reason != NULL) {
            *out_reason = config_store_write_decision_reason(CONFIG_STORE_WRITE_REFUSED_ARMED);
        }
        return false;
    }

    // Seqlock write, not a plain struct assignment -- identical reasoning to
    // config_store_write()'s own call just above: every reader of
    // s_cached_record runs on the other core with no other synchronisation
    // against this update. Bypassing the seqlock here would hand the trip
    // path a torn record, precisely the defect 98d237b0 fixed for the flash
    // path -- this function exists so that fix's guarantee also covers the
    // RAM-only path, not so it can be quietly skipped for one of the two
    // writers.
    config_store_seqlock_write(&to_write);
    if (out_reason != NULL) {
        *out_reason = "ok";
    }
    return true;
}

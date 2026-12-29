#ifndef ELEMENT_WATCH_STORE_H
#define ELEMENT_WATCH_STORE_H
/* AGEWATCH: the one small versioned file of the element measurement (ew_rec_t: magic, version, length, CRC32 header + body) in cfg_fs, "<4-byte rev>
 * <record>" through pref_cfg_fs. Same pattern as autotune_az_persist.c: every flash access hops onto bx_flash_worker through flash_hop_run and the
 * caller holds NO lock; a generation makes a write queued behind a clear or a factory reset drop itself.
 *
 * WHEN: written once at the end of a usable firing (a clear deletes the file instead), never during a firing (the feed owns that rule). A damaged, wrong-size
 * or newer-version file reads as BAD: the feed starts empty and the next write replaces it; nothing is ever blocked by it.
 *
 * KILN SCOPE (kiln_scope_cfg_files.c): the record is a measurement of THIS kiln's elements, so a kiln-scope factory reset deletes it
 * (element_watch_store_erase_for_reset) and so do a switch to a different kiln and the restore of a
 * different kiln's backup (kiln_cfg_store.c, the same call: deleted at once, so a restart cannot bring it back); a changed hardware map restarts the zone. Backup: NOT exported (like the all-zones result and the relay counters it is a runtime measurement, and
 * the backup writer's stack is at its ceiling); restoring a kiln's own backup keeps the record. HARD RULE as element_watch.h. */
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "element_watch.h"

#define ELEMENT_WATCH_FILE_PATH "elem_watch.bin" /* inside CFG_FS_MAX_NAME */

typedef enum { EWS_READ_ABSENT = 0, EWS_READ_OK = 1, EWS_READ_BAD = 2, EWS_READ_RETRY = 3 } ews_read_t;

/* write: false when the file could not be written (the feed stays dirty and retries). A generation that moved since `gen` was read is a drop that
 * returns true (the file stays gone; the record is superseded). */
bool element_watch_store_write(const ew_rec_t *rec, uint32_t gen);
/* OK: *out is a structurally valid record; ABSENT: no file; BAD: unusable (size, magic, version, CRC); RETRY: the state could not be determined. */
ews_read_t element_watch_store_read(ew_rec_t *out);
/* Deletes the file (a cleared record has no file; the next usable firing writes a new one). ok when there was none. */
bool element_watch_store_erase(void);
/* kiln_scope_cfg_files.c (reset) and kiln_cfg_store.c (different kiln): delete the file and bump the generation (plus a clear request). ESP_ERR_NOT_FOUND when there was none. */
esp_err_t element_watch_store_erase_for_reset(void);

/* The restore of another kiln's backup, around the write of its zones. set_aside() takes the file away BEFORE that write (a power cut in between must never leave
 * the other kiln's zones with this kiln's record) and hands back a copy; settle() ends it exactly once: forget = the zones were written, the record is gone for good
 * (file and RAM copy); not forget = the write failed, this kiln comes back at the next start, so its record is put back. NULL aside = there was no usable record. */
void *element_watch_store_set_aside(void);
void element_watch_store_settle(void *aside, bool forget);


#endif /* ELEMENT_WATCH_STORE_H */

# kiln_cfg_v3.bin

Generated from the FROZEN kiln_cfg_store_blob_v3_t (kiln_cfg_store.c: 10 slots, ESP blob 896 bytes, Pico half) by
`KILNCTL_REGEN_KILN_CFG_V3_FIXTURE=1` on the kiln_cfg_store host test (no board capture), in the WP C3 commit.
Version byte 3, active_id 2, next_id 6; slots 0, 4 and 8 in use ("V3 slot N", deterministic blob bytes; slot 4 has
a full 896-byte blob), slots 4 and 8 carry a package identity (schema 1, hash 0xC0FFEE00 + slot index). The v3 -> v4
step must carry all of it into the 1152-byte blob arrays. Consumed by test_kiln_cfg_store.c.

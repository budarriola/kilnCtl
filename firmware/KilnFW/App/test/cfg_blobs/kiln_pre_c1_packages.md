# kiln_pre_c1_packages.jsonl

The three kiln-config packages (one JSON object per line) of a real bench backup taken by the pre-C1 (zones v27)
firmware on 2026-12-13: slot 1 is a v27 blob, slots 2 and 3 are v26 blobs. Each `pkg_hash` was computed by that
firmware: boot rehash and export hashed every slot in the v27 canonical form (raw tc_sheath_tau_s padding
included, no model_source). Used by test_zones_blob_golden.c to prove the REAL canonicalisers reproduce those
hashes (no Wi-Fi or credential fields are present in a package).

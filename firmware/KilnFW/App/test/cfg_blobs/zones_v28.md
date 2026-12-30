# zones_v28.bin

Synthesized (no board capture) from zones_v27.bin in the WP C3 commit: version byte 28, real CRC,
896 bytes (the v28 element is 248 bytes; v29 grew it to 272). Zone 0 carries tc_sheath_tau_s = 90,
an identified model (k 31.96, tau 166.9, dead 12.5) with model_source = 2 (EFFECTIVE, a real v28
field, byte 213), zone 1 has no model and model_source 0. The 28->29 step must carry every v28
field and set the loss model (v29) to "none" explicitly. Consumed by test_zones_blob_golden.c.

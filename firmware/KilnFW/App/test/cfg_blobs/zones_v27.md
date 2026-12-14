# zones_v27.bin

Synthesized (no board capture) from zones_v26.bin by tools in the WP C1 commit: version byte 27,
real CRC. Zone 0 carries tc_sheath_tau_s = 90 (v27 field) and an identified model (k 31.96, tau
166.9, dead 12.5); zone 1 has no model. Byte 213 of every zone (the padding the v28 model_source
field now occupies) is stray 0x7F: the 27->28 step must set it explicitly (zone 0 -> 1, zone 1 -> 0),
never adopt it. Consumed by test_zones_blob_golden.c.

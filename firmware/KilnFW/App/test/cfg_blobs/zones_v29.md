# zones_v29.bin

Synthesized (no board capture) from zones_v28.bin in the wizsize commit: version byte 29, real CRC,
the same field values as zones_v28.bin (zone 0 carries tc_sheath_tau_s = 90 and an identified model,
no loss model on any zone). The two padding bytes at offset 6 and 7 (where v30 keeps kiln_volume_dl)
are deliberately 0xFF: on a real v29 board they are undefined, so the 29->30 step must set the kiln
size to 0 (not entered) by name and never adopt them. Consumed by test_zones_blob_golden.c.

# profiles_v4.bin

Synthesized (no board capture) in the WP5a commit from the frozen profile_persisted_v4_t layout: version byte 4,
432 bytes, real CRC32. Profile "ConeSix4": zone_mask 0x05, three ZONE_RAMP segments (200/100/10, 1000/150/0,
1220/60/20 as target C / rate C per hr / dwell min) and one on/off rule (segment 1, zone 2, DWELL, COOLING,
measured above 650 C, time_start 5 s). The 4 -> 5 step must carry every field and set all zone trims to 0 and
trim_seg to 0xFF (none). Consumed by test_profiles_http.c.

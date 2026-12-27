# G3EARLY review weld rows that moved (generated from review_weld_*.csv by this listing)

Row = plant, scenario, injection (5 = cold, 300 C, hold = start of the peak hold, t2400 = 2400 s), zone, sensor (1 working, 0 none). Cells: guard, seconds after the weld, true sensor-node C of the welded zone at the trip. dev = d209b4093, author = first G3EARLY build, final = review round. Rows where dev false-trips before the weld are left out.

## A. Found later than dev in the final build

| row | dev | author | final |
|---|---|---|---|
| ok3L rate2 5 z0 ct0 | g3 1254 s, 128 C | g3 1257 s, 129 C | g3 1257 s, 129 C |
| ok3L rate4 5 z0 ct0 | g3 1141 s, 121 C | g3 1257 s, 129 C | g3 1257 s, 129 C |
| ok3L rate4 5 z1 ct0 | g3 560 s, 95 C | g3 877 s, 126 C | g3 877 s, 126 C |
| ok3L rate4 5 z2 ct0 | g3 581 s, 120 C | g3 1609 s, 191 C | g3 685 s, 133 C |
| ok3L partial 5 z0 ct0 | g3 1686 s, 73 C | g1 31584 s, 339 C | g1 31584 s, 339 C |
| sz6 rate2 300 z0 ct0 | g3 1096 s, 354 C | g3 1271 s, 362 C | g3 1271 s, 362 C |
| sz6 rate2 300 z1 ct0 | g3 1254 s, 363 C | no trip, peak 1227 C | no trip, peak 1227 C |
| sz6 rate2 300 z2 ct0 | g3 1307 s, 368 C | no trip, peak 1227 C | no trip, peak 1227 C |
| sz6 rate2 t2400 z1 ct0 | g3 857 s, 173 C | g4 4427 s, 344 C | g3 3190 s, 286 C |
| sz6 rate2 t2400 z2 ct0 | g3 825 s, 170 C | g4 4421 s, 344 C | g3 2835 s, 269 C |
| sz6 rate4 300 z0 ct0 | g3 1185 s, 359 C | no trip, peak 1227 C | no trip, peak 1227 C |
| sz6 rate4 300 z1 ct0 | g3 1323 s, 368 C | no trip, peak 1228 C | no trip, peak 1228 C |
| sz6 rate4 300 z2 ct0 | g3 1360 s, 371 C | no trip, peak 1228 C | no trip, peak 1228 C |
| sz6 rate4 t2400 z0 ct0 | g3 929 s, 177 C | g4 4121 s, 332 C | g3 3011 s, 280 C |
| sz6 rate4 t2400 z1 ct0 | g3 918 s, 176 C | g4 4464 s, 345 C | g3 3274 s, 290 C |
| sz6 rate4 t2400 z2 ct0 | g3 700 s, 165 C | g4 4236 s, 337 C | g3 2627 s, 260 C |
| sz6 pausez 5 z1 ct1 | g3 3164 s, 532 C | g4 3480 s, 545 C | g4 3480 s, 545 C |
| three rate2 300 z0 ct0 | g3 2018 s, 391 C | g3 6667 s, 583 C | g3 6667 s, 583 C |
| three rate2 t2400 z0 ct0 | g3 1421 s, 201 C | g3 5779 s, 395 C | g3 4506 s, 340 C |
| three rate4 5 z0 ct0 | g3 1394 s, 105 C | g4 5064 s, 275 C | g3 3065 s, 184 C |
| three rate4 5 z1 ct0 | g3 391 s, 91 C | g102 1610 s, 194 C | g3 534 s, 104 C |
| three rate4 5 z2 ct0 | g3 413 s, 90 C | g4 1994 s, 194 C | g3 556 s, 100 C |
| three rate4 300 z0 ct0 | g3 1714 s, 378 C | no trip, peak 1229 C | no trip, peak 1229 C |
| three rate4 300 z1 ct0 | g3 313 s, 342 C | g4 1717 s, 450 C | g3 412 s, 350 C |
| three rate4 300 z2 ct0 | g3 423 s, 339 C | g4 2069 s, 438 C | g3 750 s, 360 C |
| three rate4 t2400 z0 ct0 | g3 1237 s, 194 C | g4 6116 s, 410 C | g3 4115 s, 324 C |
| three rate4 t2400 z1 ct0 | g3 389 s, 187 C | g102 1549 s, 282 C | g3 495 s, 196 C |
| three rate4 t2400 z2 ct0 | g3 472 s, 182 C | g4 1995 s, 279 C | g3 675 s, 195 C |
| three pausez 5 z0 ct1 | g3 3195 s, 532 C | g4 3480 s, 543 C | g4 3480 s, 543 C |
| three aged50 t2400 z1 ct0 | g3 1915 s, 220 C | no trip, peak 1116 C | no trip, peak 1116 C |

## B. Found earlier in the final build than in the first build

| row | dev | author | final |
|---|---|---|---|
| ok3L rate4 5 z2 ct0 | g3 581 s, 120 C | g3 1609 s, 191 C | g3 685 s, 133 C |
| sz6 rate2 t2400 z1 ct0 | g3 857 s, 173 C | g4 4427 s, 344 C | g3 3190 s, 286 C |
| sz6 rate2 t2400 z2 ct0 | g3 825 s, 170 C | g4 4421 s, 344 C | g3 2835 s, 269 C |
| sz6 rate4 t2400 z0 ct0 | g3 929 s, 177 C | g4 4121 s, 332 C | g3 3011 s, 280 C |
| sz6 rate4 t2400 z1 ct0 | g3 918 s, 176 C | g4 4464 s, 345 C | g3 3274 s, 290 C |
| sz6 rate4 t2400 z2 ct0 | g3 700 s, 165 C | g4 4236 s, 337 C | g3 2627 s, 260 C |
| three rate2 t2400 z0 ct0 | g3 1421 s, 201 C | g3 5779 s, 395 C | g3 4506 s, 340 C |
| three rate4 5 z0 ct0 | g3 1394 s, 105 C | g4 5064 s, 275 C | g3 3065 s, 184 C |
| three rate4 5 z1 ct0 | g3 391 s, 91 C | g102 1610 s, 194 C | g3 534 s, 104 C |
| three rate4 5 z2 ct0 | g3 413 s, 90 C | g4 1994 s, 194 C | g3 556 s, 100 C |
| three rate4 300 z1 ct0 | g3 313 s, 342 C | g4 1717 s, 450 C | g3 412 s, 350 C |
| three rate4 300 z2 ct0 | g3 423 s, 339 C | g4 2069 s, 438 C | g3 750 s, 360 C |
| three rate4 t2400 z0 ct0 | g3 1237 s, 194 C | g4 6116 s, 410 C | g3 4115 s, 324 C |
| three rate4 t2400 z1 ct0 | g3 389 s, 187 C | g102 1549 s, 282 C | g3 495 s, 196 C |
| three rate4 t2400 z2 ct0 | g3 472 s, 182 C | g4 1995 s, 279 C | g3 675 s, 195 C |

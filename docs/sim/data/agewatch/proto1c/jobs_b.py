"""job set B (phase 1c goals with sensors): S15 = three healthy reference firings then 15 percent loss in all zones over 3 firings (9 firings, 6 plants x 6 series);
S15Z = one zone ageing alone (30 percent over 2 firings), S50 = a parallel element fails in one zone (step to 75 or 50 percent from firing 4), NEWOLD = elements 20 percent weak from the start, replaced at firing 6;
HL = 8 healthy firings, 36 series; EVSENS = events: sensor swapped, relay rewired, sensor added later, sensor removed."""
import run1c as R
P=list(R.PLANTS); jobs=[]
for sd in range(501,506):
    for pl in P:
        jobs.append((f"S15_{sd}_{pl}",pl,{"AW_N":9,"AW_AGE_END":0.15,"AW_AGE_N":3,"AW_AGE_START":3,"AW_SERIES":sd}))
for sd in (511,512):
    for pl in ("ok2","ok5","large","small"):
        for z in (0,1,2):
            jobs.append((f"S15Z_{sd}_{pl}_z{z}",pl,{"AW_N":8,"AW_AGE_END":0.3,"AW_AGE_N":2,"AW_AGE_START":3,"AW_AGE_ZONE":z,"AW_SERIES":sd}))
for sd in (521,522):
    for pl in ("ok2","ok5","large","small"):
        for fr in (0.75,0.5):
            jobs.append((f"S50_{sd}_{pl}_f{int(fr*100)}",pl,{"AW_N":7,"AW_STEP_K":4,"AW_STEP_FRAC":fr,"AW_STEP_Z":(2 if sd==521 else 1),"AW_SERIES":sd}))
    for pl in ("oz22","oz44"):
        jobs.append((f"S50_{sd}_{pl}_f50",pl,{"AW_N":7,"AW_STEP_K":4,"AW_STEP_FRAC":0.5,"AW_STEP_Z":0,"AW_SERIES":sd}))
for pl in P:
    for sd in (531,532):
        jobs.append((f"NEWOLD_{sd}_{pl}",pl,{"AW_N":9,"AW_AGE_END":0.2,"AW_AGE_N":1,"AW_AGE_START":0,"AW_RENEW_AT":6,"AW_SERIES":sd}))
# events inside a series (plants ok2, small): at firing 4 of 8
for pl in ("ok2","small"):
    jobs.append((f"EVS_swap_{pl}",pl,{"AW_N":8,"AW_SERIES":541,"AW_CTEV":"swap","AW_CTEV_K":4}))
    jobs.append((f"EVS_rewire_{pl}",pl,{"AW_N":8,"AW_SERIES":542,"AW_CTEV":"rewire","AW_CTEV_K":4,"AW_CTEV_Z":1,"AW_CTEV_R":0.7}))
    jobs.append((f"EVS_added_{pl}",pl,{"AW_N":8,"AW_SERIES":543,"AW_CT_MASK":3,"AW_CT_MASK_B":7,"AW_CTEV":"added","AW_CTEV_K":4}))
    jobs.append((f"EVS_removed_{pl}",pl,{"AW_N":8,"AW_SERIES":544,"AW_CT_MASK":7,"AW_CT_MASK_B":5,"AW_CTEV":"removed","AW_CTEV_K":4}))
    jobs.append((f"EVS_autotune_{pl}",pl,{"AW_N":8,"AW_SERIES":546,"AW_KMULT_AT":4,"AW_KMULT_B":1.3}))
    jobs.append((f"EVS_quiet_{pl}",pl,{"AW_N":8,"AW_SERIES":545}))
for sd in range(601,605):
    for pl in P: jobs.append((f"HL_{sd}_{pl}",pl,{"AW_N":8,"AW_SERIES":sd}))   # long healthy series (8 firings) for the false alarm rate of the figure at 3 to 5 firings
R.run(jobs)

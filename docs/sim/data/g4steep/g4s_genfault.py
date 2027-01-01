#!/usr/bin/env python3
"""G4WORN-STEEP real-fault job list (jF.tsv): kinds x plants x zones x injection temperature."""
K = {'dead': ['RX_FAULT=dead'], 'half': ['RX_FAULT=weak', 'RX_FAULT_FRAC=0.5'], 'weld': ['RX_FAULT=weld'], 'pulled': ['RX_FAULT=pulled'],
     'slip15': ['RX_FAULT=tcstep', 'RX_STEP_C=-15'], 'slip40': ['RX_FAULT=tcstep', 'RX_STEP_C=-40'], 'frozen': ['RX_FAULT=frozen'],
     'slide03': ['RX_FAULT=slide', 'RX_SLIDE_CPM=0.3'], 'slide1': ['RX_FAULT=slide', 'RX_SLIDE_CPM=1'], 'detached': ['RX_FAULT=detached'],
     'leg': ['RX_FAULT=weak', 'RX_FAULT_FRAC=0', 'RX_ALSO_ZONE=2']}  # meant as zones 0 and 2 on one dead mains leg, but RX_ALSO_ZONE is ignored without RX_ALSO: only zone 0 is dead in these rows (G4STEEP_STUDY.md section 6 has the rows with two)
P = [('ok3_3z', 'B', 0.9, 'worn3', [0, 2], [1000]), ('ok3_3z', 'B', 1.0, 'healthy3', [0, 2], [1000, 1120]),
     ('ok_3z', 'B', 0.88, 'worn3b', [0], [1000]), ('ok3_1z', 'B_oz', 0.9, 'worn1', [0], [1000]), ('ok3_1z', 'B_oz', 1.0, 'healthy1', [0], [1000, 1120])]
for pl, g, p, nm, zs, ats in P:
    for k, e in K.items():
        for z in zs:
            for at in ats:
                if k == 'leg' and (z != 0 or len(zs) < 2 and 'oz' in g): continue
                if 'oz' in g and k == 'leg': continue
                for ct in (0, 1):
                    if ct and k not in ('dead', 'half', 'weld'): continue
                    print('\t'.join(['F_%s_%s_z%d_at%d_%s' % (nm, k, z, at, 'noct' if ct else 'ct'), pl, g, '6', '10', 'RX_SEED=1', 'RX_PWR_X=%s' % p, 'RX_STRETCH_PCT=100',
                                     'RX_FAULT_AT=%d' % at, 'RX_FAULT_ZONE=%d' % z] + e + (['RX_NOCT=1'] if ct else [])))

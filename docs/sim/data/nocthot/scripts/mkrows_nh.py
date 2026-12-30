import json, sys
CANDS = {'C6': {'NH_R': '1', 'NH_P1': '1', 'NH_MINC': '600', 'NH_P1MINC': '600'}, 'C7': {'NH_R': '1', 'NH_P1': '1', 'NH_MINC': '1000', 'NH_P1MINC': '1000'}, 'C0': {}, 'C1': {'NH_P1': '1'}, 'C2': {'NH_R': '1'}, 'C3': {'NH_R': '1', 'NH_P1': '1'}, 'C4': {'NH_RATE': '0.08'}, 'C5': {'NH_RATE': '0.08', 'NH_P1': '1'}}
SENS = {'ct': {}, 'shared': {'DC_CTSHARED': '1'}, 'none': {'RX_NOCT': '1'}}
def base_rows():
    R = []
    def add(tag, env, **k): R.append(dict(tag=tag, env=env, **k))
    # healthy 3z brackets x cones x vars x sensors
    for sn, se in SENS.items():
        for br in ('low', 'nom', 'high', 'asrun'):
            for prof, cn in ((14, 'c04'), (15, 'c6'), (16, 'c10')):
                if sn == 'shared' and prof == 16: continue
                for var in range(3):
                    add(f'H|3z|{br}|{cn}|v{var}|{sn}', dict(**se), bracket=br, prof=prof, var=var)
    for sn in ('ct', 'none'):
        for prof, cn in ((14, 'c04'), (15, 'c6'), (16, 'c10')):
            for var in range(3):
                add(f'H|1z|nom|{cn}|v{var}|{sn}', dict(RX_ONEZONE='1', **SENS[sn]), gains='L_oz.txt', prof=prof, var=var)
    # power scale (ownerkiln2) 3 zones nom, cone 04 and 6; one zone
    for px in ('0.7', '0.5', '0.25'):
        for sn in ('ct', 'none', 'shared'):
            for prof, cn in ((14, 'c04'), (15, 'c6')):
                add(f'P|3z|pwr{px}|{cn}|{sn}', dict(RX_PWR_X=px, **SENS[sn]), prof=prof, maxh=80)
        for sn in ('ct', 'none'):
            for prof, cn in ((14, 'c04'), (15, 'c6')):
                add(f'P|1z|pwr{px}|{cn}|{sn}', dict(RX_PWR_X=px, RX_ONEZONE='1', **SENS[sn]), gains='L_oz.txt', prof=prof, maxh=80)
    # small and large kilns (variant 0), cone 04 / 6
    for nm, x in (('small', '0.4'), ('large', '2.0')):
        for sn in ('ct', 'none'):
            for prof, cn in ((14, 'c04'), (15, 'c6')):
                add(f'S|{nm}|{cn}|{sn}', dict(RX_VARIANT='0', RX_CTOT_X=x, RX_LOSS_X=x, RX_PWR_X=x, RX_KILN_MAX=None, **SENS[sn]), gains='R0.txt', prof=prof, maxh=80)
    # ramps: 98 no candle 150 C/h, 97 300 C/h; nom 3z and 1z
    for prof in (98, 97):
        for sn in ('ct', 'none'):
            add(f'R|3z|nom|p{prof}|{sn}', dict(**SENS[sn]), gains='L97.txt', prof=prof)
            add(f'R|1z|nom|p{prof}|{sn}', dict(RX_ONEZONE='1', **SENS[sn]), gains='L_oz.txt', prof=prof) if False else None
    # faults, 3z nom cone 04
    inj = {'start': {'RX_FAULT': 'dead', 'RX_FAULT_T': '120'}, '600C': {'RX_FAULT': 'dead', 'RX_FAULT_AT': '600'}, 'hold': {'RX_FAULT': 'dead', 'RX_FAULT_HOLD': '1'},
           'pulled': {'RX_FAULT': 'pulled', 'RX_FAULT_AT': '600'}, 'slid': {'RX_FAULT': 'slide', 'RX_FAULT_AT': '600'}, 'frozen': {'RX_FAULT': 'frozen', 'RX_FAULT_AT': '600'},
           'weld': {'RX_FAULT': 'weld', 'RX_FAULT_AT': '600'}, 'weak50': {'RX_FAULT': 'weak', 'RX_FAULT_FRAC': '0.5', 'RX_FAULT_T': '120'}, 'weak25': {'RX_FAULT': 'weak', 'RX_FAULT_FRAC': '0.25', 'RX_FAULT_T': '120'},
           'dead_c6_600': {'RX_FAULT': 'dead', 'RX_FAULT_AT': '600'}, 'frozen_hold': {'RX_FAULT': 'frozen', 'RX_FAULT_HOLD': '1'}}
    for sn, se in SENS.items():
        for nm, fe in inj.items():
            prof = 15 if nm == 'dead_c6_600' else 14
            add(f'F|3z|{nm}|{sn}', dict(**fe, **se), prof=prof)
    for sn in ('ct', 'none'):
        for nm in ('start', '600C', 'hold', 'pulled', 'slid', 'frozen', 'weak50', 'weak25'):
            fe = dict(inj[nm]); fe['RX_FAULT_ZONE'] = '0'
            add(f'F|1z|{nm}|{sn}', dict(RX_ONEZONE='1', **fe, **SENS[sn]), gains='L_oz.txt', prof=14)
    return R
def expand(cands):
    R = []
    for c in cands:
        for r in base_rows():
            r = dict(r); r['env'] = dict(r['env'], **CANDS[c]); r['tag'] = c + '|' + r['tag']; R.append(r)
    return R
if __name__ == '__main__':
    cands = sys.argv[2].split(',')
    R = expand(cands); json.dump(R, open(sys.argv[1], 'w')); print(len(R))

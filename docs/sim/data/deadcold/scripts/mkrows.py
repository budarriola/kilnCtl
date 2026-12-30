import json, sys
CT = {'ct': {}, 'shared': {'DC_CTSHARED': '1'}, 'none': {'RX_NOCT': '1'}}
def fault_rows():
    R = []
    def add(tag, env, **k): R.append(dict(tag=tag, env=env, **k))
    inj = {'start': {'RX_FAULT_T': '120'}, '600C': {'RX_FAULT_AT': '600'}, 'hold': {'RX_FAULT_HOLD': '1'}}
    for ctm, ce in CT.items():
        for wh, we in inj.items():
            add(f'3z|dead|{wh}|{ctm}', dict(RX_FAULT='dead', **we, **ce))
        add(f'3z|dead|start|hot200|{ctm}', dict(RX_FAULT='dead', RX_FAULT_T='120', RX_START_C='200', **ce))
        add(f'3z|dead|start|hot200_600C_{ctm}', dict(RX_FAULT='dead', RX_FAULT_AT='600', RX_START_C='200', **ce)) if False else None
        for fr in ('0.5', '0.25'):
            add(f'3z|weak{fr}|start|{ctm}', dict(RX_FAULT='weak', RX_FAULT_FRAC=fr, RX_FAULT_T='120', **ce))
        add(f'3z|weak0.5|hot200|{ctm}', dict(RX_FAULT='weak', RX_FAULT_FRAC='0.5', RX_FAULT_T='120', RX_START_C='200', **ce))
        # one zone
        for wh, we in (('start', {'RX_FAULT_T': '120'}), ('600C', {'RX_FAULT_AT': '600'})):
            if ctm == 'shared': continue
            add(f'1z|dead|{wh}|{ctm}', dict(RX_FAULT='dead', RX_FAULT_ZONE='0', RX_ONEZONE='1', **we, **ce), gains='L_oz.txt')
        for fr in ('0.5', '0.25'):
            if ctm == 'shared': continue
            add(f'1z|weak{fr}|start|{ctm}', dict(RX_FAULT='weak', RX_FAULT_FRAC=fr, RX_FAULT_ZONE='0', RX_ONEZONE='1', RX_FAULT_T='120', **ce), gains='L_oz.txt')
    return R
def healthy_rows():
    R = []
    for ctm, ce in CT.items():
        if ctm == 'shared': continue
        for br in ('low', 'nom', 'high', 'asrun'):
            for prof in (14, 15):
                for var in range(0, 3 if br == 'asrun' else 4):
                    R.append(dict(tag=f'H|3z|{br}|p{prof}|v{var}|{ctm}', env=dict(**ce), bracket=br, prof=prof, var=var))
        for prof in (14, 15):
            for var in range(3):
                R.append(dict(tag=f'H|1z|nom|p{prof}|v{var}|{ctm}', env=dict(RX_ONEZONE='1', **ce), gains='L_oz.txt', prof=prof, var=var))
    return R
json.dump(fault_rows(), open('rows_fault.json', 'w')); json.dump(healthy_rows(), open('rows_healthy.json', 'w'))
print(len(fault_rows()), len(healthy_rows()))

import subprocess, os, re, sys, tempfile, shutil
G='gains'
OK=dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
PL={'ok2':(dict(OK,RX_VARIANT='4'),'L.txt'),'ok3L':(dict(OK,RX_VARIANT='5'),'L.txt'),'oz':(dict(OK,RX_VARIANT='5',RX_ONEZONE='1'),'L_oz.txt'),
    'large':(dict(RX_PRESET='size_6h_3z',RX_MAX_H='40'),'at_large.txt'),'small':(dict(RX_PRESET='size_90min_3z',RX_MAX_H='24'),'at_small.txt')}
def run(exe,plant,prof):
    env,gf=PL[plant]; e=dict(os.environ,RX_QUIET='1',RX_PROF=str(prof),RX_FILE=os.path.abspath(os.path.join(G,gf)))
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_VARIANT','RX_PRESET','RX_ONEZONE'): e.pop(k)
    e.update(env)
    cwd=tempfile.mkdtemp()
    try: t=subprocess.run([os.path.abspath(exe)],env=e,cwd=cwd,capture_output=True,text=True,errors='replace',timeout=3000).stdout
    finally: shutil.rmtree(cwd,ignore_errors=True)
    return re.sub(r'wall [\d.]+ s','wall X s',t)
bad=0
for plant in PL:
    for prof in (14,15,16):
        a=run('bin/base.exe',plant,prof); b=run('bin/new2.exe',plant,prof)
        print(plant,prof,'IDENTICAL' if a==b else 'DIFF',len(a),flush=True); bad+= a!=b
print('diff rows',bad)

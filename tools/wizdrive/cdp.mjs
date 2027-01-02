import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
// L11: kill every process of this run, then remove its profile folder (retried: Edge lets go of the cache a moment late).
// Edge leaves some cache folders that only the system may delete; give this user full rights first, then remove (the folder is this tool's own).
function forceRemove(dir) {
  try { fs.rmSync(dir, { recursive: true, force: true }); return true; } catch {}
  spawnSync('icacls', [dir, '/grant', (process.env.USERNAME || 'Users') + ':(OI)(CI)F', '/T', '/C'], { stdio: 'ignore' });
  try { fs.rmSync(dir, { recursive: true, force: true }); return true; } catch { return false; }
}
function killAndClean(tag, prof, pid) {
  // the quick way first: this browser's own process tree. The search by command line takes half a minute on a busy PC.
  if (pid) spawnSync('taskkill', ['/T', '/F', '/PID', String(pid)], { stdio: 'ignore' });
  for (let i = 0; i < 5; i++) {
    if (forceRemove(prof)) return;
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 300);
  }
  spawnSync('powershell', ['-NoProfile', '-Command', "Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*" + tag + "*' } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }"]);
  for (let i = 0; i < 10; i++) {
    if (forceRemove(prof)) return;
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 300);
  }
}
export async function launch(port = 9333) {
  const prof = (process.env.TEMP || '/tmp').replace(/\\/g, '/') + '/wizdrive_edgeprof_' + Date.now() + '_' + port;
  const p = spawn('C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
    ['--headless=new', `--remote-debugging-port=${port}`, '--remote-debugging-address=127.0.0.1', `--user-data-dir=${prof}`, '--no-first-run', '--disable-gpu', 'about:blank'], { stdio: 'ignore' });
  let ws;
  for (let i = 0; i < 120; i++) { // up to 60 s: a busy PC can need more than 30 s
    try {
      const l = await (await fetch(`http://127.0.0.1:${port}/json`)).json();
      const pg = l.find(x => x.type === 'page');
      if (pg) { ws = pg.webSocketDebuggerUrl; break; }
    } catch {}
    await new Promise(r => setTimeout(r, 500));
  }
  if (!ws) { killAndClean(prof.split('/').pop(), prof, p.pid); throw new Error('Edge did not answer on port ' + port); }
  const sock = new WebSocket(ws);
  await new Promise(r => sock.onopen = r);
  let id = 0; const pend = new Map(); const events = []; const dialogs = [];
  const send = (method, params = {}) => new Promise(r => { const i = ++id; pend.set(i, r); sock.send(JSON.stringify({ id: i, method, params })); });
  sock.onmessage = m => {
    const d = JSON.parse(m.data);
    if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); return; }
    events.push(d);
    if (d.method === 'Page.javascriptDialogOpening') { dialogs.push(d.params.message || d.params.type); send('Page.handleJavaScriptDialog', { accept: true }); }
  };
  await send('Runtime.enable'); await send('Page.enable');
  const ev = async (expr) => { const r = await send('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true }); return r.result?.result?.value ?? r.result?.exceptionDetails?.text; };
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  const tag = prof.split('/').pop();
  const close = () => {
    try { sock.close(); } catch {}
    killAndClean(tag, prof, p.pid);
  };
  return { send, ev, sleep, events, dialogs, close };
}
// Remove the Edge profile folders of earlier walks (their folders stay behind when a run was interrupted). Only folders older
// than 15 minutes: the walks run side by side, and a younger one can belong to a browser that is still in use.
export function killAllEdgeProfiles() {
  const tmp = process.env.TEMP || '/tmp';
  let left = 0;
  for (const n of fs.readdirSync(tmp)) {
    if (!n.startsWith('wizdrive_edgeprof_')) continue;
    if (!(Date.now() - Number(n.split('_')[2]) > 15 * 60000)) continue;
    if (!forceRemove(tmp + '/' + n)) left++;
  }
  return left;
}

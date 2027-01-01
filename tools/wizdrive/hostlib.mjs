// Shared helpers for the node drives: start the loopback host front (127.0.0.1 only) on a free port with a fresh settings
// directory, talk to it with a cookie jar, and a real RFC 6238 TOTP (HMAC-SHA1 from node:crypto, independent of the board's own).
import { spawn } from 'node:child_process';
import net from 'node:net';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
const root = path.resolve(new URL('.', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1'), '../..');
export const webDir = path.join(root, 'firmware/KilnFW/App/drivers/http');
export async function freePort() {
  return new Promise((res) => { const s = net.createServer().listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
}
export async function startHost(exe, extra = []) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'wizdrive_cfg_'));
  const port = await freePort();
  const p = spawn(exe, [dir, String(port), webDir, ...extra], { stdio: ['ignore', 'pipe', 'pipe'] });
  let log = '';
  p.stdout.on('data', (d) => { log += d; }); p.stderr.on('data', (d) => { log += d; });
  for (let i = 0; i < 100 && !/ready/.test(log); i++) await new Promise((r) => setTimeout(r, 100));
  if (!/ready/.test(log)) { p.kill(); throw new Error('host did not start: ' + log.slice(0, 300)); }
  const base = `http://127.0.0.1:${port}`;
  const h = { base, dir, log: () => log, jar: {}, ip: '127.0.0.1' };
  h.req = async (method, url, form, opts = {}) => {
    const headers = { 'X-Test-IP': opts.ip || h.ip };
    const jar = opts.jar || h.jar;
    const ck = Object.entries(jar).map(([k, v]) => k + '=' + v).join('; ');
    if (ck) headers.Cookie = ck;
    let body;
    if (form !== undefined) { body = typeof form === 'string' ? form : new URLSearchParams(form).toString(); headers['Content-Type'] = 'application/x-www-form-urlencoded'; }
    const r = await fetch(base + url, { method, headers, body });
    const sc = r.headers.getSetCookie ? r.headers.getSetCookie() : [];
    sc.forEach((c) => { const [kv] = c.split(';'); const i = kv.indexOf('='); const k = kv.slice(0, i), v = kv.slice(i + 1); if (v === '' || /Max-Age=0/i.test(c)) delete jar[k]; else jar[k] = v; });
    const text = await r.text();
    let json; try { json = JSON.parse(text); } catch { json = undefined; }
    return { status: r.status, text, json };
  };
  h.get = (u, o) => h.req('GET', u, undefined, o);
  h.post = (u, f, o) => h.req('POST', u, f, o);
  h.advance = (s) => h.get('/__advance?ms=' + Math.round(s * 1000));
  h.stop = () => { try { p.kill(); } catch {} try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} };
  return h;
}
export function base32decode(s) {
  const a = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567'; let bits = 0, v = 0; const out = [];
  for (const c of s.replace(/=+$/, '').toUpperCase()) { v = (v << 5) | a.indexOf(c); bits += 5; if (bits >= 8) { out.push((v >>> (bits - 8)) & 255); bits -= 8; } }
  return Buffer.from(out);
}
export function totp(secret, epochSeconds, offsetSteps = 0) {
  const ctr = Math.floor(epochSeconds / 30) + offsetSteps;
  const b = Buffer.alloc(8); b.writeBigUInt64BE(BigInt(ctr));
  const h = crypto.createHmac('sha1', secret).update(b).digest();
  const o = h[19] & 15;
  const n = ((h[o] & 0x7f) << 24 | h[o + 1] << 16 | h[o + 2] << 8 | h[o + 3]) % 1000000;
  return String(n).padStart(6, '0');
}
let fails = 0;
export const check = (c, m) => { if (!c) { fails++; console.log('FAIL: ' + m); } else console.log('ok: ' + m); };
export const failCount = () => fails;

// a drive that hangs (a refused save that never answers) must fail, not wait for the caller's timeout
let driveTimer;
export const driveLimit = (s) => {
  clearTimeout(driveTimer);
  driveTimer = setTimeout(() => { console.log('FAIL: drive timeout after ' + s + ' s'); process.exit(1); }, s * 1000);
  driveTimer.unref();
};
driveLimit(90);

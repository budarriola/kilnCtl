// WIZ2-R2 M1 in a real browser (Edge headless): the REAL timings page (safety_config_page.html + app.js) against stubbed answers, every POST recorded.
// A number that reads two ways ("60,000" in the PC link silence box) must never be left out of a save that then says "Saved":
// the field returns to its earlier value (or stays empty), the note stays, and a save with the field empty-and-noted is refused.
// Usage: node page_save_guard.mjs   (skips with exit 0 and a note if Edge is not installed)
import fs from 'node:fs';
import http from 'node:http';
import { launch } from './cdp.mjs';
const edge = 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe';
if (!fs.existsSync(edge)) { console.log('SKIP: Edge not installed'); process.exit(0); }
const here = new URL('.', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1');
const web = here + '../../firmware/KilnFW/App/drivers/http/';
const posts = [];
const zonesJson = JSON.stringify({ thermo_count: 1, relay_count: 4, max_simultaneous_relays: 0, generation: 1, pc_link_abort_silence_ms: 30000,
  timing_profiles: [{ index: 0, name: 'Default' }], zones: [{ name: 'Z1', timing_profile: 0, thermo_mask: 1, relay_mask: 1, control_mode: 2, zone_type: 0 }], relay_names: [] });
const srv = http.createServer((q, r) => {
  const u = q.url.split('?')[0];
  if (q.method === 'POST') { let b = ''; q.on('data', (d) => { b += d; }); q.on('end', () => { posts.push(u + ' ' + b); r.setHeader('content-type', 'application/json'); r.end('{"ok":true}'); }); return; }
  if (u === '/settings/safety' || u === '/') { r.setHeader('content-type', 'text/html'); r.end(fs.readFileSync(web + 'safety_config_page.html')); return; }
  if (u === '/api/zones') { r.setHeader('content-type', 'application/json'); r.end(zonesJson); return; }
  const f = web + u.slice(1);
  if (/^\/(app\.js|nav\.js|theme\.css|commissioning_shared\.js)$/.test(u) && fs.existsSync(f)) { r.setHeader('content-type', u.endsWith('.js') ? 'text/javascript' : 'text/css'); r.end(fs.readFileSync(f)); return; }
  r.setHeader('content-type', 'application/json'); r.end('{}');
}).listen(0, '127.0.0.1');
await new Promise((r) => srv.on('listening', r));
const url = `http://127.0.0.1:${srv.address().port}/settings/safety`;
const b = await launch(9335);
let fails = 0;
const ok = (c, m) => { if (!c) { fails++; console.log('FAIL: ' + m); } else console.log('ok: ' + m); };
await b.send('Page.navigate', { url }); await b.sleep(2500);
const val = () => b.ev(`document.getElementById('pcLink').value`);
const type = async (s) => { for (const c of s) await b.send('Input.insertText', { text: c }); };
const focus = () => b.ev(`(function(){var n=document.getElementById('pcLink');n.focus();n.select();})()`);
const leave = async () => { await b.ev(`document.getElementById('pcLink').blur()`); await b.sleep(150); };
const note = () => b.ev(`(function(){var n=document.getElementById('pcLink').nextElementSibling;return n&&n.className==='kc-comma-note'?n.textContent:''})()`);
const save = async () => { await b.ev(`document.getElementById('save').click()`); await b.sleep(500); };
const msg = () => b.ev(`document.getElementById('msg').textContent`);
ok((await b.ev(`typeof window.kcNumberComma.pendingText`)) === 'function', 'the page loaded app.js with the pending helper');
// no earlier value: empty box, then "60,000"
await b.ev(`document.getElementById('pcLink').value=''`);
await focus(); await type('60,000'); await leave();
ok((await val()) === '' && /read two ways/.test(await note()), 'typed "60,000" leaves the empty box empty with the note (' + JSON.stringify(await val()) + ')');
posts.length = 0; await save();
ok(posts.length === 0 && /Not saved/.test(await msg()), 'Save is refused with a sentence naming the field (' + (await msg()).slice(0, 80) + ', posts ' + posts.length + ')');
// an earlier value: the field returns to it, the message stays, and the save sends that value, not a guess
await b.ev(`document.getElementById('pcLink').value='45000'`);
await focus(); await type('60,000'); await leave();
ok((await val()) === '45000' && /Not changed\. Write 60000 or 60\./.test(await note()), 'with 45000 entered, "60,000" returns to 45000 and says "Not changed. Write 60000 or 60." (' + (await val()) + ' ' + (await note()) + ')');
posts.length = 0; await save();
console.log('INFO msg: ' + await msg());
ok(posts.length >= 1 && /pc_link_abort_silence_ms=45000/.test(posts[0]), 'the save sends the value that stands (45000), not 60 or 60000 (' + (posts[0] || '').slice(-120) + ')');
// a plain 60000 is accepted
await focus(); await type('60000'); await leave();
posts.length = 0; await save();
ok(posts.length >= 1 && /pc_link_abort_silence_ms=60000/.test(posts[0]) && (await note()) === '', 'typed 60000 is sent as 60000');
b.close(); srv.close();
if (fails) { console.log(fails + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

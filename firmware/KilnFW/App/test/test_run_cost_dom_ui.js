/* Node-only fake-DOM test of main_page.html's firing-cost card (docs/ENERGY_RATES.md, COST package d1): card states (none, running with estimate, ended, no
 * schedule, failed fetch), the fetch cadence (/api/rates once, /api/run_energy at most once per 30 s, rates again after an error). The page's real script
 * block (from "Firing cost card (COST d1)" to "function pollExec") runs VERBATIM against a small fake DOM and fake fetch.
 * Run: node firmware/KilnFW/App/test/test_run_cost_dom_ui.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const read = (f) => fs.readFileSync(resolveDriverFile(DIR, f), 'utf8');
let passed = 0, failed = 0;
function assert(cond, label) { if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const flush = async () => { for (let i = 0; i < 30; i++) await new Promise((r) => setImmediate(r)); };
const resp = (status, obj) => ({ ok: status >= 200 && status < 300, status, json: () => Promise.resolve(obj) });

const html = read('main_page.html');
const m = html.match(/\/\/ -- Firing cost card \(COST d1\)[\s\S]*?(?=function pollExec)/);
assert(!!m, 'the cost card script block is in main_page.html');
// Owner 2026-12-25: the card sits below the zone cards (#channels) and above the clock footer.
assert(html.indexOf('<div id="channels">') >= 0 && html.indexOf('<div id="channels">') < html.indexOf('<div id="costCard"') && html.indexOf('<div id="costCard"') < html.indexOf('<div id="wallClockFooter"'), 'the cost card is below the zone cards');
assert(/<div id="costCard" class="card" hidden>/.test(html) && /href="\/settings\/rates"/.test(html), 'the card markup and the rates link are in the page');
const app = read('app.js');
const win = {};
for (const b of ['KCDUR', 'KCRATE', 'KCCOST']) new Function('window', app.match(new RegExp(b + '_BEGIN([\\s\\S]*?)' + b + '_END'))[1])(win);
win.kcEscapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');

const FLAT = { v: 1, currency: '$', default_price: 3000, price_unit: 0.0001, entries: [] };
async function boot(o) {
  const els = {};
  for (const id of ['costCard', 'costLines', 'costNote', 'costRatesLink']) els[id] = { hidden: true, innerHTML: '', textContent: '' };
  const calls = [];
  let nowMs = Date.parse('2026-12-21T20:00:00Z');
  const routes = o.routes;
  const sb = {
    window: win, document: { getElementById: (id) => els[id] }, console, Promise, JSON, Math, Number, Array, Object, String,
    Date: { now: () => nowMs },
    fetch: (url) => { calls.push(url); const f = routes[url]; return f ? Promise.resolve().then(() => f(calls.filter((c) => c === url).length)) : Promise.reject(new Error('no route')); },
    lastAutotuneStatus: null,
  };
  vm.createContext(sb);
  vm.runInContext(m[0], sb);
  const status = Object.assign({ time_tz: 'PST8PDT,M3.2.0,M11.1.0', time_synced: false, time_now_epoch: 0 }, o.status || {});
  return { els, calls, sb, setNow: (v) => { nowMs = v; }, tick: async (dtMs) => { nowMs += dtMs || 0; sb.costFromPoll(o.noStatus ? null : status, o.exec || null); await flush(); }, text: () => els.costLines.innerHTML.replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ').trim() };
}
const runBody = (o) => Object.assign({ v: 1, state: 'running', source: 'measured', measured_below_nameplate: false, bucket_s: 900, elapsed_s: 2000, ended_ago_s: 0, total_wh: 3100, overflow_wh: 0, buckets: [1000, 2000, 100] }, o);

(async () => {
  // running with a remaining-time estimate from the profile executor
  let p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: 1800 } });
  await p.tick(0);
  assert(p.els.costCard.hidden === false, 'card visible (no login needed: the page never gates it)');
  assert(p.text().startsWith('So far: 3.1 kWh, $0.93 (33 min) Estimated total: about $1.83 (rough) From the current sensors.'), 'running card: ' + p.text());
  assert(p.els.costRatesLink.hidden === true && p.els.costNote.hidden === true, 'running: source line, no link, no note');
  const before = p.calls.length;
  await p.tick(10000); await p.tick(10000);
  assert(p.calls.length === before, 'no new fetch inside 30 s (rates once, run_energy once)');
  await p.tick(15000);
  assert(p.calls.filter((c) => c === '/api/run_energy').length === 2 && p.calls.filter((c) => c === '/api/rates').length === 1, 'run_energy again after 30 s, rates still once');

  // H1: poll() hands each answer to costFromPoll before anything else, and the card follows the live remaining_s with no Start click
  assert(/var data = results\[0\], st = results\[1\];\s*costFromPoll\(data, st\);/.test(html), 'poll() calls costFromPoll(data, st) first');
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: 1800 } });
  await p.tick(0);
  assert(/Estimated total: about \$1\.83/.test(p.text()), 'estimate appears from the poll answer alone');
  p.sb.costFromPoll({ time_tz: '', time_synced: false }, { state: 'running', remaining_s: 3600 });
  assert(/Estimated total: about \$2\.73/.test(p.text()), 'a new remaining_s changes the estimate: ' + p.text());
  p.sb.costFromPoll({ time_tz: '', time_synced: false }, { state: 'idle', remaining_s: null });
  assert(!/Estimated total/.test(p.text()), 'an idle exec answer removes the estimate at once');
  // L1: failed exec polls keep the last good answer for 3 polls, the 4th clears it
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: 1800 } });
  await p.tick(0);
  for (let i = 0; i < 3; i++) p.sb.costFromPoll({ time_tz: '', time_synced: false }, null);
  assert(/Estimated total/.test(p.text()), 'three failed exec polls keep the estimate');
  p.sb.costFromPoll({ time_tz: '', time_synced: false }, null);
  assert(!/Estimated total/.test(p.text()), 'the 4th failed exec poll clears it');
  // L3: a second run_energy answer with different figures but the same remaining time changes the text
  let k = 0;
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({ state: 'ended', ended_ago_s: ++k === 1 ? 3600 : 3630, elapsed_s: 3600, total_wh: 4000, buckets: [1000, 1000, 1000, 1000] })) } });
  await p.tick(0);
  const t1 = p.text();
  await p.tick(31000);
  assert(p.text() !== t1 && /ended 1 h 1 min ago/.test(p.text()), 'a new run_energy answer redraws the card: ' + p.text());
  // L4: a null entry in /api/rates must not throw or stick the card; energy only, link shown
  p = await boot({ routes: { '/api/rates': () => resp(200, { v: 1, currency: '$', default_price: 3000, entries: [null] }), '/api/run_energy': () => resp(200, runBody({})) } });
  await p.tick(0);
  assert(/3\.1 kWh/.test(p.text()) && !/\$/.test(p.text()) && p.els.costRatesLink.hidden === false, 'malformed schedule: energy only, link: ' + p.text());
  // L4: an answer that makes the pricing throw shows "Cost not available." and a later good answer still redraws
  let q = 0;
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, ++q === 1 ? { state: 'running', get total_wh() { throw new Error('bad'); } } : runBody({})) } });
  await p.tick(0);
  assert(p.text() === 'Cost not available.', 'a throwing answer: not available, no crash');
  await p.tick(31000);
  assert(/So far: 3\.1 kWh/.test(p.text()), 'the card recovers on the next good answer');
  // M-a: nameplate_missing and zero energy show no money
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({ source: 'estimated', nameplate_missing: true, elapsed_s: 3600, total_wh: 0, buckets: [0, 0, 0, 0] })) }, exec: { state: 'running', remaining_s: 36000 } });
  await p.tick(0);
  assert(p.text() === 'So far: 0.0 kWh (1 h) Estimated from heater on-time and rated power.' && p.els.costNote.textContent === 'Element power is not set, so energy cannot be estimated.' && p.els.costRatesLink.hidden === true, 'nameplate_missing: no money, note, no link: ' + p.text());
  // L5: nothing before the first answer
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => new Promise(() => {}) } });
  await p.tick(0);
  assert(p.els.costCard.hidden === true && p.text() === '', 'before the first run_energy answer the card shows nothing');
  // L2: the kiln clock when synced: kiln says 4:08 PM PST (00:08Z), browser clock is far off; a 900 Wh bucket 3:53-4:08 splits 7/8
  p = await boot({ status: { time_synced: true, time_now_epoch: Date.parse('2026-12-22T00:08:00Z') / 1000 }, routes: { '/api/rates': () => resp(200, { v: 1, currency: '$', default_price: 3000, price_unit: 0.0001, entries: [{ months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6000 }] }), '/api/run_energy': () => resp(200, runBody({ elapsed_s: 900, total_wh: 900, buckets: [900] })) } });
  await p.tick(0);
  assert(/\$0\.41 /.test(p.text()), 'synced: priced on the kiln clock: ' + p.text());
  p = await boot({ status: { time_synced: false }, routes: { '/api/rates': () => resp(200, { v: 1, currency: '$', default_price: 3000, price_unit: 0.0001, entries: [{ months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6000 }] }), '/api/run_energy': () => resp(200, runBody({ elapsed_s: 900, total_wh: 900, buckets: [900] })) } });
  p.setNow(Date.parse('2026-12-22T00:08:00Z'));
  await p.tick(0);
  assert(/\$0\.41 /.test(p.text()), 'not synced: priced on the browser clock: ' + p.text());
  // L3: the pricing is not recomputed on a repeat tick with the same inputs
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) } });
  await p.tick(0);
  let hits = 0; const orig = p.sb.window.kcRunCost; p.sb.window.kcRunCost = function () { hits++; return orig.apply(this, arguments); };
  await p.tick(2000); await p.tick(2000);
  p.sb.window.kcRunCost = orig;
  assert(hits === 0, 'same inputs: no recomputation');
  // running without any remaining time estimate: no total line
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: null } });
  await p.tick(0);
  assert(!/Estimated total/.test(p.text()), 'no remaining-time estimate: no total line');

  // below-nameplate note: early run hides it, later run shows it
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({ elapsed_s: 300, measured_below_nameplate: true, buckets: [100] })) } });
  await p.tick(0);
  assert(p.els.costNote.hidden === true, 'note hidden in the first 15 minutes');
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({ measured_below_nameplate: true })) } });
  await p.tick(0);
  assert(p.els.costNote.hidden === false && /well below the rated power/.test(p.els.costNote.textContent), 'note shown after 15 minutes');

  // ended
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({ state: 'ended', ended_ago_s: 7200, elapsed_s: 3600, total_wh: 4000, buckets: [1000, 1000, 1000, 1000] })) } });
  await p.tick(0);
  assert(/Last run: 4\.0 kWh, \$1\.20, ended 2 h ago \(ran 1 h\)/.test(p.text()), 'ended card: ' + p.text());

  // none
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, { v: 1, state: 'none', buckets: [] }) } });
  await p.tick(0);
  assert(p.text() === 'No firing recorded since the controller started.' && p.els.costRatesLink.hidden === true, 'none card: ' + p.text());

  // no schedule readable: energy only plus the link, never a $ figure; the rates fetch is retried
  p = await boot({ routes: { '/api/rates': () => resp(500, {}), '/api/run_energy': () => resp(200, runBody({})) } });
  await p.tick(0);
  assert(/3\.1 kWh/.test(p.text()) && !/\$/.test(p.text()) && p.els.costRatesLink.hidden === false, 'no schedule: energy only, link shown: ' + p.text());
  await p.tick(1000);
  assert(p.calls.filter((c) => c === '/api/rates').length === 1, 'a failed rates fetch is not retried within 30 s');
  await p.tick(31000);
  assert(p.calls.filter((c) => c === '/api/rates').length === 2, 'rates fetched again after an error');

  // run_energy fails: cost not available, no throw
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(503, {}) } });
  await p.tick(0);
  assert(p.text() === 'Cost not available.' && p.els.costCard.hidden === false, 'failed run_energy: "Cost not available."');
  let n = 0;
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => (++n === 1 ? resp(200, runBody({})) : resp(503, {})) } });
  await p.tick(0);
  assert(/So far/.test(p.text()), 'first fetch ok');
  await p.tick(31000);
  assert(p.text() === 'Cost not available.', 'a later failed fetch replaces the old figures with "Cost not available."');
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT) } });
  await p.tick(0);
  assert(p.text() === 'Cost not available.', 'network failure: "Cost not available."');

  console.log('\n' + passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

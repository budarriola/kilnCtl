/* Node-only fake-DOM test of main_page.html's firing-cost card (docs/ENERGY_RATES.md, COST package d1): card states (none, running with estimate, ended, no
 * schedule, failed fetch), the fetch cadence (/api/rates once, /api/run_energy at most once per 30 s, rates again after an error). The page's real script
 * block (from "Firing cost card (COST d1)" to "var lastExecForCost") runs VERBATIM against a small fake DOM and fake fetch.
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
const m = html.match(/\/\/ -- Firing cost card \(COST d1\)[\s\S]*?(?=var lastExecForCost)/);
assert(!!m, 'the cost card script block is in main_page.html');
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
    lastExecForCost: o.exec || null, lastAutotuneStatus: null,
  };
  vm.createContext(sb);
  vm.runInContext(m[0], sb);
  return { els, calls, sb, tick: async (dtMs) => { nowMs += dtMs || 0; sb.pollCost(); await flush(); }, text: () => els.costLines.innerHTML.replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ').trim() };
}
const runBody = (o) => Object.assign({ v: 1, state: 'running', source: 'measured', measured_below_nameplate: false, bucket_s: 900, elapsed_s: 2000, ended_ago_s: 0, total_wh: 3100, overflow_wh: 0, buckets: [1000, 2000, 100] }, o);

(async () => {
  // running with a remaining-time estimate from the profile executor
  let p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: 1800 } });
  await p.tick(0);
  assert(p.els.costCard.hidden === false, 'card visible (no login needed: the page never gates it)');
  assert(/So far: 3\.1 kWh, \$0\.93 \(running 33 min\) Total at the end: about \$1\.83 \(rough estimate/.test(p.text()), 'running card: ' + p.text());
  assert(/from the current sensors/.test(p.text()) && p.els.costRatesLink.hidden === true && p.els.costNote.hidden === true, 'running: source line, no link, no note');
  const before = p.calls.length;
  await p.tick(10000); await p.tick(10000);
  assert(p.calls.length === before, 'no new fetch inside 30 s (rates once, run_energy once)');
  await p.tick(15000);
  assert(p.calls.filter((c) => c === '/api/run_energy').length === 2 && p.calls.filter((c) => c === '/api/rates').length === 1, 'run_energy again after 30 s, rates still once');

  // running without any remaining time estimate: no total line
  p = await boot({ routes: { '/api/rates': () => resp(200, FLAT), '/api/run_energy': () => resp(200, runBody({})) }, exec: { state: 'running', remaining_s: null } });
  await p.tick(0);
  assert(!/Total at the end/.test(p.text()), 'no remaining-time estimate: no total line');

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

/* Node-only test for the dashboard firing-cost arithmetic (docs/ENERGY_RATES.md, COST package d1): app.js's kcTzWall, kcCostSegments, kcRunCost and
 * kcRunCostText (the KCCOST block, extracted VERBATIM), plus kcClock12 and kcDur. Run under a daylight-saving browser zone so the browser-zone path
 * (kcRateSegments) and the device-zone path (a POSIX TZ string) are both exercised.
 * Run: node firmware/KilnFW/App/test/test_run_cost_ui.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
if (!process.env.KC_COST_TZ) {
  const { spawnSync } = require('child_process');
  const r = spawnSync(process.execPath, [__filename], { env: Object.assign({}, process.env, { TZ: 'America/Los_Angeles', KC_COST_TZ: '1' }), encoding: 'utf8' });
  process.stdout.write(String(r.stdout || '') + String(r.stderr || ''));
  process.exit(r.status === 0 ? 0 : 1);
}
const DIR = resolveDriversDir(__dirname);
const app = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
let passed = 0, failed = 0;
function assert(cond, label) { if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const near = (a, b, label) => assert(a !== null && Math.abs(a - b) < 0.0005, label + ' (got ' + a + ', want ' + b + ')');
const win = {};
for (const b of ['KCDUR', 'KCRATE', 'KCCOST']) new Function('window', app.match(new RegExp(b + '_BEGIN([\\s\\S]*?)' + b + '_END'))[1])(win);

const LA = 'PST8PDT,M3.2.0,M11.1.0', EST = 'EST5EDT,M3.2.0,M11.1.0';
const D = (iso) => Date.parse(iso);
// price 0.30 default, 0.60 from 4 PM to 9 PM every day (units of 0.0001)
const peak = { v: 1, currency: '$', default_price: 3000, price_unit: 0.0001, entries: [{ months: 4095, days: 127, start_min: 960, end_min: 1260, price: 6000 }] };
const run = (o) => Object.assign({ v: 1, state: 'ended', source: 'measured', measured_below_nameplate: false, bucket_s: 900, elapsed_s: 900, ended_ago_s: 0, total_wh: 900, overflow_wh: 0, buckets: [900] }, o);

// straddled bucket: 3:53 PM to 4:08 PM PST on Mon 2026-12-21 (00:08Z next day), 7 min at 0.30 and 8 min at 0.60
const now1 = D('2026-12-22T00:08:00Z');
let r = win.kcRunCost(run({}), peak, now1, null, LA);
near(r.cost, 0.42 * 0.3 + 0.48 * 0.6, 'straddled bucket is split by time at the rate change (device zone)');
r = win.kcRunCost(run({}), peak, now1, null, '');
near(r.cost, 0.42 * 0.3 + 0.48 * 0.6, 'straddled bucket split, browser zone (kcRateSegments path)');
r = win.kcRunCost(run({}), peak, now1, null, EST);
near(r.cost, 0.9 * 0.6, 'the device zone decides: the same instant is 7:08 PM in New York, all peak');

// season boundary: Oct 31 11:53 PM to Nov 1 12:08 AM PDT; summer (Jun-Oct, mask 992) 0.60, winter 0.30
const season = { v: 1, currency: '$', default_price: 3000, price_unit: 0.0001, entries: [{ months: 992, days: 127, start_min: 0, end_min: 1440, price: 6000 }] };
r = win.kcRunCost(run({}), season, D('2026-11-01T07:08:00Z'), null, LA);
near(r.cost, 0.42 * 0.6 + 0.48 * 0.3, 'season boundary at midnight splits the bucket (device zone)');
r = win.kcRunCost(run({}), season, D('2026-11-01T07:08:00Z'), null, '');
near(r.cost, 0.42 * 0.6 + 0.48 * 0.3, 'season boundary at midnight splits the bucket (browser zone)');

// no schedule: energy only, link, never a dollar figure
r = win.kcRunCost(run({}), null, now1, null, LA);
assert(r.cost === null && r.hasRates === false && Math.abs(r.kwh - 0.9) < 1e-9, 'no schedule: cost null, energy kept');
let t = win.kcRunCostText(r);
assert(t.link === true && !/\$/.test(t.lines.join(' ')) && /0\.9 kWh/.test(t.lines[0]), 'no schedule: energy only, link shown, no currency figure');
// schedule with price 0 where it applies: not set, no $0.00
r = win.kcRunCost(run({}), { v: 1, currency: '$', default_price: 0, entries: [] }, now1, null, LA);
t = win.kcRunCostText(r);
assert(r.cost === null && t.link === true && !/\$0\.00/.test(t.lines.join(' ')), 'empty schedule (price 0): no cost, never $0.00');

// ended run
const flat = { v: 1, currency: 'EUR ', default_price: 3000, price_unit: 0.0001, entries: [] };
r = win.kcRunCost(run({ elapsed_s: 3600, ended_ago_s: 7200, total_wh: 4000, buckets: [1000, 1000, 1000, 1000] }), flat, now1, null, LA);
near(r.cost, 1.2, 'ended run priced');
t = win.kcRunCostText(r);
assert(t.lines[0] === 'Last run: 4.0 kWh, EUR 1.20, ended 2 h ago (ran 1 h)', 'ended text: ' + t.lines[0]);
assert(t.link === false && r.estTotal === null, 'ended run: no link, no estimate');
// the run interval of an ended run is (now - ended_ago - elapsed, now - ended_ago): 3 h ago to 2 h ago, peak 4-9 PM
r = win.kcRunCost(run({ elapsed_s: 900, ended_ago_s: 3600, total_wh: 1000, buckets: [1000] }), peak, D('2026-12-22T01:08:00Z'), null, LA);
near(r.cost, (7 / 15) * 0.3 + (8 / 15) * 0.6, 'ended run is placed ended_ago_s before now (bucket 3:53 PM - 4:08 PM)');

// estimate: fewer than two complete buckets -> run average; two complete -> mean of the last two complete
r = win.kcRunCost(run({ state: 'running', elapsed_s: 1200, total_wh: 1500, buckets: [1000, 500] }), flat, now1, 3600, LA);
near(r.estTotal, 0.45 + 4.5 * 0.3, 'fewer than two complete buckets: run average power');
r = win.kcRunCost(run({ state: 'running', elapsed_s: 2000, total_wh: 3100, buckets: [1000, 2000, 100] }), flat, now1, 1800, LA);
near(r.estTotal, 3.1 * 0.3 + 3.0 * 0.3, 'two complete buckets: average of the last two complete buckets');
// LEFTOVERS-2: in a relay/vent/fan step the last buckets are mostly heat-off: the run's average power prices the rest, not the last two buckets
r = win.kcRunCost(run({ state: 'running', elapsed_s: 2000, total_wh: 3100, buckets: [1000, 2000, 100] }), flat, now1, 1800, LA, true);
near(r.estTotal, (3.1 + 3100 * 1800 / 2000 / 1000) * 0.3, 'in a relay step: average power of the whole run');
r = win.kcRunCost(run({ state: 'running', elapsed_s: 2000, total_wh: 3100, buckets: [1000, 2000, 100] }), flat, now1, null, LA);
assert(r.estTotal === null, 'no remaining-time estimate: no estimated total');
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 2000, total_wh: 3100, buckets: [1000, 2000, 100] }), flat, now1, 1800, LA));
assert(t.lines[1] === 'Estimated total: about EUR 1.83 (rough)', 'estimate line: ' + t.lines[1]);
// estimate priced at the future clock times: now 3:00 PM, 2 h left at constant 1 kW -> 1 h at 0.30 then 1 h at 0.60
r = win.kcRunCost(run({ state: 'running', elapsed_s: 3600, total_wh: 1000, buckets: [250, 250, 250, 250] }), peak, D('2026-12-21T23:00:00Z'), 7200, LA);
near(r.estTotal, 1.0 * 0.3 + 1 * 0.3 + 1 * 0.6, 'estimate is priced at the future clock times');

// below-nameplate note hidden in the first 15 minutes of a run
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 600, measured_below_nameplate: true, total_wh: 100, buckets: [100] }), flat, now1, null, LA));
assert(t.note === '', 'below-nameplate note hidden before 15 minutes');
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 1000, measured_below_nameplate: true, total_wh: 100, buckets: [100, 0] }), flat, now1, null, LA));
assert(/well below the rated power/.test(t.note), 'below-nameplate note shown after 15 minutes');
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 1000, measured_below_nameplate: false, total_wh: 100, buckets: [100, 0] }), flat, now1, null, LA));
assert(t.note === '', 'no flag, no note');

// durations and clock
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 54000, total_wh: 1000, buckets: [] }), flat, now1, null, LA));
assert(/\(15 h\)/.test(t.lines[0]) && !/900 min/.test(t.lines[0]), 'a 15 h run reads "15 h", never minutes only: ' + t.lines[0]);
t = win.kcRunCostText(win.kcRunCost(run({ state: 'running', elapsed_s: 48240, total_wh: 1000, buckets: [] }), flat, now1, null, LA));
assert(/\(13 h 24 min\)/.test(t.lines[0]), '13 h 24 min form: ' + t.lines[0]);
assert(win.kcClock12(960) === '4:00 PM' && win.kcClock12(0) === '12:00 AM' && win.kcClock12(725) === '12:05 PM', '12-hour clock');

// source wording
const src = (s) => win.kcRunCostText(win.kcRunCost(run({ source: s }), flat, now1, null, LA)).lines.join(' | ');
assert(/^From the current sensors\.$/.test(src('measured').split(' | ')[1]), 'measured wording');
assert(/Estimated from heater on-time and rated power\./.test(src('estimated')) && !/current sensors/.test(src('estimated')), 'estimated wording');
assert(/Partly from the current sensors, partly estimated\./.test(src('mixed')), 'mixed wording says both');

// none, invalid
assert(win.kcRunCostText(win.kcRunCost({ state: 'none' }, flat, now1, null, LA)).lines[0] === 'No firing recorded since the controller started.', 'state none line');
assert(win.kcRunCost({ state: 'bogus' }, flat, now1, null, LA) === null && win.kcRunCostText(null).lines[0] === 'Cost not available.', 'bad body: cost not available');

// time zone parser
let w = win.kcTzWall(LA, D('2026-07-01T19:30:00Z'));
assert(w && w.minute === 12 * 60 + 30 && w.month === 6 && w.wd === 2, 'PDT in July: 12:30 PM Wednesday');
w = win.kcTzWall(LA, D('2026-12-01T19:30:00Z'));
assert(w && w.minute === 11 * 60 + 30, 'PST in December: 11:30 AM');
w = win.kcTzWall(LA, D('2026-03-08T09:59:00Z'));
assert(w && w.minute === 1 * 60 + 59, 'just before the spring change: 1:59 AM PST');
w = win.kcTzWall(LA, D('2026-03-08T10:00:00Z'));
assert(w && w.minute === 3 * 60, 'the spring change: 3:00 AM PDT');
assert(win.kcTzWall('UTC0', D('2026-07-01T19:30:00Z')) === null, 'UTC0 (the device default) counts as not set');
assert(win.kcTzWall('<+0530>-5:30', D('2026-07-01T19:30:00Z')).minute === (19 * 60 + 30 + 330) % 1440, 'fixed offset east of UTC');
assert(win.kcTzWall('AEST-10AEDT,M10.1.0,M4.1.0/3', D('2026-01-15T00:00:00Z')).minute === 11 * 60, 'southern hemisphere DST (Sydney, January)');
assert(win.kcTzWall('garbage', 0) === null && win.kcTzWall('', 0) === null && win.kcTzWall('EST5EDT,J60,J300', 0) === null, 'unusable TZ text falls back (null)');

// M2: a bucket that already holds energy on the tick that crosses a 15 minute boundary (empty interval) is priced, not dropped
r = win.kcRunCost(run({ elapsed_s: 900, total_wh: 903, buckets: [900, 3] }), flat, now1, null, LA);
near(r.cost, 0.9030 * 0.3, 'boundary tick: empty last bucket interval is priced');
r = win.kcRunCost(run({ elapsed_s: 0, total_wh: 5, buckets: [5] }), flat, now1, null, LA);
near(r.cost, 0.005 * 0.3, 'elapsed 0 with energy is priced');
// M3: a partial last bucket is clamped at the run end: 4:00-4:05 PM in a bucket that began 3:53 PM; run ended 4:05 so all 600 Wh land 3:53-4:05 (7 min cheap, 5 min peak)
r = win.kcRunCost(run({ elapsed_s: 720, total_wh: 600, buckets: [600] }), peak, D('2026-12-22T00:05:00Z'), null, LA);
near(r.cost, 0.6 * (7 / 12 * 0.3 + 5 / 12 * 0.6), 'partial last bucket ends at the run end, not at the bucket edge');
// 48 h overflow: energy after the buckets belongs to start+48h .. end (here all peak: 4-9 PM window)
const o1 = win.kcRunCost(run({ elapsed_s: 172800 + 1800, total_wh: 1000, overflow_wh: 1000, buckets: new Array(192).fill(0) }), peak, D('2026-12-22T01:00:00Z'), null, LA);
near(o1.cost, 1.0 * 0.6, 'overflow_wh priced over start+48h..end (peak hours)');
// L4: more than 20000 minute steps: null, never a short count
assert(win.kcCostSegments(flat, 0, 21000 * 60000, LA) === null, 'over 20000 steps: null');
assert(win.kcRunCost(run({ elapsed_s: 900, total_wh: 100, buckets: [100], overflow_wh: 100 }), flat, D('2030-01-01T00:00:00Z'), null, LA).cost !== null, 'normal run still prices');
// M1: zone note
r = win.kcRunCost(run({}), peak, now1, null, EST);
assert(r.zoneNote === true && /Prices use the kiln's time zone\./.test(win.kcRunCostText(r).lines.join('|')), 'device zone different from the browser: note line');
r = win.kcRunCost(run({}), peak, now1, null, LA);
assert(r.zoneNote === false, 'device zone equal to the browser zone: no note');
r = win.kcRunCost(run({}), peak, now1, null, 'UTC0');
near(r.cost, 0.42 * 0.3 + 0.48 * 0.6, 'UTC0 uses the browser zone, not UTC');

// M-a: no money for a missing nameplate, zero energy, or zero recent power
const z = { state: 'running', source: 'estimated', elapsed_s: 3600, total_wh: 0, buckets: [0, 0, 0, 0] };
t = win.kcRunCostText(win.kcRunCost(run(z), flat, now1, 36000, LA));
assert(t.lines[0] === 'So far: 0.0 kWh (1 h)' && t.lines.length === 2 && t.link === false && !/\$/.test(t.lines.join('')), 'zero energy: no cost, no estimate, no link: ' + t.lines[0]);
t = win.kcRunCostText(win.kcRunCost(run(Object.assign({ nameplate_missing: true }, z, { total_wh: 500, buckets: [500, 0, 0, 0] })), flat, now1, 36000, LA));
assert(t.lines[0] === 'So far: 0.5 kWh (1 h)' && /not set, so energy cannot be estimated/.test(t.note) && t.link === false, 'nameplate_missing: energy only plus note: ' + t.lines[0]);
r = win.kcRunCost(run({ state: 'running', elapsed_s: 3600, total_wh: 1000, buckets: [500, 500, 0, 0] }), flat, now1, 3600, LA);
assert(r.cost !== null && r.estTotal === null, 'zero recent power: no estimated total');
// L2: rule times with minutes and seconds, trailing white space
for (const tz of ['PST8PDT,M3.2.0/2:00,M11.1.0/2:00', 'PST8PDT,M3.2.0/2:00:00,M11.1.0/2:00:00', ' PST8PDT,M3.2.0,M11.1.0 \n']) {
  const ww = win.kcTzWall(tz, D('2026-07-01T19:30:00Z'));
  assert(ww && ww.minute === 12 * 60 + 30, 'TZ form accepted: ' + JSON.stringify(tz));
}
assert(win.kcTzWall('PST8PDT,M3.2.0/2:30,M11.1.0', D('2026-03-08T10:20:00Z')).off === 480 && win.kcTzWall('PST8PDT,M3.2.0/2:30,M11.1.0', D('2026-03-08T10:40:00Z')).off === 420, 'non-zero rule minutes are honoured (2:30 AM change)');
// L4: malformed entries are no schedule
try { r = win.kcRunCost(run({}), { default_price: 3000, entries: [null] }, now1, null, LA); } catch (e) { r = { hasRates: 'threw' }; }
assert(r.hasRates === false && r.cost === null, 'null entry: treated as no schedule');

console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

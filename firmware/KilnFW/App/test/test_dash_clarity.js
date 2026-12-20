/* Dashboard clarity: cooling notice, measured reading + lag tag, trip label.
 * Real functions are extracted from main_page.html / safety_page.html (no paraphrase).
 * Run: node firmware/KilnFW/App/test/test_dash_clarity.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const SAFE = fs.readFileSync(resolveDriverFile(DIR, 'safety_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
// A unit helper with the real +32 / x1.8 split: fmt = absolute, fmtDeltaC (the page's own) = difference.
function mkCtx(unit) {
  const ctx = {
    console,
    window: { kcUnit: { get: () => unit, label: () => (unit === 'f' ? 'F' : 'C'),
      fmt: (v) => (unit === 'f' ? (v * 9 / 5 + 32) : v).toFixed(1) + (unit === 'f' ? 'F' : 'C') } },
    zonesCache: { zones: [{ thermo_mask: 8 }] },
    document: { createElement() { return { className: '', innerHTML: '', style: {} }; } },
    isFiringActive: (x) => x === 'running', chColor: () => '#000', zoneName: () => 'Zone 1',
  };
  vm.createContext(ctx);
  ['fmtDeltaC', 'zoneLagC', 'zoneLagTagHtml', 'coolingNoticeHtml', 'zoneTileColor', 'relayNumbersForChannel', 'relayStatusHtml',
   'singleZoneCtTag', 'zoneLoadTagsHtml', 'hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml', 'j7ZoneRows']
    .forEach((n) => vm.runInContext(extractFunction(MAIN, n), ctx));
  return ctx;
}
const C = mkCtx('c'), F = mkCtx('f');
const z = (extra) => Object.assign({ zone: 0, duty: 0.5, actual_valid: true, actual_c: 301.2, tc_lag_corr_cc: 120 }, extra);
const tags = (ctx, zst) => { ctx.st = { zones: [zst] }; return vm.runInContext('zoneLoadTagsHtml({}, st, 0)', ctx); };
// ---- cooling notice
assert(/Cooling slower than programmed: the kiln cannot cool this fast\. This is not a fault\./.test(C.coolingNoticeHtml({ zones: [{ cooling_limited: true }] })), 'notice shown when a zone is cooling_limited');
assert(C.coolingNoticeHtml({ zones: [{ cooling_limited: false }, { cooling_limited: false }] }) === '', 'notice hidden when no zone is cooling_limited');
assert(/Cooling slower/.test(C.coolingNoticeHtml({ zones: [{ cooling_limited: false }, { cooling_limited: true }] })), 'notice shown when only the second zone has it');
assert(C.coolingNoticeHtml({ zones: [] }) === '' && C.coolingNoticeHtml({}) === '', 'no zones: hidden');
assert(/coolingNoticeHtml\(st\)/.test(extractFunction(MAIN, 'renderExec')), 'run card (renderExec) renders the notice');
// ---- lag tag
assert(/lag \+1\.2 C/.test(tags(C, z())), 'C: lead 1.2 C shows "lag +1.2 C"');
assert(/lag \+2\.2 F/.test(tags(F, z())), 'F: lead 1.2 C shows "lag +2.2 F" (difference, not 34.2 F)');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: 49 }))), '0.49 C lead: no tag');
assert(/lag \+0\.5 C/.test(tags(C, z({ tc_lag_corr_cc: 50 }))), '0.50 C lead: tag shown (>= 0.5)');
assert(/lag -0\.8 C/.test(tags(C, z({ tc_lag_corr_cc: -80 }))), 'negative lead shown with its sign');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: undefined }))), 'key absent (old firmware): no tag');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: 0 }))), 'no tube: no tag');
// ---- J7 tile shows the measured reading
function j7(ctx, zst) {
  ctx.data = { safety_temp_c: 999.9 }; ctx.exec = { state: 'running', zones: [zst] };
  return vm.runInContext('j7ZoneRows(data, exec)', ctx)[0].innerHTML;
}
const h = j7(C, z());
assert(/300\.0C/.test(h) && !/301\.2C/.test(h), 'J7 tile: measured 300.0 (actual_c 301.2 minus lead 1.2), not the compensated value');
assert(/lag \+1\.2 C/.test(h), 'J7 tile carries the lag tag');
assert(/572\.0F/.test(j7(F, z())), 'J7 tile in F: 300.0 C shows 572.0 F');
assert(!/lag/.test(j7(C, z({ tc_lag_corr_cc: 0, actual_c: 300 }))), 'J7 tile: no tag without a lead');
assert(/function renderExec/.test(MAIN) && /fmt\(z\.actual_c - zoneLagC\(z\)\)/.test(extractFunction(MAIN, 'renderExec')), 'run card zone list shows the measured reading');
// ---- trip label (safety page)
function tripHead(st) {
  const els = {};
  const mk = () => ({ className: '', innerHTML: '', textContent: '', disabled: false, classList: { toggle() {}, remove() {} } });
  const get = (id) => (els[id] = els[id] || mk());
  const src = SAFE.split('\n').map((l) => l.replace(/\r$/, ''));
  const a = src.findIndex((l) => l.indexOf("var tripCard = document.getElementById('tripCard');") >= 0);
  const b = src.findIndex((l, i) => i > a && l === '  }');
  const body = src.slice(a, b).join('\n');
  const ctx = { document: { getElementById: get }, st, row: (l, v) => l + v, hex: String, fmtC: String, SAFETY_TRIP_INEFFECTIVE: 10, lastTripLatched: null };
  vm.runInNewContext(body, ctx);
  return { head: get('tripHead').textContent, cls: get('tripCard').className };
}
const rec = { trip_event_ever_received: true, trip_event_age_ms: 5000, trip_reason: 2, trip_reason_words: 'x', trip_reason_cause: 'c', trip_reason_remedy: 'r', trip_safety_tc_c: 1, trip_deciding_threshold: 2 };
let t = tripHead(Object.assign({ safety_tripped: false }, rec));
assert(t.head === 'Last trip (cleared)' && t.cls === 'card', 'safety_tripped false: "Last trip (cleared)", card not red');
t = tripHead(Object.assign({ safety_tripped: true }, rec));
assert(t.head === 'TRIPPED' && t.cls === 'card tripped', 'safety_tripped true: "TRIPPED", red card');
t = tripHead(Object.assign({}, rec));
assert(t.head === 'Last trip (Frame D)', 'key absent (old firmware): original title');
t = tripHead({ safety_tripped: true });
assert(t.head === 'TRIPPED', 'tripped with no TRIP_EVENT record: still TRIPPED');
console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

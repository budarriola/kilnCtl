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
const escHtml = (t) => String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;').replace(/'/g, '&#39;');
function mkCtx(unit) {
  const ctx = {
    console,
    window: { kcEscapeHtml: escHtml, kcUnit: { get: () => unit, label: () => (unit === 'f' ? 'F' : 'C'),
      fmt: (v) => (unit === 'f' ? (v * 9 / 5 + 32) : v).toFixed(1) + (unit === 'f' ? 'F' : 'C') } },
    zonesCache: { zones: [{ thermo_mask: 8 }] },
    document: { createElement() { return { className: '', innerHTML: '', style: {} }; } },
    isFiringActive: (x) => x === 'running' || x === 'paused', chColor: () => '#000', zoneName: (zi) => escHtml(zi === 7 ? 'A&B <x>' : 'Zone 1'),
  };
  vm.createContext(ctx);
  ['fmtDeltaC', 'zoneLagC', 'zoneLagTagHtml', 'coolingNoticeHtml', 'holdStartedHotHtml', 'holdClockState', 'holdClockNoticeHtml', 'zoneTileColor', 'relayNumbersForChannel', 'relayStatusHtml',
   'singleZoneCtTag', 'zoneLoadTagsHtml', 'hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml', 'j7ZoneRows', 'tcHeldTag', 'pidButtonHtml']
    .forEach((n) => vm.runInContext(extractFunction(MAIN, n), ctx));
  vm.runInContext(MAIN.split(/\r?\n/).filter((l) => l.indexOf('var HOLD_RUNNING_TEXT') === 0).join('\n'), ctx);
  return ctx;
}
const C = mkCtx('c'), F = mkCtx('f');
const z = (extra) => Object.assign({ zone: 0, duty: 0.5, actual_valid: true, actual_c: 301.2, tc_lag_corr_cc: 120 }, extra);
const tags = (ctx, zst, state) => { ctx.st = { state: state || 'running', zones: [zst] }; return vm.runInContext('zoneLoadTagsHtml({}, st, 0)', ctx); };
// ---- CL-03 bound notice (witness.hot_stop_zone / hot_stop_c: a temperature, shown in the selected unit)
const hs = (ctx, state, w) => ctx.holdStartedHotHtml({ state: state, witness: w });
assert(/Zone 1 stopped cooling at 100\.0C; the hold was started there\./.test(hs(C, 'running', { hot_stop_zone: 0, hot_stop_c: 100 })), 'hold-started notice names the zone and the temperature');
assert(/Zone A&amp;B &lt;x&gt; stopped cooling/.test(hs(C, 'running', { hot_stop_zone: 7, hot_stop_c: 100 })) && !/&amp;amp;|&amp;lt;/.test(hs(C, 'running', { hot_stop_zone: 7, hot_stop_c: 100 })), 'the zone name is escaped exactly once');
assert(/stopped cooling at 212\.0F/.test(hs(F, 'running', { hot_stop_zone: 0, hot_stop_c: 100 })), 'the temperature follows the selected unit');
assert(hs(C, 'running', { hot_stop_zone: -1, hot_stop_c: 0 }) === '' && hs(C, 'running', {}) === '' && hs(C, 'done', { hot_stop_zone: 0, hot_stop_c: 100 }) === '', 'hidden with no stop, no witness object, or once the firing is over');
assert(/holdStartedHotHtml\(st\)/.test(extractFunction(MAIN, 'renderExec')), 'run card (renderExec) renders the hold-started notice');
// ---- cooling notice (cool_slow only, only while the firing is active)
const cn = (state, zones) => C.coolingNoticeHtml({ state: state, zones: zones });
assert(/Cooling slower than programmed: heat is off and the kiln is cooling as fast as it can\. The guards keep watching\./.test(cn('running', [{ cool_slow: true }])), 'notice shown when a zone has cool_slow while running');
assert(cn('running', [{ cool_slow: false }, { cool_slow: false }]) === '', 'notice hidden when no zone has cool_slow');
assert(cn('running', [{ cooling_limited: true, cool_slow: false }]) === '', 'cooling_limited alone never shows the notice');
assert(/Cooling slower/.test(cn('running', [{ cool_slow: false }, { cool_slow: true }])), 'notice shown when only the second zone has it');
assert(cn('paused', [{ cool_slow: true }]) !== '' && cn('done', [{ cool_slow: true }]) === '' && cn('faulted', [{ cool_slow: true }]) === '' && cn('idle', [{ cool_slow: true }]) === '', 'hidden once the firing is DONE / FAULTED / IDLE (PAUSED is still an active firing; the server clears the flag there)');
assert(C.coolingNoticeHtml({ state: 'running', zones: [] }) === '' && C.coolingNoticeHtml({ state: 'running' }) === '', 'no zones: hidden');
assert(/coolingNoticeHtml\(st\)/.test(extractFunction(MAIN, 'renderExec')), 'run card (renderExec) renders the notice');
// ---- cone hold clock (st.witness.hold_clock, the C formatter's nesting): run card sentence for state 2 only, only while RUNNING
const hc = (ctx, v, state, flat) => ctx.holdClockNoticeHtml(flat ? { state: state || 'running', hold_clock: v } : { state: state || 'running', witness: { hold_clock: v } });
assert(/The hold timer is running; a zone has not reached the peak yet and gets less than the full hold\. The hold is not being stretched for it\./.test(hc(C, 2)), 'hold clock 2: the run card says the timer runs and the hold is not stretched');
assert(hc(C, 1) === '' && hc(C, 0) === '' && hc(C, 3) === '' && hc(C, undefined) === '', 'hold clock 0 / 1 / unknown: no sentence');
assert(hc(C, 2, 'paused') === '' && hc(C, 2, 'faulted') === '' && hc(C, 2, 'done') === '', 'hold clock 2 outside RUNNING: no sentence');
assert(hc(C, 2, 'running', true) === '', 'a top-level hold_clock key (not where the firmware puts it) is not read');
assert(/holdClockNoticeHtml\(st\)/.test(extractFunction(MAIN, 'renderExec')), 'run card (renderExec) renders the hold clock sentence');
// ---- lag tag
assert(/lag \+1\.2 C/.test(tags(C, z())), 'C: lead 1.2 C shows "lag +1.2 C"');
assert(/lag \+2\.2 F/.test(tags(F, z())), 'F: lead 1.2 C shows "lag +2.2 F" (difference, not 34.2 F)');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: 49 }))), '0.49 C lead: no tag');
assert(/lag \+0\.5 C/.test(tags(C, z({ tc_lag_corr_cc: 50 }))), '0.50 C lead: tag shown (>= 0.5)');
assert(/lag -0\.8 C/.test(tags(C, z({ tc_lag_corr_cc: -80 }))), 'negative lead shown with its sign');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: undefined }))), 'key absent (old firmware): no tag');
assert(!/lag/.test(tags(C, z({ tc_lag_corr_cc: 0 }))), 'no tube: no tag');
for (const stt of ['done', 'faulted', 'idle']) assert(tags(C, z(), stt) === '', 'state ' + stt + ': neither duty tag nor lag tag from the frozen zones[]');
assert(/duty 50%/.test(tags(C, z())) && /lag/.test(tags(C, z())), 'running: duty and lag tags');
assert(!/duty/.test(tags(C, z(), 'paused')) && /lag/.test(tags(C, z(), 'paused')), 'paused: no duty tag (relays forced off, the duty is from before the pause), lag tag stays');
assert(!/This is not a fault/.test(C.coolingNoticeHtml({ state: 'running', zones: [{ cool_slow: true }] })), 'the notice does not claim there is no fault');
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
// ---- popup + lag banner
assert(/Controller error/.test(extractFunction(MAIN, 'refreshPidPopupLive')) && !/, error '/.test(extractFunction(MAIN, 'refreshPidPopupLive')), 'PID popup labels the error line as the controller\'s');
{
  const dl = extractFunction(MAIN, 'deriveLagZones'); const zr = extractFunction(MAIN, 'zonesArrayHasRichLagFields');
  assert((dl.match(/zoneLagC\(z\)/g) || []).length === 2, 'lag banner uses the measured reading in both branches');
  const ctx = mkCtx('c'); vm.runInContext(zr, ctx); vm.runInContext(dl, ctx);
  ctx.st = { target_c: 500, zones: [{ zone: 0, actual_valid: true, actual_c: 301.2, tc_lag_corr_cc: 120, ramp_lag_sustained: true }] };
  const out = vm.runInContext('deriveLagZones(st)', ctx);
  assert(Math.abs(out.zones[0].actualC - 300.0) < 1e-9, 'lag banner actualC = measured (301.2 - 1.2)');
}
// ---- trip label (safety page): real tripHeading() and the real card block
function tripView(st) {
  const els = {};
  const mk = () => ({ className: '', innerHTML: '', textContent: '', disabled: false, classList: { toggle() {}, remove() {} } });
  const get = (id) => (els[id] = els[id] || mk());
  const src = SAFE.split('\n').map((l) => l.replace(/\r$/, ''));
  const f0 = src.findIndex((l) => l.indexOf('  function tripHeading(st) {') === 0);
  const f1 = src.findIndex((l, i) => i > f0 && l === '  }');
  const a = src.findIndex((l) => l.indexOf("var tripCard = document.getElementById('tripCard');") >= 0);
  const b = src.findIndex((l, i) => i > a && l === '  }');
  const body = src.slice(f0, f1 + 1).join('\n') + '\n' + src.slice(a, b).join('\n');
  const ctx = { document: { getElementById: get }, st, row: (l, v) => l + v, hex: String, fmtC: String, SAFETY_TRIP_INEFFECTIVE: 10, lastTripLatched: null, renderDiagCard() {} };
  vm.runInNewContext(body, ctx);
  return { head: get('tripHead').textContent, cls: get('tripCard').className, clear: get('clearTripBtn').disabled };
}
const rec = { trip_event_ever_received: true, trip_event_age_ms: 5000, trip_reason: 2, trip_reason_words: 'x', trip_reason_cause: 'c', trip_reason_remedy: 'r', trip_safety_tc_c: 1, trip_deciding_threshold: 2 };
let t = tripView(Object.assign({ safety_tripped: false, safety_ready: true }, rec));
assert(t.head === 'Last trip (cleared)' && t.cls === 'card' && t.clear === true, 'record, link ready, not tripped: "Last trip (cleared)", not red, Clear disabled');
t = tripView(Object.assign({ safety_tripped: true, safety_ready: true }, rec));
assert(t.head === 'TRIPPED' && t.cls === 'card tripped' && t.clear === false, 'tripped: "TRIPPED", red, Clear enabled');
t = tripView(Object.assign({ safety_tripped: true, safety_ready: false }, rec));
assert(t.head === 'TRIPPED' && t.cls === 'card tripped' && t.clear === true, 'tripped with the link down: still "TRIPPED", but Clear stays disabled (link not ready)');
t = tripView(Object.assign({ safety_tripped: false, safety_ready: false }, rec));
assert(t.head === 'Last trip (link down, state unknown)' && t.cls === 'card tripped' && t.clear === true, 'link down, not tripped: unknown title, card stays red, Clear disabled');
t = tripView({ safety_ready: false });
assert(t.head === 'Last trip (link down, state unknown)', 'link down, key absent: unknown title');
t = tripView({ safety_tripped: false, safety_ready: true });
assert(t.head === 'Last trip (Frame D)' && t.cls === 'card' && t.clear === true, 'no record, not tripped: original title, Clear disabled');
t = tripView(Object.assign({ safety_ready: true }, rec));
assert(t.head === 'Last trip (Frame D)', 'key absent (old firmware): original title');
t = tripView({ safety_tripped: true, safety_ready: true });
assert(t.head === 'TRIPPED' && t.clear === false && t.cls === 'card tripped', 'tripped with no TRIP_EVENT this boot: TRIPPED and Clear enabled');
console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

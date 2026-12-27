/* WEBGRAPH (owner 2026-12-26: "the graph always shows the whole firing"): the dashboard graph of main_page.html reads GET /api/history.csv?whole=1.
 * Extracts the real WHOLEGRAPH_UI block (between its two marker lines) plus the page's own helpers it uses (chart setup, axes, caption,
 * view choice), runs them in a vm with app.js's real kcDur / kcUnit and a recording canvas, so a mutation of the page logic fails here.
 * Run: node test_webgraph_ui.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcDur } = require('./_kcdur_loader.js');
const { loadKcUnit } = require('./_kcunit_loader.js');

const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r\n/g, '\n');
const LINES = SRC.split('\n');
const blk = SRC.match(/\/\/ WHOLEGRAPH_UI_BEGIN\n([\s\S]*?)\n\/\/ WHOLEGRAPH_UI_END/);
if (!blk) throw new Error('WHOLEGRAPH_UI block not found');
function fnSrc(name) { // a top-level function by name, up to its closing "}" at column 0
  const i = LINES.findIndex((l) => l.startsWith('function ' + name + '('));
  if (i < 0) throw new Error('function not found: ' + name);
  const j = LINES.findIndex((l, k) => k >= i && l === '}');
  return LINES.slice(i, j + 1).join('\n');
}
function lineSrc(prefix) {
  const l = LINES.find((x) => x.startsWith(prefix));
  if (!l) throw new Error('line not found: ' + prefix);
  return l;
}
const HELPERS = ['setupChart', 'drawYAxis', 'drawDutyTicks', 'drawDutyAxisLabel', 'dutyAxisTicks', 'fmtDutyPct', 'dutyY', 'niceAxisTickStep', 'widenRangeToMinSpan', 'graphMinSpanC',
  'drawFreezingRef', 'chartLegendItem', 'renderChartMeta', 'fmtElapsed', 'fmtTick', 'popcount8', 'avgMaskedDuty', 'isFiringActive', 'isAutotuneActive',
  'currentChartView', 'redrawChartView', 'chColor', 'zoneTileColor', 'zoneName', 'zoneActualC', 'updateChartMode', 'poll', 'pollDelayMs', 'sampleFiringZoneTemps', 'sampleAutotuneZoneTemps',
  'pushCappedPoint', 'estimateAutotuneElapsedS', 'pidPopupActualText', 'zoneMaskLowestBit', 'pollBarRows', 'barRowsWanted'].map(fnSrc).join('\n') + '\n' + [lineSrc('function zoneLagC'), lineSrc('function rcAtActive'), lineSrc('var CLIENT_ZONE_SAMPLE_MIN_INTERVAL_S'),
  lineSrc('var CLIENT_SERIES_MAX_POINTS'), lineSrc('var POLL_FAST_MS')].join('\n');
// the page's own kcunitchange listener (it is outside the WHOLEGRAPH block), run with the sandbox's window
const KCU = SRC.match(/window\.addEventListener\('kcunitchange', function \(\) \{[\s\S]*?\n\}\);/);
if (!KCU) throw new Error('kcunitchange listener not found');
const CONSTS = [lineSrc('const CH_COLORS'), lineSrc('const SERIES_COLORS'), lineSrc('var CHART_FREEZING_C'), lineSrc('var GRAPH_MIN_SPAN_DISP'), lineSrc('var HISTORY_ZONE_COUNT')].join('\n') + '\nvar AUTOTUNE_PHASE_LABEL = {}, AUTOTUNE_SUB_PHASE_LABEL = {};';

let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const eq = (a, b, l) => assert(a === b, l + ' (got ' + JSON.stringify(a) + ')');

const HEAD = 'elapsed_s,desired_c,z0_actual_c,z0_duty,z0_guard,z1_actual_c,z1_duty,z1_guard,z2_actual_c,z2_duty,z2_guard,zone_mask,z0_lead_c,z1_lead_c,z2_lead_c,phase';
// One whole-log CSV: row(t, target, [t0,t1,t2], [d0,d1,d2], guard0, mask, phase); an unknown value is nan exactly like the firmware prints it
function row(t, tg, ta, du, g0, mask, ph) {
  const f = (v) => (v === null || v === undefined || Number.isNaN(v) ? 'nan' : String(v));
  return [t, f(tg), f(ta[0]), f(du[0]), g0 || 0, f(ta[1]), f(du[1]), 0, f(ta[2]), f(du[2]), 0, mask, 'nan', 'nan', 'nan', ph].join(',');
}
const csv = (rows) => HEAD + '\n' + rows.join('\n') + '\n';

function load(unit) {
  const els = {};
  const mkEl = (id) => (els[id] = els[id] || { id, hidden: false, textContent: '', innerHTML: '', style: {}, clientWidth: 390 });
  const ops = []; // recorded canvas ops
  let stroke = '';
  const ctx = {
    setTransform() {}, clearRect() {}, strokeRect() {}, save() {}, restore() {}, setLineDash() {}, measureText: (s) => ({ width: String(s).length * 5 }),
    beginPath() { ops.push({ op: 'begin' }); }, moveTo(x, y) { ops.push({ op: 'move', x, y, stroke }); }, lineTo(x, y) { ops.push({ op: 'line', x, y, stroke }); },
    stroke() { ops.push({ op: 'stroke', style: this.strokeStyle, w: this.lineWidth }); }, fillText(s, x, y) { ops.push({ op: 'text', s: String(s), x, y }); },
    translate() {}, rotate() {}, fillRect() {}, fill() {},
  };
  const canvas = { style: {}, clientWidth: 390, width: 0, height: 0, getContext: () => ctx };
  const fetches = [];
  const win = {};
  loadKcDur(win);
  win.kcUnit = loadKcUnit(unit);
  win.kcEscapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;');
  win.devicePixelRatio = 1;
  const listeners = {};
  const doc = { hidden: false, getElementById: (id) => (id === 'historyChart' ? canvas : mkEl(id)), addEventListener(n, f) { listeners[n] = f; }, documentElement: {} };
  win.addEventListener = (n, f) => { listeners['win:' + n] = f; };
  const calls = { pollHistory: 0, renderProgress: 0, parseHistoryCsv: 0, drawIdle: 0, drawAt: 0 };
  const sb = {
    window: win, document: doc, Date: { now: () => sb.clock }, clock: 0, Math, isFinite, isNaN, Array, Number, String, parseFloat, parseInt, Object, Promise, console,
    getComputedStyle: () => ({ getPropertyValue: () => '' }),
    zonesCache: { zones: [{ name: 'Top', thermo_mask: 1 }, { name: 'Middle', thermo_mask: 2 }, { name: 'Bottom', thermo_mask: 4 }] },
    lastExecStatus: null, lastAutotuneStatus: null, activePlan: null, barRows: [], autotuneTrace: [], lastChannelsData: null, publicView: null, lastCooling: null,
    wasIdle: true, wasFiringActive: false, firingSeriesZoneMask: null, lastExecPlanId: undefined, firingZoneSeries: {}, firingDutySeries: [], autotuneZoneSeries: {},
    lastAutotuneStatusFetchedAtMs: 0,
    renderProgress() { calls.renderProgress++; }, drawIdleDots() { calls.drawIdle++; }, drawAutotuneChart() { calls.drawAt++; }, pollHistory() { calls.pollHistory++; },
    parseHistoryCsv() { calls.parseHistoryCsv++; return []; },
    AbortController, setTimeout, clearTimeout, kcSessionRole: 'admin',
    fetch: null,
  };
  // everything poll() calls besides the logic under test is a no-op; the two renderers that keep state do it here
  ['costFromPoll', 'renderPowerLine', 'renderWallClockFooter', 'renderAuxCard', 'renderLoggedOutLines', 'renderRelayLife', 'renderSpiWedged', 'renderZonesConfigLoadFault',
   'renderZonesConfigMigrationPersistFault', 'renderKilnCfgSwapBootFault', 'renderCfgFsFormatPending', 'renderSafetyTcReconfigGaveUp', 'renderSafetyGuardDisabledByZero',
   'renderSafetyTrip', 'renderCoolBanner', 'renderCtLeakAlarm', 'renderExec', 'renderLastRun', 'renderLagBanner', 'noteExecPlanChange', 'refreshPidPopupLive', 'runCardRender',
   'renderChannels'].forEach((n) => { sb[n] = () => {}; });
  sb.renderChannelsGuarded = (d) => { sb.lastChannelsData = d; };
  win.kcUnit.updateFromStatus = win.kcUnit.updateFromStatus || (() => {});
  sb.setTimeout = () => 0; // poll() re-arms itself: not here (a test calls it once)
  sb.realSetTimeout = setTimeout;
  sb.window.kcSessionRole = 'admin';
  sb.fetch = (url, init) => { fetches.push(url); sb.lastInit = init; return sb._respond(url, init); };
  sb._respond = () => Promise.resolve({ ok: true, headers: { get: () => null }, text: () => Promise.resolve('') });
  vm.createContext(sb);
  vm.runInContext(CONSTS + '\n' + HELPERS + '\n' + blk[1] + '\nthis.api = { wg, wgParse, wgApply, wgNoteLive, wgPhaseMarks, wgTicks, wgTickLabel, wgPlanAhead, wgCaptionNote, wgActive, drawWholeChart, currentChartView, wgNow, wgAllRows, wgMaybeFetch,\n' +
    ' wgTailPoint, wgAtActive, zoneActualC, wgInstallVisibility, updateChartMode, redrawChartView, poll, pollBarRows, sampleFiringZoneTemps, sampleAutotuneZoneTemps, pidPopupActualText };', sb);
  sb.ops = ops; sb.els = els; sb.fetches = fetches; sb.unitName = unit; sb.listeners = listeners; sb.calls = calls;
  sb.runKcUnitChange = () => { vm.runInContext(KCU[0], sb); listeners['win:kcunitchange'](); };
  return sb;
}
// a server answer for the whole log: headers + csv text
function whole(sb, o) {
  sb._respond = (url) => {
    if (!/whole=1/.test(url)) return Promise.resolve({ ok: true, headers: { get: () => null }, text: () => Promise.resolve('') });
    const h = { 'X-Kiln-Log-Epoch': String(o.epoch), 'X-Kiln-Log-Interval': String(o.interval || 30), 'X-Kiln-Log-Closed': o.closed ? '1' : '0', 'X-Kiln-Log-Age': String(o.age) };
    return Promise.resolve({ ok: true, headers: { get: (k) => (k in h ? h[k] : null) }, text: () => Promise.resolve(o.csv) });
  };
}
const N = (sb, d, st, ms) => { sb.clock = ms; return sb.api.wgNoteLive(d, st, ms); };
const M = (sb, ms) => { sb.clock = ms; return sb.api.wgMaybeFetch(ms); };
const tick = () => new Promise((r) => setTimeout(r, 0));
const CH = (t0, t1, t2) => ({ thermo_ready: true, channels: [t0, t1, t2].map((t, i) => ({ channel: i, valid: t !== null, spi_failed: false, unassigned: false, temp_c: t })) });
const RUN = (o) => Object.assign({ state: 'running', zone_mask: 7, target_c: 600, elapsed_s: 100, profile_id: 3, total_planned_s: 9 * 3600, zones: [{ zone: 0, duty: 0.5 }, { zone: 1, duty: 0.4 }, { zone: 2, duty: 0.3 }], plan_ahead: [[0, 600], [3600, 900]] }, o || {});

// ---- parsing: header names, nan stays a gap, the lead columns are not read, phase
{
  const a = load('c').api;
  const rows = a.wgParse(csv([row(0, 100, [20, 21, 22], [0.5, 0.4, 0.3], 0, 7, 1), row(30, 110, [NaN, 25, 26], [NaN, NaN, NaN], 5, 3, 3)]));
  eq(rows.length, 2, 'parse: two rows');
  eq(rows[0].t, 0, 'parse: elapsed');
  eq(rows[0].zoneActual[1], 21, 'parse: zone temperature by name');
  assert(isNaN(rows[1].zoneActual[0]) && isNaN(rows[1].zoneDuty[0]), 'parse: nan stays NaN, never 0 (temperature and duty)');
  eq(rows[1].zoneGuard[0], 5, 'parse: guard column as number');
  eq(rows[1].phase, 3, 'parse: phase');
  assert(isNaN(rows[0].zoneLead[0]), 'parse: the lead column is not used (nan in this export)');
  eq(a.wgParse('').length, 0, 'parse: empty text');
  eq(a.wgParse('a,b\n1,2\n').length, 0, 'parse: no elapsed_s column is nothing');
  const shifted = a.wgParse('phase,zone_mask,elapsed_s,desired_c,z0_actual_c\n4,1,60,nan,300\n');
  assert(shifted.length === 1 && shifted[0].t === 60 && shifted[0].zoneActual[0] === 300 && shifted[0].phase === 4 && shifted[0].zoneMask === 1, 'parse: columns are found by name, not by position');
}

// ---- one read on load; the epoch header makes it supported; the tail extends it without a second read
(async () => {
  const sb = load('c'); const a = sb.api;
  const rows = []; for (let i = 0; i < 40; i++) rows.push(row(i * 30, 100 + i, [100 + i, 99 + i, 98 + i], [0.5, 0.4, 0.3], 0, 7, 1));
  whole(sb, { epoch: 111, interval: 30, age: 1185, csv: csv(rows) }); // 15 s into the slot after the last row (1170)
  const T0 = 1000000;
  sb.lastExecStatus = RUN();
  N(sb, CH(150, 140, 130), RUN(), T0);
  await tick(); await tick();
  eq(sb.fetches.length, 1, 'load: exactly one whole-log read');
  assert(/whole=1/.test(sb.fetches[0]), 'load: asks for whole=1');
  eq(a.wg.supported, true, 'load: the epoch header means supported');
  eq(a.wg.rows.length, 40, 'load: all rows kept');
  eq(a.wgActive(), true, 'load: a firing log makes the whole view');
  eq(a.currentChartView(RUN(), null), 'whole', 'view: running firing with the log is the whole view');
  eq(a.currentChartView({ state: 'idle' }, null), 'whole', 'view: and it stays after the end (cooling) until the next firing');
  eq(a.currentChartView(RUN(), { state: 'relay_cycling' }), 'autotune', 'view: a running autotune keeps its own live view');
  // the live tail: polled values, on the log's clock, starting after the log's last row (no step, no duplicate)
  const lastRowT = 39 * 30;
  for (let k = 1; k <= 60; k++) N(sb, CH(150 + k, 140, 130), RUN({ elapsed_s: 1200 + 2 * k }), T0 + 2000 * k);
  eq(sb.fetches.length, 1, 'tail: 60 polls (2 min) make no further read');
  const tail = a.wg.tail;
  assert(tail.length > 3 && tail[0].t > lastRowT + 30, 'tail: starts after the next slot of the log, so no row is doubled');
  let mono = true; for (let i = 1; i < tail.length; i++) if (!(tail[i].t > tail[i - 1].t)) mono = false;
  assert(mono, 'tail: strictly increasing times');
  assert(tail.every((p) => p.zoneActual[0] > 150 && p.target === 600 && p.phase === 1 && Math.abs(p.zoneDuty[0] - 0.5) < 1e-9), 'tail: temperature, setpoint, duty and phase come from the polled values');
  const all = a.wgAllRows(); let seam = all[39].t < all[40].t; assert(seam && all.length === 40 + tail.length, 'tail: joins the log in order');
  // the fresh read keeps the tail that the log has not reached yet and drops the rest
  const rows2 = rows.concat([row(1200, 140, [140, 139, 138], [0.5, 0.4, 0.3], 0, 7, 1), row(1230, 141, [141, 140, 139], [0.5, 0.4, 0.3], 0, 7, 1)]);
  whole(sb, { epoch: 111, interval: 30, age: 1315, csv: csv(rows2) }); // 130 s after the first read
  a.wg.need = 'periodic'; a.wg.lastTry = 0;
  M(sb, T0 + 130000);
  await tick(); await tick();
  eq(sb.fetches.length, 2, 'a due read is made');
  assert(a.wg.tail.every((p) => p.t > 1230 + 30), 'a new read: only tail points beyond its last row stay');
  // long-open log: no periodic read before 5 min, one after
  const n0 = sb.fetches.length;
  N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1400 }), T0 + 130000 + 120000);
  await tick();
  eq(sb.fetches.length, n0, 'no read before 5 minutes while open');
  N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1600 }), T0 + 130000 + 301000);
  await tick(); await tick();
  eq(sb.fetches.length, n0 + 1, 'a read after 5 minutes while open');
  // closed log: no tail, no periodic read
  whole(sb, { epoch: 111, interval: 30, age: 1500, closed: true, csv: csv(rows2) });
  a.wg.need = 'periodic'; a.wg.lastTry = 0;
  M(sb, T0 + 2000000);
  await tick(); await tick();
  N(sb, CH(1, 1, 1), { state: 'idle' }, T0 + 2000000 + 100000); await tick(); await tick(); // the end of the run (L1) is read once
  const nc = sb.fetches.length, tl = a.wg.tail.length;
  N(sb, CH(1, 1, 1), { state: 'idle' }, T0 + 2000000 + 1000000);
  await tick();
  eq(sb.fetches.length, nc, 'closed log: no periodic read');
  eq(a.wg.tail.length, tl, 'closed log: no tail');
  next1();
})();

// ---- epoch change, age down, gap, hidden, run start, older firmware
async function next1() {
  const rows = []; for (let i = 0; i < 10; i++) rows.push(row(i * 30, 100, [100, 100, 100], [0.5, 0.5, 0.5], 0, 7, 1));
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 5, age: 270, csv: csv(rows) });
    N(sb, CH(1, 1, 1), RUN(), 5000000); await tick(); await tick();
    for (let k = 1; k < 30; k++) N(sb, CH(1, 1, 1), RUN(), 5000000 + 3000 * k);
    assert(a.wg.tail.length > 0, 'epoch: a tail exists');
    whole(sb, { epoch: 6, age: 400, csv: csv(rows) });
    a.wg.need = 'x'; a.wg.lastTry = 0; M(sb, 5000000 + 100000); await tick(); await tick();
    eq(a.wg.epoch, '6', 'epoch: the new epoch is taken');
    eq(a.wg.tail.length, 0, 'epoch: a different log drops the old tail');
  }
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 5, age: 270, csv: csv(rows) });
    N(sb, CH(1, 1, 1), RUN(), 6000000); await tick(); await tick();
    for (let k = 1; k < 30; k++) N(sb, CH(1, 1, 1), RUN(), 6000000 + 3000 * k);
    assert(a.wg.tail.length > 0, 'age: a tail exists');
    whole(sb, { epoch: 5, age: 60, csv: csv(rows.slice(0, 2)) }); // same epoch number, but the age went DOWN: a restart
    a.wg.need = 'x'; a.wg.lastTry = 0; M(sb, 6000000 + 100000); await tick(); await tick();
    eq(a.wg.tail.length, 0, 'age: the same epoch number with a smaller Age is a different log (restart): the tail goes');
    eq(a.wg.rows.length, 2, 'age: the new rows replace the old');
  }
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 5, age: 270, csv: csv(rows) });
    N(sb, CH(1, 1, 1), RUN(), 7000000); await tick(); await tick();
    const n = sb.fetches.length;
    N(sb, null, null, 7000000 + 5000); // a failed poll: a gap
    N(sb, null, null, 7000000 + 10000);
    eq(sb.fetches.length, n, 'gap: failed polls read nothing');
    eq(a.wg.need, 'gap', 'gap: remembered');
    N(sb, CH(1, 1, 1), RUN(), 7000000 + 20000); await tick(); await tick();
    eq(sb.fetches.length, n + 1, 'gap: the first good poll after it reads the log once');
    // hidden page
    sb.document.hidden = true;
    a.wg.need = 'periodic'; a.wg.lastTry = 0;
    M(sb, 7000000 + 900000);
    eq(sb.fetches.length, n + 1, 'hidden page: no read while hidden');
    sb.document.hidden = false;
    a.wg.hiddenAt = 7000000 + 100000;
    a.wg.need = '';
    N(sb, CH(1, 1, 1), RUN(), 7000000 + 200000); await tick(); await tick();
    eq(sb.fetches.length, n + 2, 'hidden for over a minute: one read when it is back');
    // two reads never closer than the minimum gap (one httpd task), except the first and a run start
    a.wg.need = 'periodic';
    a.wg.lastTry = 7000000 + 200000;
    M(sb, 7000000 + 205000);
    eq(sb.fetches.length, n + 2, 'minimum gap between reads');
  }
  {
    // a run that starts: the old log is dropped at once and the log is read again
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 5, age: 270, csv: csv(rows) });
    N(sb, CH(1, 1, 1), { state: 'idle' }, 8000000); await tick(); await tick();
    eq(a.wgActive(), true, 'start: an ended firing log is shown while idle');
    const n = sb.fetches.length;
    whole(sb, { epoch: 6, age: 3, csv: csv([row(0, 22, [22, 22, 22], [1, 1, 1], 0, 7, 1)]) });
    N(sb, CH(22, 22, 22), RUN({ elapsed_s: 2 }), 8000000 + 5000);
    eq(a.wgActive(), false, 'start: the old log is not drawn for the new run');
    await tick(); await tick();
    eq(sb.fetches.length, n + 1, 'start: the log is read at the run start');
    eq(a.wgActive(), true, 'start: and the new one shows');
  }
  {
    // older firmware: the parameter is ignored (the ring export, no epoch header): the page behaves as today
    const sb = load('c'); const a = sb.api;
    N(sb, CH(1, 1, 1), RUN(), 9000000); await tick(); await tick();
    eq(a.wg.supported, false, 'older firmware: no epoch header means not supported');
    eq(a.wgActive(), false, 'older firmware: the whole view is never chosen');
    eq(a.currentChartView(RUN(), null), 'history', 'older firmware: running is the history view as before');
    eq(a.currentChartView({ state: 'idle' }, null), 'idle', 'older firmware: idle is the dots as before');
    const n = sb.fetches.length;
    for (let k = 0; k < 50; k++) N(sb, CH(1, 1, 1), RUN(), 9000000 + 3000 * k);
    await tick();
    eq(sb.fetches.length, n, 'older firmware: never asks again');
    eq(a.wg.tail.length, 0, 'older firmware: no tail');
  }
  next2();
}

// ---- drawing: phases, gaps, duty nan, long firings, units, captions
function draw(sb, o) {
  const a = sb.api;
  whole(sb, o);
  sb.lastExecStatus = o.st || { state: 'idle' };
  return a;
}
async function next2() {
  const H = 3600;
  // 14 h firing at 60 s? use interval 120 s: rows to 13 h, firing, then nothing yet
  {
    const sb = load('c'); const rows = [];
    for (let i = 0; i < 390; i++) rows.push(row(i * 120, 100 + i, [100 + i, 99 + i, 98 + i], [0.5, 0.4, 0.3], i === 100 ? 4 : 0, 7, 1));
    const a = draw(sb, { epoch: 9, interval: 120, age: 389 * 120 + 30, csv: csv(rows), st: RUN({ elapsed_s: 389 * 120 + 30, total_planned_s: 14 * H }) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 389 * 120 + 30, total_planned_s: 14 * H }), 1e7); await tick(); await tick();
    sb.lastExecStatus = RUN({ elapsed_s: 389 * 120 + 30, total_planned_s: 14 * H });
    sb.ops.length = 0;
    a.drawWholeChart();
    const note = sb.els.chartAxisNote.textContent;
    assert(/^Showing 0 min to 12 h 58 min elapsed of 14 h planned/.test(note), 'caption: 0 min to the elapsed time, of the planned time (got ' + note + ')');
    assert(/one point per 2 min/.test(note), 'caption: says the log interval when it is coarser than 1 min');
    const labels = sb.ops.filter((o) => o.op === 'text').map((o) => o.s);
    assert(labels.some((s) => /^\d+ h( \d\d)?$/.test(s)) && !labels.some((s) => /^\d+:\d\d$/.test(s)), 'axis: time labels in h and min, never m:ss');
    assert(labels.indexOf('0') >= 0, 'axis: starts at 0');
    const legend = sb.els.chartLegend.innerHTML;
    assert(/Top/.test(legend) && /Middle/.test(legend) && /Bottom/.test(legend) && /whole-kiln avg duty/.test(legend) && /guard trip/.test(legend) && /dashed ahead of now/.test(legend), 'legend: zones, duty, guard trip, the plan with its dashed part');
    // the plan ahead: dashed from the last commanded point, to the planned end
    const plan = sb.ops.filter((o) => o.op === 'stroke' && o.style === '#96c');
    assert(plan.length >= 2, 'plan: the commanded line and the dashed part are both drawn');
    const guardLines = sb.ops.filter((o) => o.op === 'stroke' && o.style === '#c22');
    eq(guardLines.length, 1, 'guard: the one slot with a code is marked');
    const rowsDrawn = a.wgAllRows().length; assert(rowsDrawn <= 720 + 240, 'rows: at most the 720 of the log plus the short tail (' + rowsDrawn + ')');
  }
  // 6 h firing at 60 s intervals ended, cooling after: marks and caption name the end; duty nan is not drawn as 0
  {
    const sb = load('c'); const rows = [];
    for (let i = 0; i < 60; i++) rows.push(row(i * 60, 500 + i * 10, [500 + i * 10, 495 + i * 10, 490 + i * 10], [0.7, 0.7, 0.7], 0, 7, 1));
    for (let i = 60; i < 120; i++) rows.push(row(i * 60, NaN, [1100 - (i - 60) * 8, 1090 - (i - 60) * 8, 1080 - (i - 60) * 8], [NaN, NaN, NaN], 0, 7, 4));
    const a = draw(sb, { epoch: 9, interval: 60, age: 119 * 60 + 20, csv: csv(rows), st: { state: 'done', zone_mask: 7 } });
    N(sb, CH(1, 1, 1), { state: 'done', zone_mask: 7 }, 2e7); await tick(); await tick();
    sb.lastExecStatus = { state: 'done', zone_mask: 7 };
    const marks = a.wgPhaseMarks(a.wg.rows, 60);
    eq(marks.length, 1, 'end: one mark');
    eq(marks[0].label, 'firing ended', 'end: labelled as the firing end');
    eq(marks[0].t, 60 * 60 - 30, 'end: placed half a slot before the first cooling row');
    sb.ops.length = 0; a.drawWholeChart();
    assert(/^Showing 0 min to 1 h 59 min elapsed, firing ended at 1 h/.test(sb.els.chartAxisNote.textContent), 'end: the caption names the end (' + sb.els.chartAxisNote.textContent + ')');
    assert(!/planned/.test(sb.els.chartAxisNote.textContent) || /ended/.test(sb.els.chartAxisNote.textContent), 'end: no "of ... planned" after the end');
    assert(sb.ops.some((o) => o.op === 'text' && o.s === 'firing ended'), 'end: the small label is on the graph');
    // duty: the line stops at the end; nothing is drawn at the 0 level for the nan rows
    const dutyIdx = []; sb.ops.forEach((o, i) => { if (o.op === 'stroke' && o.style === '#888' && o.w === 1.5) dutyIdx.push(i); });
    assert(dutyIdx.length === 1, 'duty: one duty stroke');
    const dutyPts = []; for (let i = dutyIdx[0] - 1; i >= 0 && sb.ops[i].op !== 'begin'; i--) dutyPts.push(sb.ops[i]);
    eq(dutyPts.length, 60, 'duty: only the 60 firing rows are on the line (the nan cooling rows are no points, not zeros)');
    const baseY = Math.max.apply(null, dutyPts.map((p) => p.y));
    assert(baseY < 10 + 190 - 5, 'duty: no point sits on the zero line');
    // the setpoint line stops at the end too (desired is nan after it)
    const planStroke = sb.ops.map((o, i) => (o.op === 'stroke' && o.style === '#96c' ? i : -1)).filter((i) => i >= 0)[0];
    const planPts = []; for (let i = planStroke - 1; i >= 0 && sb.ops[i].op !== 'begin'; i--) planPts.push(sb.ops[i]);
    eq(planPts.length, 60, 'plan: the commanded setpoint stops at the end');
  }
  // gaps are breaks
  {
    const sb = load('c'); const rows = [];
    for (let i = 0; i < 12; i++) rows.push(row(i * 30, 100, [i === 5 || i === 6 ? NaN : 100 + i, 90, 80], [0.5, 0.5, 0.5], 0, 7, 1));
    const a = draw(sb, { epoch: 9, age: 11 * 30 + 5, csv: csv(rows), st: RUN({ elapsed_s: 335 }) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 335 }), 3e7); await tick(); await tick();
    sb.lastExecStatus = RUN({ elapsed_s: 335 });
    sb.ops.length = 0; a.drawWholeChart();
    // the first zone line (colour #e63): its moveTo count is the number of segments
    let moves = 0, lines = 0, zi = -1;
    const ci = sb.ops.map((o, i) => (o.op === 'stroke' && o.style === '#e63' ? i : -1)).filter((i) => i >= 0)[0];
    for (let i = ci - 1; i >= 0 && sb.ops[i].op !== 'begin'; i--) { if (sb.ops[i].op === 'move') moves++; if (sb.ops[i].op === 'line') lines++; }
    eq(moves, 2, 'gap: nan temperatures break the curve (two segments)');
    eq(lines, 8, 'gap: and nothing is drawn across it (4 + 4 line pieces for 5 + 5 points)');
  }
  // autotune end: relay check then cooling
  {
    const sb = load('f'); const rows = [];
    for (let i = 0; i < 20; i++) rows.push(row(i * 30, 200, [200, 199, 198], [0.5, 0.5, 0.5], 0, 7, 2));
    for (let i = 20; i < 30; i++) rows.push(row(i * 30, NaN, [210, 205, 200], [NaN, NaN, NaN], 0, 7, 3));
    for (let i = 30; i < 40; i++) rows.push(row(i * 30, NaN, [200 - i, 190, 180], [NaN, NaN, NaN], 0, 7, 4));
    const a = draw(sb, { epoch: 3, age: 39 * 30 + 4, csv: csv(rows), st: { state: 'idle', zone_mask: 0 } });
    N(sb, CH(1, 1, 1), { state: 'idle' }, 4e7); await tick(); await tick();
    sb.lastExecStatus = { state: 'idle' };
    const marks = a.wgPhaseMarks(a.wg.rows, 30);
    eq(marks.map((m) => m.label).join('|'), 'relay check|autotune ended', 'autotune: the relay check and the end are marked');
    sb.ops.length = 0; a.drawWholeChart();
    assert(/autotune ended at/.test(sb.els.chartAxisNote.textContent), 'autotune: the caption names the end');
    const t = sb.ops.filter((o) => o.op === 'text').map((o) => o.s);
    assert(t.indexOf('relay check') >= 0 && t.indexOf('autotune ended') >= 0, 'autotune: both small labels drawn');
    assert(t.some((s) => /F$/.test(s)), 'unit F: axis labels in F');
    assert(/Showing 0 min to/.test(sb.els.chartAxisNote.textContent), 'caption: starts with Showing 0 min to');
  }
  // units: the axis labels follow the selected unit (C)
  {
    const sb = load('c'); const rows = [row(0, 100, [100, 100, 100], [0.5, 0.5, 0.5], 0, 7, 1), row(30, 100, [110, 110, 110], [0.5, 0.5, 0.5], 0, 7, 1)];
    const a = draw(sb, { epoch: 3, age: 31, csv: csv(rows), st: RUN({ elapsed_s: 31, plan_ahead: null }) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 31, plan_ahead: null }), 5e7); await tick(); await tick();
    sb.lastExecStatus = RUN({ elapsed_s: 31, plan_ahead: null });
    sb.ops.length = 0; a.drawWholeChart();
    const t = sb.ops.filter((o) => o.op === 'text').map((o) => o.s);
    assert(t.some((s) => /C$/.test(s)) && !t.some((s) => /F$/.test(s)), 'unit C: axis labels in C');
  }
  // tick helpers
  {
    const a = load('c').api;
    eq(a.wgTickLabel(0), '0', 'tick: 0');
    eq(a.wgTickLabel(1800), '30 min', 'tick: 30 min');
    eq(a.wgTickLabel(3600), '1 h', 'tick: 1 h');
    eq(a.wgTickLabel(5400), '1 h 30', 'tick: 1 h 30');
    eq(a.wgTickLabel(13 * 3600), '13 h', 'tick: 13 h, not 780:00');
    const tk = a.wgTicks(14 * 3600, 300);
    assert(tk.length >= 3 && tk.length <= 7 && tk[0] === 0, 'ticks: few and from 0 (' + tk.join(',') + ')');
    const tk2 = a.wgTicks(3 * 3600, 300);
    assert(tk2.length >= 3 && tk2.length <= 7, 'ticks: 3 h (' + tk2.join(',') + ')');
  }
  next3();
}

// ======== review 2 fixes: the connection to the page, the zone to thermocouple mapping, the re-read rules ========
const MASKS = (m) => m.map((mask, i) => ({ name: ['Bottom', 'Middle', 'Top'][i], thermo_mask: mask }));
// the owner's kiln: Bottom = channel 1 (mask 2), Middle = the safety thermocouple J7 (mask 8), Top = channel 2 (mask 4)
const OWNER = () => MASKS([2, 8, 4]);
const STAT = (c0, c1, c2, safety) => Object.assign(CH(c0, c1, c2), { safety_temp_c: safety });
// a combined answer for the three routes the page's poll() reads
function serve(sb, o) {
  sb._respond = (url) => {
    const j = (v) => Promise.resolve({ ok: true, headers: { get: () => null }, json: () => Promise.resolve(v), text: () => Promise.resolve('') });
    if (/api\/status/.test(url)) return o.status === null ? Promise.reject(new Error('down')) : j(o.status);
    if (/api\/profile_exec/.test(url)) return o.exec === null ? Promise.reject(new Error('down')) : j(o.exec);
    if (/whole=1/.test(url)) {
      const h = { 'X-Kiln-Log-Epoch': String(o.epoch), 'X-Kiln-Log-Interval': String(o.interval || 30), 'X-Kiln-Log-Closed': o.closed ? '1' : '0', 'X-Kiln-Log-Age': String(o.age) };
      return Promise.resolve({ ok: true, status: 200, headers: { get: (k) => (k in h ? h[k] : null) }, text: () => Promise.resolve(o.csv) });
    }
    return j(null);
  };
}
const flush = async () => { for (let i = 0; i < 6; i++) await tick(); };
const rowsN = (n, ta, ph, mask) => { const r = []; for (let i = 0; i < n; i++) r.push(row(i * 30, 100 + i, ta, [0.5, 0.5, 0.5], 0, mask === undefined ? 7 : mask, ph === undefined ? 1 : ph)); return r; };

async function next3() {
  // ---- H1: a zone's temperature through its thermo_mask, the same quantity as the tiles
  {
    const sb = load('c'); const a = sb.api; sb.zonesCache.zones = OWNER();
    const d = STAT(100, 500, 700, 600);
    eq(a.zoneActualC(0, null, d), 500, 'H1: Bottom (mask 2) reads channel 1');
    eq(a.zoneActualC(1, null, d), 600, 'H1: Middle (mask 8, J7) reads safety_temp_c');
    sb.lastChannelsData = d;
    assert(/500/.test(a.pidPopupActualText(0, null)) && /600/.test(a.pidPopupActualText(1, null)) && /700/.test(a.pidPopupActualText(2, null)), 'H1: the PID popup shows the same three values (' + a.pidPopupActualText(0, null) + ', ' + a.pidPopupActualText(1, null) + ')');
    eq(a.pidPopupActualText(1, null).replace(/\D/g, '') !== '', true, 'H1: popup text has a number');
    sb.lastChannelsData = STAT(100, 500, 700, null);
    eq(a.pidPopupActualText(1, null), 'no reading', 'H1: popup: J7 without a value is "no reading"');
    sb.lastChannelsData = null;
    eq(a.zoneActualC(2, null, d), 700, 'H1: Top (mask 4) reads channel 2');
    const run = RUN({ zones: [{ zone: 1, actual_valid: true, actual_c: 612, tc_lag_corr_cc: 1200, duty: 0.3 }] });
    eq(a.zoneActualC(1, run, d), 600, 'H1: J7 zone in a run reads the run value minus the lag correction');
    assert(isNaN(a.zoneActualC(1, RUN({ zones: [{ zone: 1, actual_valid: false, actual_c: 612 }] }), d)), 'H1: J7 zone with an invalid run value is a gap, not the raw safety value');
    eq(a.zoneActualC(1, { state: 'done', zones: [{ zone: 1, actual_valid: true, actual_c: 999 }] }, d), 600, 'H1: J7 zone after the run reads safety_temp_c (the frozen run value is not used)');
    assert(isNaN(a.zoneActualC(1, null, { thermo_ready: true, channels: [] })), 'H1: no safety value is a gap');
    sb.zonesCache.zones = MASKS([6, 0, 4]);
    eq(a.zoneActualC(0, null, d), 500, 'H1: mask 6 reads the lowest channel of its bits');
    assert(isNaN(a.zoneActualC(1, null, d)), 'H1: mask 0 (no thermocouple) is a gap');
    sb.zonesCache.zones = OWNER();
    const bad = STAT(100, 500, 700, 600); bad.channels[1].spi_failed = true; bad.channels[2].valid = false;
    assert(isNaN(a.zoneActualC(0, null, bad)) && isNaN(a.zoneActualC(2, null, bad)), 'H1: a failed or invalid channel is a gap');
    // the live tail of the log: same quantity, in a run and in the cooling
    const lg = rowsN(40, [500, 600, 700]);
    whole(sb, { epoch: 1, age: 1185, csv: csv(lg) });
    sb.lastExecStatus = run;
    N(sb, d, run, 1e6); await flush();
    for (let k = 1; k <= 20; k++) N(sb, d, run, 1e6 + 3000 * k);
    let tl = a.wg.tail[a.wg.tail.length - 1];
    assert(a.wg.tail.length > 2 && tl.zoneActual[0] === 500 && tl.zoneActual[1] === 600 && tl.zoneActual[2] === 700, 'H1: the tail [Bottom, Middle, Top] = [500, 600, 700] (got ' + JSON.stringify(tl && tl.zoneActual) + ')');
    for (let k = 21; k <= 30; k++) N(sb, d, { state: 'done', zone_mask: 7 }, 1e6 + 3000 * k);
    tl = a.wg.tail[a.wg.tail.length - 1];
    assert(tl.phase === 4 && tl.zoneActual[1] === 600 && tl.zoneActual[0] === 500 && tl.zoneActual[2] === 700, 'H1: the cooling tail reads the same (J7 from safety_temp_c)');
    // the old client series
    sb.firingZoneSeries = {};
    a.sampleFiringZoneTemps(d, RUN({ zones: [{ zone: 1, actual_valid: true, actual_c: 612, tc_lag_corr_cc: 1200 }], total_elapsed_s: 100 }));
    eq(JSON.stringify(Object.keys(sb.firingZoneSeries)), '["1","2"]', 'H1: the firing series are keyed by ZONE (the representative zone 0 is skipped)');
    eq(sb.firingZoneSeries[1][0].c, 600, 'H1: the J7 zone has a series with its own value');
    eq(sb.firingZoneSeries[2][0].c, 700, 'H1: Top has channel 2');
    sb.lastAutotuneStatus = { state: 'relay_cycling', zone: 0, elapsed_s: 50 }; sb.autotuneZoneSeries = {};
    sb.clock = 5e6; sb.lastAutotuneStatusFetchedAtMs = 5e6;
    a.sampleAutotuneZoneTemps(d);
    eq(JSON.stringify(Object.keys(sb.autotuneZoneSeries)) + sb.autotuneZoneSeries[1][0].c + '/' + sb.autotuneZoneSeries[2][0].c, '["1","2"]600/700', 'H1: the autotune series likewise (tested zone skipped, J7 from safety_temp_c)');
  }
  // ---- M3 an autotune replaces a closed old log, L1 the end is read; M1 the relay check is not "ended"
  {
    const sb = load('c'); const a = sb.api;
    const old = rowsN(20, [400, 400, 400], 1);
    whole(sb, { epoch: 5, age: 585, closed: true, csv: csv(old) });
    N(sb, STAT(1, 1, 1, 1), { state: 'idle' }, 1e6); await flush();
    eq(a.wg.closed, true, 'M3: an old closed log is shown');
    const n0 = sb.fetches.length;
    const atRows = []; for (let i = 0; i < 6; i++) atRows.push(row(i * 30, 100, [100, 100, 100], [NaN, NaN, NaN], 0, 1, 2));
    whole(sb, { epoch: 6, age: 185, csv: csv(atRows) });
    sb.lastAutotuneStatus = { state: 'settling', zone: 0 };
    N(sb, STAT(1, 1, 1, 1), { state: 'idle' }, 1e6 + 5000); await flush();
    eq(sb.fetches.length, n0 + 1, 'M3: the autotune start makes one read');
    eq(a.wg.epoch, '6', 'M3: the autotune log replaces the closed old one');
    const endRows = atRows.concat([row(180, NaN, [100, 100, 100], [NaN, NaN, NaN], 0, 1, 4)]);
    whole(sb, { epoch: 6, age: 215, csv: csv(endRows) });
    sb.lastAutotuneStatus = { state: 'done', zone: 0 };
    const n1 = sb.fetches.length;
    N(sb, STAT(1, 1, 1, 1), { state: 'idle' }, 1e6 + 60000); await flush();
    eq(sb.fetches.length, n1 + 1, 'M3/L1: the autotune end is read at once');
    eq(a.wg.rows.length, 7, 'M3: and its cooling row is on the graph');
  }
  {
    const sb = load('c'); const a = sb.api;
    const lg = []; for (let i = 0; i < 20; i++) lg.push(row(i * 30, 200, [200, 200, 200], [0.5, 0.5, 0.5], 0, 7, 3));
    whole(sb, { epoch: 7, age: 585, csv: csv(lg) });
    sb.lastAutotuneStatus = { state: 'allzones', zone: 0 };
    N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6); await flush();
    for (let k = 1; k <= 20; k++) N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6 + 3000 * k);
    let tl = a.wg.tail[a.wg.tail.length - 1];
    assert(a.wg.tail.length > 0 && tl.phase === 3, 'M1: relay check (executor idle, autotune allzones): the tail is phase 3 (got ' + (tl && tl.phase) + ')');
    sb.lastExecStatus = { state: 'idle' }; sb.ops.length = 0; a.drawWholeChart();
    assert(!/autotune ended/.test(sb.els.chartAxisNote.textContent), 'M1: the caption does not say "autotune ended" in the relay check (' + sb.els.chartAxisNote.textContent + ')');
    sb.lastAutotuneStatus = null; sb.publicView = { autotune_active: true };
    a.wg.tail = [];
    for (let k = 21; k <= 40; k++) N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6 + 3000 * k);
    tl = a.wg.tail[a.wg.tail.length - 1];
    assert(tl && tl.phase === 3, 'M1: a logged-out page (public autotune_active) also gets phase 3');
    sb.publicView = null;
    for (let k = 41; k <= 50; k++) N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6 + 3000 * k);
    tl = a.wg.tail[a.wg.tail.length - 1];
    assert(tl.phase === 4, 'M1: with no autotune and no run the tail is cooling (phase 4)');
  }
  // L4: a single-zone autotune (log rows phase 2), logged out or the executor idle: the tail stays phase 2, never the relay check
  {
    const sb = load('c'); const a = sb.api;
    const lg = []; for (let i = 0; i < 20; i++) lg.push(row(i * 30, 200, [200, 200, 200], [0.5, 0.5, 0.5], 0, 7, 2));
    whole(sb, { epoch: 7, age: 585, csv: csv(lg) });
    sb.lastAutotuneStatus = null; sb.publicView = { autotune_active: true };
    N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6); await flush();
    for (let k = 1; k <= 20; k++) N(sb, CH(210, 210, 210), { state: 'idle' }, 2e6 + 3000 * k);
    const tl = a.wg.tail[a.wg.tail.length - 1];
    assert(a.wg.tail.length > 0 && tl.phase === 2, 'L4: logged out during a single-zone autotune: the tail is phase 2, not the relay check (got ' + (tl && tl.phase) + ')');
  }
  // ---- M2: a run that starts while a read is in flight
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 5, age: 585, closed: true, csv: csv(rowsN(20, [400, 400, 400])) });
    N(sb, CH(1, 1, 1), { state: 'idle' }, 3e6); await flush();
    let release; const gate = new Promise((r) => { release = r; });
    const oldCsv = csv(rowsN(20, [400, 400, 400]));
    sb._respond = () => gate.then(() => ({ ok: true, headers: { get: (k) => ({ 'X-Kiln-Log-Epoch': '5', 'X-Kiln-Log-Interval': '30', 'X-Kiln-Log-Closed': '1', 'X-Kiln-Log-Age': '600' }[k] || null) }, text: () => Promise.resolve(oldCsv) }));
    a.wg.need = 'hidden'; a.wg.lastTry = 0; M(sb, 3e6 + 100000);
    eq(a.wg.inflight, true, 'M2: a read of the old log is in flight');
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 2 }), 3e6 + 101000);
    eq(a.wg.need, 'start', 'M2: the start is remembered');
    release(); await flush();
    eq(a.wg.rows.length, 0, 'M2: the old log that arrived late is dropped');
    eq(a.wg.need, 'start', 'M2: and the start read is still wanted');
    whole(sb, { epoch: 6, age: 3, csv: csv([row(0, 22, [22, 22, 22], [1, 1, 1], 0, 7, 1)]) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 4 }), 3e6 + 103000); await flush();
    eq(a.wg.epoch, '6', 'M2: the next poll reads the new epoch');
  }
  // ---- M4: an HTTP 500 is a failure to retry, not an older firmware; the catch frees inflight; L8 timeout
  {
    const sb = load('c'); const a = sb.api;
    sb._respond = () => Promise.resolve({ ok: false, status: 500, headers: { get: () => null }, text: () => Promise.resolve('') });
    N(sb, CH(1, 1, 1), RUN(), 4e6); await flush();
    assert(a.wg.supported !== false, 'M4: one 500 does not turn the feature off');
    eq(a.wg.inflight, false, 'M4: nothing stays in flight');
    const n = sb.fetches.length;
    N(sb, CH(1, 1, 1), RUN(), 4e6 + 4000); await flush();
    eq(sb.fetches.length, n, 'M4: no retry inside the minimum gap');
    whole(sb, { epoch: 1, age: 100, csv: csv(rowsN(5, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN(), 4e6 + 20000); await flush();
    eq(a.wg.supported, true, 'M4: the retry after the gap is read');
    eq(sb.fetches.length, n + 1, 'M4: exactly one retry');
  }
  {
    const sb = load('c'); const a = sb.api;
    sb._respond = () => Promise.reject(new Error('network'));
    N(sb, CH(1, 1, 1), RUN(), 4.5e6); await flush();
    eq(a.wg.inflight, false, 'catch: a rejected read frees inflight');
    eq(a.wg.need, 'start', 'catch: and the reason is kept for the retry');
    const sb2 = load('c'); const b = sb2.api;
    sb2.setTimeout = (f) => sb2.realSetTimeout(f, 20);
    let sawSignal = false;
    sb2._respond = (u, init) => new Promise((res, rej) => { if (init && init.signal) { sawSignal = true; init.signal.addEventListener('abort', () => rej(new Error('aborted'))); } });
    N(sb2, CH(1, 1, 1), RUN(), 4.6e6);
    await new Promise((r) => setTimeout(r, 120));
    assert(sawSignal, 'L8: the read carries an abort signal');
    eq(b.wg.inflight, false, 'L8: a hung read is aborted and frees inflight');
  }
  // ---- L1 the end of a firing, L2 failed status
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 5e6); await flush();
    const n = sb.fetches.length;
    N(sb, CH(1, 1, 1), { state: 'done', zone_mask: 7 }, 5e6 + 20000); await flush();
    eq(sb.fetches.length, n + 1, 'L1: the end of a firing makes a read at once');
  }
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 5.5e6); await flush();
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1120 }), 5.5e6 + 30000);
    const tl = a.wg.tail.length;
    assert(tl > 0, 'L2: (setup) the tail has points');
    N(sb, null, RUN({ elapsed_s: 1150 }), 5.5e6 + 60000); await flush();
    eq(a.wg.tail.length, tl, 'L2: a failed /api/status adds no tail point');
  }
  // ---- L3 clock back, L4 hidden rule, the visibility handler
  {
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 6e6); await flush();
    const n = sb.fetches.length;
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1102 }), 6e6 - 3600000); await flush();
    eq(sb.fetches.length, n + 1, 'L3: a clock set back makes a re-read');
    eq(a.wg.fetchedAt, 6e6 - 3600000, 'L3: on the new clock');
    const sb2 = load('c'); const b = sb2.api;
    whole(sb2, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 7e6); await flush();
    sb2.document.hidden = true; b.wg.hiddenAt = 7e6 + 1000;
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 1110 }), 7e6 + 20000);
    assert(b.wg.hiddenAt !== 0, 'L4: a tick while hidden does not clear the hidden time');
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 1190 }), 7e6 + 80000);
    const n2 = sb2.fetches.length;
    sb2.document.hidden = false;
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 1192 }), 7e6 + 82000); await flush();
    eq(sb2.fetches.length, n2 + 1, 'L4: back from over a minute hidden: one read');
    const sb3 = load('c'); const c = sb3.api;
    c.wgInstallVisibility();
    assert(typeof sb3.listeners.visibilitychange === 'function', 'visibility: the handler is installed on the document');
    whole(sb3, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb3, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 8e6); await flush();
    sb3.clock = 8e6 + 1000; sb3.document.hidden = true; sb3.listeners.visibilitychange();
    assert(c.wg.hiddenAt === 8e6 + 1000, 'visibility: hiding records the time');
    const n3 = sb3.fetches.length;
    sb3.clock = 8e6 + 90000; sb3.document.hidden = false; sb3.listeners.visibilitychange(); await flush();
    eq(sb3.fetches.length, n3 + 1, 'visibility: shown again after over a minute reads the log');
    sb3.clock = 8e6 + 91000; sb3.document.hidden = true; sb3.listeners.visibilitychange();
    sb3.clock = 8e6 + 100000; sb3.document.hidden = false; sb3.listeners.visibilitychange(); await flush();
    eq(sb3.fetches.length, n3 + 1, 'visibility: a short hide reads nothing');
    assert(/^wgInstallVisibility\(\);/m.test(SRC), 'visibility: the page installs the handler');
  }
  {
    // elapsed drop, retry, paused counts as active, phase 2 for an autotune
    const sb = load('c'); const a = sb.api;
    whole(sb, { epoch: 1, age: 1185, csv: csv(rowsN(40, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1100 }), 9e6); await flush();
    const n = sb.fetches.length;
    whole(sb, { epoch: 2, age: 5, csv: csv(rowsN(1, [1, 1, 1])) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 4 }), 9e6 + 4000); await flush();
    eq(sb.fetches.length, n + 1, 'elapsed drop: a run whose elapsed time went back is read again');
    eq(a.wg.epoch, '2', 'elapsed drop: the new epoch');
    const sb2 = load('c'); const b = sb2.api;
    whole(sb2, { epoch: 1, age: 3, csv: csv([]) });
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 2 }), 1e7); await flush();
    eq(b.wg.firing, false, 'retry: a log with no rows is not a firing yet');
    const n2 = sb2.fetches.length;
    whole(sb2, { epoch: 1, age: 20, csv: csv(rowsN(1, [1, 1, 1])) });
    N(sb2, CH(1, 1, 1), RUN({ elapsed_s: 20 }), 1e7 + 20000); await flush();
    eq(sb2.fetches.length, n2 + 1, 'retry: read again while a run is active and the log has no firing row');
    eq(b.wg.firing, true, 'retry: and the firing shows');
    const lg = rowsN(40, [1, 1, 1]);
    const sb3 = load('c'); const c = sb3.api;
    whole(sb3, { epoch: 1, age: 1185, csv: csv(lg) });
    N(sb3, CH(1, 1, 1), RUN({ state: 'paused', elapsed_s: 1100 }), 11e6); await flush();
    const n3 = sb3.fetches.length;
    for (let k = 1; k <= 20; k++) N(sb3, CH(5, 5, 5), RUN({ state: 'paused', elapsed_s: 1100 }), 11e6 + 3000 * k);
    eq(sb3.fetches.length, n3, 'paused: no start, no read');
    const tl = c.wg.tail[c.wg.tail.length - 1];
    assert(tl && tl.phase === 1 && tl.target === 600 && tl.zoneMask === 7, 'paused: counted as a running firing (phase 1, setpoint, zone mask)');
    const sb4 = load('c'); const d4 = sb4.api;
    whole(sb4, { epoch: 1, age: 1185, csv: csv(lg) });
    N(sb4, CH(1, 1, 1), RUN({ profile_id: 255, elapsed_s: 1100 }), 12e6); await flush();
    for (let k = 1; k <= 20; k++) N(sb4, CH(5, 5, 5), RUN({ profile_id: 255, elapsed_s: 1100 }), 12e6 + 3000 * k);
    const t4 = d4.wg.tail[d4.wg.tail.length - 1];
    eq(t4 && t4.phase, 2, 'phase 2: a run with the autotune profile id');
  }
  // ---- M5: the real poll() and updateChartMode() with stubbed fetches
  {
    const sb = load('c'); const a = sb.api; sb.zonesCache.zones = OWNER();
    const lg = rowsN(40, [500, 600, 700]);
    const status = STAT(100, 500, 700, 600), exec = RUN({ elapsed_s: 1190, zones: [{ zone: 0, duty: 0.5, actual_valid: true, actual_c: 500 }] });
    serve(sb, { status, exec, epoch: 21, age: 1185, csv: csv(lg) });
    sb.clock = 2e7; a.poll(); await flush();
    assert(sb.fetches.some((u) => /whole=1/.test(u)), 'poll: the real poll() starts the whole-log read');
    eq(a.wg.supported, true, 'poll: the log is taken');
    assert(sb.ops.some((o) => o.op === 'stroke'), 'poll: updateChartMode drew the whole graph');
    sb.calls.pollHistory = 0;
    for (let k = 1; k <= 30; k++) { sb.clock = 2e7 + 3000 * k; a.poll(); await flush(); }
    eq(sb.fetches.filter((u) => /whole=1/.test(u)).length, 1, 'poll: 30 polls make no second read');
    assert(a.wg.tail.length > 3, 'poll: the tail grows from the polled values');
    const last = a.wg.tail[a.wg.tail.length - 1];
    assert(last.zoneActual[0] === 500 && last.zoneActual[1] === 600 && last.zoneActual[2] === 700, 'poll: the tail is [500, 600, 700] with the owner mapping');
    eq(sb.barRows.length, a.wgAllRows().length, 'bar feed: barRows are the whole log plus its tail');
    sb.ops.length = 0; a.updateChartMode(exec);
    assert(sb.ops.some((o) => o.op === 'stroke'), 'updateChartMode: draws the whole view');
    sb.ops.length = 0; a.redrawChartView();
    assert(sb.ops.some((o) => o.op === 'stroke'), 'redrawChartView: draws the whole view');
    eq(sb.calls.pollHistory, 0, 'the whole view never falls back to the history poll');
    sb.lastExecStatus = exec; sb.lastCooling = { state: 2 };
    const nb = sb.fetches.length; a.pollBarRows(); await flush();
    eq(sb.fetches.length, nb, 'pollBarRows: no ring export while the whole-log read feeds the bar');
    sb.ops.length = 0; sb.lastExecStData = null; sb.lastJ7St = null; sb.runKcUnitChange();
    assert(sb.ops.some((o) => o.op === 'stroke'), 'L7: a unit change redraws the whole view');
    serve(sb, { status: null, exec: null, epoch: 21, age: 1185, csv: csv(lg) });
    const tn = a.wg.tail.length; sb.clock += 3000; a.poll(); await flush();
    eq(a.wg.tail.length, tn, 'poll: a failed poll adds no tail point');
    // M2: one failed /api/profile_exec (the status alone answers) is not an end and the next good poll is not a start: rows, firing and view stay
    const nr = a.wg.rows.length, gen = a.wg.startGen;
    serve(sb, { status, exec: null, epoch: 21, age: 1185, csv: csv(lg) });
    sb.clock += 3000; a.poll(); await flush();
    eq(a.wg.lastBusy, true, 'M2: a failed /api/profile_exec keeps lastBusy');
    serve(sb, { status, exec: RUN({ elapsed_s: 1300, zones: [{ zone: 0, duty: 0.5, actual_valid: true, actual_c: 500 }] }), epoch: 21, age: 1185, csv: csv(lg) });
    sb.clock += 3000; a.poll(); await flush();
    eq(a.wg.rows.length, nr, 'M2: the next good poll does not throw the rows away (' + a.wg.rows.length + ' of ' + nr + ')');
    eq(a.wg.firing, true, 'M2: and the firing stays shown');
    eq(a.wg.startGen, gen, 'M2: no start was detected (the generation is unchanged)');
  }
  {
    // an older firmware through the real poll(): the history views stay
    const sb = load('c'); const a = sb.api;
    serve(sb, { status: CH(1, 1, 1), exec: RUN(), epoch: 'x', age: 1, csv: '' });
    const orig = sb._respond;
    sb._respond = (url) => (/whole=1/.test(url) ? Promise.resolve({ ok: true, headers: { get: () => null }, text: () => Promise.resolve('') }) : orig(url));
    sb.clock = 3e7; a.poll(); await flush();
    eq(a.wg.supported, false, 'older firmware through poll(): not supported');
    eq(sb.calls.pollHistory >= 1, true, 'older firmware through poll(): the history view is used');
  }
  // ---- L5 the guard line only where the code changes, L6 caption, long-gap break
  {
    const sb = load('c'); const rows = [];
    for (let i = 0; i < 40; i++) rows.push(row(i * 30, 100, [100, 100, 100], [0.5, 0.5, 0.5], i >= 10 && i < 30 ? 4 : (i >= 30 ? 9 : 0), 7, 1));
    const a = draw(sb, { epoch: 9, age: 39 * 30 + 4, csv: csv(rows), st: RUN({ elapsed_s: 1175 }) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 1175 }), 3e7); await flush();
    sb.lastExecStatus = RUN({ elapsed_s: 1175 });
    sb.ops.length = 0; a.drawWholeChart();
    eq(sb.ops.filter((o) => o.op === 'stroke' && o.style === '#c22').length, 2, 'L5: a guard code that repeats on every later row is one line, a changed code another');
    sb.lastExecStatus = RUN({ elapsed_s: 1175, total_planned_s: 600 });
    sb.ops.length = 0; a.drawWholeChart();
    assert(!/planned/.test(sb.els.chartAxisNote.textContent), 'L6: no "of ... planned" when the log clock is already past it (' + sb.els.chartAxisNote.textContent + ')');
    sb.lastExecStatus = RUN({ elapsed_s: 1175, total_planned_s: 9 * 3600 });
    sb.ops.length = 0; a.drawWholeChart();
    assert(/of 9 h planned/.test(sb.els.chartAxisNote.textContent), 'L6: otherwise it names the planned time');
  }
  {
    const sb = load('c'); const rows = [];
    [0, 30, 60, 90, 120, 270, 300, 330, 360, 770, 800, 830].forEach((t) => rows.push(row(t, 100, [100 + t / 10, 90, 80], [0.5, 0.5, 0.5], 0, 7, 1)));
    const a = draw(sb, { epoch: 9, age: 835, csv: csv(rows), st: RUN({ elapsed_s: 835 }) });
    N(sb, CH(1, 1, 1), RUN({ elapsed_s: 835 }), 4e7); await flush();
    sb.lastExecStatus = RUN({ elapsed_s: 835 });
    sb.ops.length = 0; a.drawWholeChart();
    const ci = sb.ops.map((o, i) => (o.op === 'stroke' && o.style === '#e63' ? i : -1)).filter((i) => i >= 0)[0];
    let moves = 0; for (let i = ci - 1; i >= 0 && sb.ops[i].op !== 'begin'; i--) if (sb.ops[i].op === 'move') moves++;
    eq(moves, 2, 'long gap: 410 s without a row breaks the curve, 150 s does not (two segments)');
  }
  console.log(failed ? 'FAILED: ' + failed : 'ALL PASSED');
  process.exit(failed ? 1 : 0);
}

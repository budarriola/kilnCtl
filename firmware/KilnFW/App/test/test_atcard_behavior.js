/* atcard fix round: behaviour tests (not source-text matches) for the dashboard graph polling, the chart view decision, the all-zones trace drawing and the
 * Zones page "Clear message" / Accept re-reads. Run: node firmware/KilnFW/App/test/test_atcard_behavior.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const ZONES = fs.readFileSync(resolveDriverFile(DIR, 'zones_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function fn(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
const J = JSON.stringify;
const tick = () => new Promise((r) => setImmediate(r));
async function settle() { for (let i = 0; i < 8; i++) await tick(); }
const CSV = 'elapsed_s,temp_z0_C,temp_z1_C,duty_z0,duty_z1,phase,segment,events\n0,20,21,0,0,ramp,0,\n40,25,26,0.5,0.5,ramp,0,\n';
const DONE = (o) => Object.assign({ state: 'done', method: 'allzones', zone: 0, sample_count: 5, elapsed_s: 1000, az_tuned_zones: [0], az_result: [{ zone: 0, kind: 'full' }] }, o || {});

(async () => {
  // ---- dashboard polling (pollAutotune) with a stub fetch
  const mk = () => {
    const c = { calls: [], answers: [], updates: 0, execState: 'idle' };
    const ctx = {
      window: { kcSessionRole: 'admin' }, JSON, Number, Math, Date, Object, Array, String, isNaN, Promise, console,
      rcSeq: 0, runCardUpdate() {}, rcClear() {}, updateChartMode() { c.updates++; },
      pushCappedPoint(a, p) { a.push(p); }, isAutotuneActive: (s) => s === 'stepping' || s === 'settling',
      lastExecStatus: { state: 'idle' }, wgActive: () => false, /* WEBGRAPH: no whole-firing log here */
      fetch: (url) => { c.calls.push(url); const a = c.answers.shift() || { ok: true, text: '' };
        if (a.hang) return new Promise(() => {});
        if (a.reject) return Promise.reject(new Error('net'));
        return Promise.resolve({ ok: a.ok, status: a.ok ? 200 : 500, text: () => Promise.resolve(a.text), json: () => Promise.resolve(JSON.parse(a.text)) }); },
    };
    vm.createContext(ctx);
    const s = MAIN.indexOf('var lastAutotuneStatus = null;'); const e = MAIN.indexOf('function pollAutotune()');
    vm.runInContext('var autotuneZoneSeries = {}, autotuneDutySeries = [], autotuneSeriesZone = null, wasAutotuneActive = false, lastAutotuneStatusFetchedAtMs = 0, autotuneTrace = [];\n' + MAIN.slice(s, e) + '\n' + fn(MAIN, 'pollAutotune') + '\n' + fn(MAIN, 'currentChartView') + '\n' + fn(MAIN, 'parseAzTraceCsv') + '\n' + fn(MAIN, 'parseAutotuneTraceCsv') + '\n' + MAIN.match(/function rcResultKey\(a\) \{[^\n]*\}/)[0], ctx);
    c.ctx = ctx; c.run = (x) => vm.runInContext(x, ctx);
    c.poll = async (st, exec) => { c.ctx.lastExecStatus = exec || { state: 'idle' }; c.answers.unshift({ ok: true, text: J(st) }); c.run('pollAutotune()'); await settle(); };
    return c;
  };
  const traces = (c) => c.calls.filter((u) => u === '/api/autotune/trace.csv').length;
  { // a finished all-zones run: one trace fetch, then none while the count is unchanged
    const c = mk();
    c.answers = [{ ok: true, text: J(DONE()) }, { ok: true, text: CSV }];
    c.run('pollAutotune()'); await settle();
    assert(traces(c) === 1 && c.run('autotuneLastFetchedCount') === 5 && Object.keys(c.run('autotuneZoneSeries')).length === 2, 'graph: a finished all-zones run fetches its trace once and stores the zone series');
    await c.poll(DONE());
    assert(traces(c) === 1, 'graph: no second fetch while sample_count and end time are unchanged');
    c.answers.unshift({ ok: true, text: CSV }); await c.poll(DONE({ elapsed_s: 2000 }));
    assert(traces(c) === 2, 'graph: a second finished run with the same sample_count but another end time is fetched again (L8)');
  }
  { // M4: a 500 body does not blank the graph and is retried
    const c = mk();
    c.answers = [{ ok: true, text: J(DONE()) }, { ok: false, text: CSV }];
    c.run('pollAutotune()'); await settle();
    assert(c.run('autotuneLastFetchedCount') === -1 && Object.keys(c.run('autotuneZoneSeries')).length === 0, 'graph M4: a failed download stores nothing');
    await c.poll(DONE());
    assert(traces(c) === 1, 'graph M4: inside the back-off the next poll does not download again');
    c.run('azTraceNextAt = 0');
    c.answers.unshift({ ok: true, text: CSV }); await c.poll(DONE());
    assert(traces(c) === 2 && Object.keys(c.run('autotuneZoneSeries')).length === 2, 'graph M4: the next poll retries and draws');
    const d = mk();
    d.answers = [{ ok: true, text: J(DONE()) }, { ok: true, text: 'error,run restarted' }];
    d.run('pollAutotune()'); await settle();
    assert(d.run('autotuneLastFetchedCount') === -1, 'graph M4: a body with no zone series is not counted as fetched');
  }
  { // M4: the wait doubles after each failure (10, 20, 40 s ... up to 5 min), and a new run starts again at 10 s; M2: no download before the first firing status is known
    const c = mk();
    c.answers = [{ ok: true, text: J(DONE()) }, { ok: false, text: 'x' }];
    c.run('pollAutotune()'); await settle();
    const w1 = c.run('azTraceNextAt') - Date.now();
    assert(w1 > 9000 && w1 <= 10000, 'graph M4: the first failure waits 10 s');
    c.run('azTraceNextAt = 0'); c.answers.unshift({ ok: false, text: 'x' }); await c.poll(DONE());
    const w2 = c.run('azTraceNextAt') - Date.now();
    assert(w2 > 19000 && w2 <= 20000, 'graph M4: the second failure waits 20 s');
    for (let i = 0; i < 8; i++) { c.run('azTraceNextAt = 0'); c.answers.unshift({ ok: false, text: 'x' }); await c.poll(DONE()); }
    const w3 = c.run('azTraceNextAt') - Date.now();
    assert(w3 > 299000 && w3 <= 300000, 'graph M4: the wait is capped at 5 min');
    c.run('azTraceNextAt = 0'); c.answers.unshift({ ok: false, text: 'x' }); await c.poll(DONE({ elapsed_s: 7777 }));
    const w4 = c.run('azTraceNextAt') - Date.now();
    assert(w4 > 9000 && w4 <= 10000, 'graph M4: a different run starts the wait at 10 s again');
    const d = mk();
    d.ctx.lastExecStatus = null; d.answers = [{ ok: true, text: J(DONE()) }, { ok: true, text: CSV }];
    d.run('pollAutotune()'); await settle();
    assert(traces(d) === 0, 'graph M2: with the firing status still unknown (null) no trace is downloaded');
    await d.poll(DONE());
    assert(traces(d) === 1, 'graph M2: once the firing status says idle the trace is downloaded');
  }
  { // M6: no download while a firing runs; one at a time
    const c = mk();
    await c.poll(DONE(), { state: 'running' });
    assert(traces(c) === 0 && c.updates >= 1, 'graph M6: a firing is running: no trace download');
    const d = mk();
    d.answers = [{ ok: true, text: J(DONE()) }, { hang: true }];
    d.run('pollAutotune()'); await settle();
    await d.poll(DONE());
    assert(traces(d) === 1 && d.run('azTraceBusy') === true, 'graph M6: a second poll does not start a second download while the first is running');
    const e = mk();
    e.answers = [{ ok: true, text: J(DONE()) }, { reject: true }];
    e.run('pollAutotune()'); await settle();
    assert(e.run('azTraceBusy') === false, 'graph M6: the busy flag is cleared after a failed download');
    const f = mk();
    await f.poll(DONE({ sample_count: 0 }));
    assert(traces(f) === 0, 'graph: a result with no trace (restored after a restart) fetches nothing');
  }

  // ---- the chart view decision and redraw
  {
    const calls = [];
    const ctx = { lastExecStatus: { state: 'idle' }, lastAutotuneStatus: null, lastChannelsData: {}, autotuneTrace: [], isAutotuneActive: (s) => s === 'stepping',
      drawAutotuneChart() { calls.push('autotune'); }, drawIdleDots() { calls.push('idle'); }, pollHistory() { calls.push('history'); }, wgActive: () => false, drawWholeChart() { calls.push('whole'); } };
    vm.createContext(ctx);
    vm.runInContext(fn(MAIN, 'currentChartView') + '\n' + fn(MAIN, 'redrawChartView'), ctx);
    const r = (at, ex) => { calls.length = 0; ctx.lastAutotuneStatus = at; ctx.lastExecStatus = ex; vm.runInContext('redrawChartView()', ctx); return calls.join(); };
    assert(r(DONE(), { state: 'idle' }) === 'autotune', 'view: a finished all-zones run with a trace draws the autotune view');
    assert(r(DONE({ sample_count: 0 }), { state: 'idle' }) === 'idle', 'view M5: a result restored after a restart (no trace) keeps the idle view');
    assert(r(DONE({ state: 'aborted', sample_count: 0 }), { state: 'idle' }) === 'idle', 'view M5: the same for an aborted run');
    assert(r(DONE(), { state: 'running' }) === 'history', 'view: a firing shows the firing graph');
    assert(r({ state: 'stepping', sample_count: 0 }, { state: 'idle' }) === 'autotune', 'view: a live autotune always draws the autotune view');
    assert(r(null, { state: 'idle' }) === 'idle', 'view: nothing to show draws the idle dots');
  }

  // ---- drawAutotuneChart on an all-zones run
  {
    let axis = null, meta = null;
    const moves = [], lines = [];
    const g = { ctx: new Proxy({ moveTo: (x, y) => moves.push([x, y]), lineTo: (x, y) => lines.push([x, y]) }, { get: (t, k) => (k in t ? t[k] : () => {}), set: () => true }), padL: 0, padT: 0, plotW: 1000, plotH: 100, fault: '#b00' };
    const ctx = { setupChart: () => g, drawYAxis: (gg, f, mn, mx) => { axis = [mn, mx]; }, drawDutyTicks() {}, drawDutyAxisLabel() {}, drawChartAxis() {}, drawFreezingRef() {},
      renderChartMeta: (m, o) => { meta = o; }, dutyY: () => 0, isAutotuneActive: (s) => s === 'stepping', zoneTileColor: () => '#000', zoneName: (z) => 'Z' + z,
      widenRangeToMinSpan: (a, b) => [a, b], graphMinSpanC: () => 5, SERIES_COLORS: { duty: 'd', plan: 'p' }, CHART_FREEZING_C: 0, CLIENT_ZONE_SAMPLE_MIN_INTERVAL_S: 5,
      activePlan: null, autotuneZoneSeries: {}, autotuneDutySeries: [], Math, Object, Number, Array };
    vm.createContext(ctx);
    vm.runInContext(fn(MAIN, 'drawAutotuneChart'), ctx);
    const draw = (series, st, trace) => { moves.length = 0; lines.length = 0; axis = null; ctx.autotuneZoneSeries = series; ctx.autotuneDutySeries = []; vm.runInContext('drawAutotuneChart(' + J(st) + ', ' + J(trace || []) + ')', ctx); };
    draw({ 0: [{ t: 0, c: 20 }, { t: 40, c: 21 }] }, DONE(), [{ t: 0, c: 99 }, { t: 40, c: 98 }]);
    assert(meta.zoneItems.length === 1 && !/under test/.test(meta.zoneItems[0].label), 'draw: a single-zone trace left from an earlier run is not drawn for an all-zones run');
    draw({ 0: [{ t: 0, c: 500 }, { t: 40, c: 501 }, { t: 400, c: 510 }, { t: 440, c: 511 }] }, DONE());
    assert(moves.length === 2, 'draw L6: a dropout of more than 3 sample periods breaks the line (two strokes)');
    draw({ 0: [{ t: 0, c: 500 }, { t: 40, c: 501 }, { t: 80, c: 502 }] }, DONE());
    assert(moves.length === 1, 'draw L6: a normal series is one line');
    draw({ 0: [{ t: 0, c: -15 }, { t: 40, c: -10 }] }, DONE());
    assert(axis[0] < -10 && meta.freezingShown === true, 'draw L7: an all-zones trace colder than 0 C is not cut off at 0');
    draw({ 0: [{ t: 0, c: 20 }, { t: 40, c: 30 }] }, DONE());
    assert(axis[0] >= 0 && meta.freezingShown === false, 'draw L7: a warm trace keeps the zero floor');
  }

  // ---- Zones page: Clear message and Accept re-read the board
  {
    const els = {}, handlers = {};
    const el = (id) => els[id] || (els[id] = { id, style: {}, textContent: '', innerHTML: '', disabled: false, value: '', checked: false, options: [], selectedIndex: 0,
      addEventListener(ev, f) { handlers[id + ':' + ev] = f; } });
    const c = { calls: [], answers: [], confirms: 0 };
    const win = { kcUnit: { get: () => 'C' }, kcEscapeHtml: (s) => String(s), kcRunStarted() {}, kcRunNav() {}, addEventListener() {}, kcIsAuthCancelled: (e) => !!(e && e.name === 'AuthCancelled') };
    require('./_kcdur_loader.js').loadKcDur(win);
    require('./_kcazref_loader.js').loadKcAzRef(win);
    const ctx = { window: win, document: { getElementById: el }, JSON, Number, Math, Date, Object, Array, String, isNaN, Promise, console, setTimeout, clearTimeout,
      atAsking: false, azHintS: null, atLastDoneModelValid: false, atLastRefused: false, atLastUnsettled: false, updateAcceptButtonEnabled() {}, pollAutotune() { c.polled = (c.polled || 0) + 1; },
      atConfirmedAbort() {}, atAbortFailText: (code) => 'failtext' + code, atAskConfirm: () => { c.confirms++; return Promise.resolve(c.confirmAnswer); },
      fetch: (url, o) => { c.calls.push({ url, body: o && o.body, method: o && o.method }); const a = c.answers.shift() || { ok: true, text: 'ok' };
        if (a.reject) return Promise.reject(new Error('net'));
        if (a.cancel) return Promise.reject(Object.assign(new Error('c'), { name: 'AuthCancelled' }));
        return Promise.resolve({ ok: a.ok, status: a.ok ? 200 : (a.status || 409), text: () => Promise.resolve(a.text), json: () => Promise.resolve(JSON.parse(a.text)) }); } };
    win.kcConfirm = () => { c.confirms++; return Promise.resolve(c.confirmAnswer); };
    vm.createContext(ctx);
    const pure = ZONES.match(/\/\/ AZ_PURE_BEGIN\r?\n([\s\S]*?)\/\/ AZ_PURE_END/)[1];
    const s = ZONES.indexOf('var azLastS = null'); const e = ZONES.indexOf('function azCandleRender()');
    vm.runInContext(pure + '\n' + ZONES.slice(s, e), ctx);
    const run = (x) => vm.runInContext(x, ctx);
    const NO = DONE({ az_flag_names: ['not_soaked'], az_result: [{ zone: 0, kind: 'refused', flag_names: ['refused_not_soaked'] }] });
    const GOOD = DONE({ az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }] });
    const click = async (id) => { handlers[id + ':click'](); await settle(); };
    const fresh = () => { c.calls = []; c.answers = []; c.confirms = 0; c.confirmAnswer = true; run('azBusy = false; azAccepted = false; azAcceptMsg = ""; azClearing = false;'); };
    fresh(); run('azUpdate(' + J(NO) + ')');
    assert(els.azDiscardBtn.textContent === 'Clear message' && run('azDiscardAsk') === false, 'zones: a run with no result offers Clear message');
    c.answers = [{ ok: true, text: J(NO) }, { ok: true, text: 'ok' }]; await click('azDiscardBtn');
    assert(c.confirms === 0 && c.calls.length >= 2 && c.calls[0].url === '/api/autotune' && c.calls[1].url === '/api/autotune/abort' && c.calls[1].body === 'dismiss=1&nr=1', 'zones H1: Clear message re-reads, then posts dismiss=1&nr=1 without asking');
    fresh(); run('azUpdate(' + J(NO) + ')');
    c.answers = [{ ok: true, text: J(GOOD) }]; await click('azDiscardBtn');
    assert(c.calls.length === 1 && /different autotune result\. Nothing was cleared/.test(els.azStatus.textContent) && els.azDiscardBtn.textContent === 'Discard result' && c.confirms === 0, 'zones H1: another run\'s saveable result stops the clear and the card now shows it');
    fresh(); run('azUpdate(' + J(NO) + ')');
    c.answers = [{ reject: true }]; await click('azDiscardBtn');
    assert(c.calls.length === 1 && /Could not reach the board\. Nothing was cleared/.test(els.azStatus.textContent), 'zones H1: an unreadable board clears nothing');
    fresh(); run('azUpdate(' + J(NO) + ')');
    c.answers = [{ ok: true, text: J(NO) }, { ok: false, status: 409, text: 'nope' }]; await click('azDiscardBtn');
    assert(/different autotune result\. Nothing was cleared/.test(els.azStatus.textContent), 'zones H1: a 409 from the server guard shows the different-result text');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    assert(els.azDiscardBtn.textContent === 'Discard result' && run('azDiscardAsk') === true, 'zones: a run with a result keeps Discard result');
    c.confirmAnswer = false; await click('azDiscardBtn');
    assert(c.confirms === 1 && c.calls.length === 0, 'zones: Discard result asks, and cancelling posts nothing');
    c.confirmAnswer = true; c.answers = [{ ok: true, text: J(GOOD) }, { ok: true, text: 'ok' }]; await click('azDiscardBtn');
    assert(c.confirms === 2 && c.calls.length === 2 && c.calls[0].url === '/api/autotune' && c.calls[1].body === 'dismiss=1', 'zones: a confirmed Discard posts the plain dismiss=1 (no nr)');
    // Accept re-read
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(DONE({ elapsed_s: 5555, az_result: GOOD.az_result })) }]; await click('azAcceptBtn');
    assert(c.calls.length === 1 && c.calls[0].url === '/api/autotune' && /result on the board changed since this page last read it\. Nothing was saved\. Check it, then press Accept again\./.test(els.azStatus.textContent), 'zones: Accept of a result the page did not show is refused, nothing posted');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(GOOD) }, { ok: true, text: '{"ok":true,"zones_written":1}' }]; await click('azAcceptBtn');
    assert(c.calls.length === 2 && c.calls[1].url === '/api/autotune/accept' && c.calls[1].method === 'POST', 'zones: Accept of the shown result posts accept');
    // M1: a confirmed Discard re-reads and posts only when the run on the board is still the run the dialog was about
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(DONE({ elapsed_s: 4242, az_result: GOOD.az_result })) }]; await click('azDiscardBtn');
    assert(c.calls.length === 1 && c.calls[0].url === '/api/autotune' && /different autotune result\. Nothing was discarded\./.test(els.azStatus.textContent), 'zones M1: a newer result on the board stops the confirmed Discard, nothing posted');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.confirmAnswer = new Promise((res) => { c.release = res; });
    c.answers = [{ ok: true, text: J(DONE({ elapsed_s: 4242, az_result: GOOD.az_result })) }];
    ctx.atAskConfirm = () => { c.confirms++; return c.confirmAnswer; };
    handlers['azDiscardBtn:click'](); await settle();
    run('azUpdate(' + J(DONE({ elapsed_s: 4242, az_result: GOOD.az_result })) + ')'); /* a poll shows run 2 while the dialog is open */
    c.release(true); await settle();
    assert(c.calls.length === 0 && /different autotune result\. Nothing was discarded\./.test(els.azStatus.textContent), 'zones M1: the page moved on while the dialog was open: nothing is read or posted');
    ctx.atAskConfirm = () => { c.confirms++; return Promise.resolve(c.confirmAnswer); };
    const ABORTED = DONE({ state: 'aborted', az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100 }] });
    fresh(); run('azUpdate(' + J(ABORTED) + ')');
    c.answers = [{ ok: true, text: J(DONE({ elapsed_s: 4242, az_result: GOOD.az_result })) }]; await click('azDiscardBtn');
    assert(c.calls.length === 1 && /Nothing was discarded/.test(els.azStatus.textContent), 'zones M1: an aborted run takes the same path');
    // M3 / L1 / L3 / L4: the refusal stays through the 3 s status poll; texts by cause
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(DONE({ elapsed_s: 5555, az_result: GOOD.az_result })) }]; await click('azAcceptBtn');
    run('azUpdate(' + J(DONE({ elapsed_s: 5555, az_result: GOOD.az_result })) + ')');
    assert(/Nothing was saved\. Check it, then press Accept again\./.test(els.azStatus.textContent), 'zones M3: the refusal text survives the next status poll');
    run('azUpdate(' + J({ state: 'stepping', method: 'allzones', zone: 0, sample_count: 1, elapsed_s: 5, az_tuned_zones: [0] }) + ')');
    assert(!/Nothing was saved/.test(els.azStatus.textContent), 'zones M3: a new run clears the old refusal');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J({ state: 'idle' }) }]; await click('azAcceptBtn');
    assert(els.azStatus.textContent === 'The board no longer holds this result. It was already saved or discarded.', 'zones L1: a vanished result says so, not "press Accept again"');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ cancel: true }]; await click('azAcceptBtn');
    assert(els.azStatus.textContent === 'Sign-in cancelled. Nothing was changed.' && c.calls.length === 1, 'zones L3: a cancelled sign-in is not "could not reach the board"');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ reject: true }]; await click('azAcceptBtn');
    assert(els.azStatus.textContent === 'Could not reach the board. Nothing was saved.', 'zones L4: an unreadable board before the POST saved nothing');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(GOOD) }, { reject: true }]; await click('azAcceptBtn');
    assert(els.azStatus.textContent === 'No answer from the board. Check the result before trying again.' && !/Nothing was saved/.test(els.azStatus.textContent), 'zones L4: a lost reply to the accept POST does not claim nothing was saved');
    fresh(); run('azUpdate(' + J(GOOD) + ')');
    c.answers = [{ ok: true, text: J(GOOD) }, { ok: false, status: 503, text: 'The board is still starting. Try again in a moment.' }]; await click('azDiscardBtn');
    assert(els.azStatus.textContent === 'The board is still starting. Try again in a moment.', 'zones L5: the board-still-starting answer is shown as plain text');
  }

  // ---- the shared outcome text (app.js kcAzOutcome)
  {
    const w = {}; require('./_kcazref_loader.js').loadKcAzRef(w);
    const oc = (flags, zoneFlags, extra) => w.kcAzOutcome(Object.assign({ state: 'done', method: 'allzones', az_tuned_zones: [0], az_flag_names: flags, az_result: [{ zone: 0, kind: 'refused', flag_names: zoneFlags || [] }] }, extra || {}));
    const TC = /cool, switch its breaker off, and check each thermocouple/;
    assert(TC.test(oc(['not_soaked']).text) && !/lower test temperature/.test(oc(['not_soaked']).text), 'M1: not soaked advises a cold, breaker-off thermocouple check, not a lower temperature');
    assert(TC.test(oc(['dwell_none']).text) && /did not get all zones steady at the test temperature, so the hold could not be measured/.test(oc(['dwell_none']).text), 'M2: dwell_none text and advice');
    assert(/had a zone that stayed hotter than the test temperature with its heater off for 30 minutes, because the other zones kept it hot/.test(oc(['pinned_low']).text) && /cold and its breaker is off/.test(oc(['pinned_low']).text) && !/lower test temperature/.test(oc(['pinned_low']).text), 'M2: pinned_low names the cause, no lower-temperature advice, cold and breaker off');
    assert(/lower test temperature, so enough time is left for the relay step/.test(oc(['relay_time'], ['refused_loop_weak']).text) && /heater window on the zones page does not suit/.test(oc(['relay_window'], ['refused_loop_weak']).text) && !/shorter heater window/.test(oc(['relay_window'], ['refused_loop_weak']).text) && /Run the autotune again\.$/.test(oc([], ['refused_loop_weak'].concat([])).text.replace(/ Clearing.*/, '')), 'M2: loop_weak advice follows the flag');
    assert(/kiln cold and breaker off for any wiring check/.test(oc(['reach_stop']).text) && !/lower test temperature/.test(oc(['reach_stop']).text) && /lower test temperature/.test(oc(['reach_stop'], [], { abort_reason: 'zone 1: element weak or dead, or too slow for the 16 h limit: early stop' }).text), 'M2: reach_stop checks the elements; a lower temperature only for the 16 h reason');
    assert(/With the kiln cold and its breaker off, check the elements and their wiring/.test(oc(['test_stop']).text), 'M2: test_stop says kiln cold and breaker off');
    assert(/lower test temperature/.test(oc(['cp_stop']).text), 'M2: cp_stop keeps the lower-temperature advice');
    assert(/The controller reported: "zone 2 or a neighbour: element weak or dead, or TC out of place"\./.test(oc(['test_stop'], [], { abort_reason: 'zone 2 or a neighbour: element weak or dead, or TC out of place' }).text), 'M3: the controller reason that names the zone is quoted');
    assert(!/controller reported/.test(oc(['test_stop'], [], { abort_reason: 'zone 2 stayed at 950 C for ever' }).text) && !/controller reported/.test(oc(['not_soaked'], [], { abort_reason: 'zone 2: x' }).text), 'M3: nothing quoted if it carries a temperature, or for a cause the controller text does not name a zone for');
    assert(/^The autotune finished without a result\. The kiln heated in a way that did not let its response speed be measured/.test(oc([], ['no_kprime']).text), 'L1: no_kprime has its own sentence');
    assert(oc(['not_soaked'], ['refused_aborted', 'refused_not_soaked']).missing[0].key === 'aborted', 'L2: refused_aborted wins over refused_not_soaked');
    const tcz = w.kcAzOutcome({ state: 'done', method: 'allzones', az_tuned_zones: [0], az_flag_names: ['not_soaked'], az_result: [{ zone: 0, kind: 'refused', flag_names: ['refused_not_soaked', 'tc_disturbed'] }] }, [1]).text;
    assert(tcz.indexOf('The thermocouple of zone 1 was disturbed: its reading jumped when its heater switched. This is the likely cause.') < tcz.indexOf('Before you run it again'), 'M2: the disturbed-thermocouple sentence comes before the advice');
    assert(w.kcAzOutcome({ state: 'done', method: 'allzones', az_tuned_zones: [0, 1], az_flag_names: [], az_result: [{ zone: 0, kind: 'full' }, { zone: 1, kind: 'refused', flag_names: ['refused_loop_weak'] }] }).noResult === false, 'mixed: a result in one zone is not "no result"');
  }

  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

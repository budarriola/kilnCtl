/* A heating run started off the dashboard continues there (zones_page.html start calls -> kcRunStarted in app.js),
 * main_page.html's run card shows status, Abort and the all-zones Accept / Discard, and zone tiles take their colour
 * from the same helper as every graph series.
 * Run: node firmware/KilnFW/App/test/test_run_dashboard.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const APP = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
const ZONES = fs.readFileSync(resolveDriverFile(DIR, 'zones_page.html'), 'utf8');
const WIZ = fs.readFileSync(resolveDriverFile(DIR, 'setup_wizard_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
// ---- app.js kcRunStarted
const store = {};
const win = { sessionStorage: { setItem: (k, v) => { store[k] = v; }, getItem: (k) => (k in store ? store[k] : null), removeItem: (k) => { delete store[k]; } } };
{
  const s = APP.indexOf('window.kcRunStarted = function'); const e = APP.indexOf('\n  };', s) + 5;
  vm.runInContext(APP.slice(s, e), vm.createContext({ window: win, Date, String }));
}
let navs = 0;
win.kcRunStarted('long run', () => { navs++; }, 'sweep');
assert(navs === 1 && store.kcRunNotice === 'long run' && store.kcRunKind === 'sweep' && Number(store.kcRunNoticeAt) > 0 && Number(store.kcRunAt) > 0, 'start success navigates; the warning, its time and the run kind are carried');
Object.keys(store).forEach((k) => delete store[k]);
win.kcRunStarted('', () => { navs++; });
assert(navs === 2 && !('kcRunNotice' in store) && !('kcRunKind' in store), 'no warning and no kind stores nothing');
// ---- zones page wiring: navigation only on success, button re-enabled on refusal
assert((ZONES.match(/kcRunStarted\(/g) || []).length === 3 && (ZONES.match(/kcRunNav, '(autotune|sweep)'\)/g) || []).length === 3, 'zones page: three start sites call kcRunStarted, each with a run kind');
assert(/if \(data\.ok\) \{ pollSweepStatus\(\); window\.kcRunStarted\([^)]*'sweep'\); \} else \{ sweepBtn\.disabled = false; \}/.test(ZONES), 'sweep start: polls then navigates only when ok; refusal stays and re-enables');
assert(/if \(r\.ok\) \{ azStartWarn = azStartWarning\(t\); window\.kcRunStarted[^}]*\} azBtn\.disabled = false;/.test(ZONES), 'all-zones start navigates only on HTTP ok; a non-OK reply re-enables the button');
assert(/if \(j && j\.ok\) \{ window\.kcRunStarted\(/.test(ZONES) && /atBtn\.disabled = false;\s*document\.getElementById\('atStatus'\)/.test(ZONES), 'single-zone start navigates only when ok; refusal re-enables');
assert(/azBtn\.disabled = true;/.test(ZONES) && /atBtn\.disabled = true;/.test(ZONES) && /sweepBtn\.disabled = true;/.test(ZONES), 'start buttons are disabled while the POST is in flight');
assert(WIZ.indexOf('kcRunStarted') < 0, 'setup wizard keeps its in-page sweep flow');
// ---- dashboard run card
const els = {};
['runCard', 'runCardNotice', 'runCardCtDrift', 'runCardCtNone', 'runCardText', 'runCardMsg', 'runAbortBtn', 'runAcceptBtn', 'runDiscardBtn', 'runDismissBtn', 'runZonesLink'].forEach((id) => {
  els[id] = { hidden: true, textContent: '', disabled: false, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k]; } };
});
let calls = [], answers = [], pollAt = 0, loadZ = 0, timers = [], timerFns = [];
const wdw = { kcSessionRole: 'admin', sessionStorage: win.sessionStorage };
require('./_kcdur_loader.js').loadKcDur(wdw);
wdw.kcConfirm = () => Promise.resolve(true);
const ctx = { window: wdw, JSON, Number, Math, Promise, Date, String, isNaN, Array, Object, console,
  setTimeout: (f, ms) => { timers.push(ms); timerFns.push(f); return timers.length; }, clearTimeout() {},
  document: { getElementById: (id) => els[id] },
  pollAutotune() { pollAt++; }, loadZones() { loadZ++; },
  fetch: (url, o) => { calls.push({ url, method: o && o.method, body: o && o.body }); const a = answers.length ? answers.shift() : { ok: true, text: '{}' };
    if (a.reject) return Promise.reject(a.reject);
    if (a.hang) return new Promise(() => {}); // a request that never answers
    return Promise.resolve({ ok: a.ok, status: a.ok ? 200 : (a.status || 409), text: () => Promise.resolve(a.text), json: () => Promise.resolve(JSON.parse(a.text)) }); } };
vm.createContext(ctx);
const start = MAIN.indexOf('// Run card: an autotune'); const end = MAIN.indexOf('function isAutotuneActive(state) {');
vm.runInContext(MAIN.slice(start, end), ctx);
const run = (c) => vm.runInContext(c, ctx);
const AZ_OK = { method: 'allzones', state: 'done', az_phase_name: 'relay', az_tuned_zones: [0], az_flag_names: [], az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100 }] };
const reset = () => { run('rcAtSeen = false; rcSwSeen = false; rcBusy = false; rcMsg = ""; rcNotice = ""; rcNoticeShown = false; rcLastAt = null; rcLastSw = null; rcSeq = 0; rcFastTimer = null;'); calls = []; answers = []; pollAt = 0; loadZ = 0; timers = []; timerFns = []; run("rcAsking = false;"); };
const J = JSON.stringify;
let finished = false;
process.on('exit', () => { if (!finished) { console.log('FAIL: the test did not finish: a request or dialog never settled'); process.exitCode = 1; } });
(async () => {
  let m = run('rcModel({state:"stepping",zone:1,elapsed_s:40},{state:"idle"},false,false)');
  assert(m.show && m.abort === '/api/autotune/abort' && /zone 2/.test(m.text) && /40 s/.test(m.text), 'single-zone run: status text and abort route');
  m = run('rcModel({state:"allzones",method:"allzones",az_phase_name:"relay",est_remaining_s:600},null,false,false)');
  assert(/relay phase/.test(m.text) && /10 min/.test(m.text) && !/\(allzones\)/.test(m.text) && /discards this autotune/.test(m.relayWarn), 'all-zones run: readable phase, no raw state, relay stop warning');
  m = run('rcModel({state:"allzones",method:"allzones",az_phase_name:"dwell",est_remaining_s:4800,az_dwell_max_left_s:10000,az_relay_need_s:4500,elapsed_s:20000},null,false,false)');
  assert(/^Holding until the heat settles\. The hold ends by about [0-9:]+ [AP]M( at|) .*at the latest, then about 1 h 15 min of testing\. The run finishes /.test(m.text) && !/phase/.test(m.text) && !/16 hour/.test(m.text), 'ATDWELL-A: a run in its hold says when the hold ends at the latest, the testing time and the finish, in plain words');
  m = run('rcModel({state:"allzones",method:"allzones",az_phase_name:"dwell",est_remaining_s:4800,elapsed_s:20000},null,false,false)');
  assert(/dwell phase, about 1 h 20 min left/.test(m.text), 'ATDWELL-A: a run without the hold figures (an older board) keeps the earlier text');
  m = run('rcModel({state:"idle"},{state:"running",zone_index:0,zones_done:0,zones_total:3},false,false)');
  assert(m.show && m.abort === '/api/zones/current_sweep/abort' && /zone 1/.test(m.text), 'current sweep: status and its abort route');
  m = run('rcModel(' + J(AZ_OK) + ',{state:"idle"},false,false)');
  assert(m.accept && m.discard && /not saved/.test(m.text), 'finished acceptable all-zones result offers Accept and Discard');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_flag_names: ['reach_stop'] })) + ',null,false,false)');
  assert(!m.accept && m.discard && m.link && /Accept is unavailable: the result is flagged/.test(m.text), 'flagged all-zones result: no Accept, reason and Zones link shown');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_flag_names: ['test_stop'], abort_reason: 'zone 3 or a neighbour: element weak or dead, or at its reachable maximum, pinned in the dwell' })) + ',null,false,false)');
  assert(!m.accept && /pinned in the dwell\)/.test(m.text) && /weak or dead element/.test(m.text) && !/no dwell/.test(m.text), 'M1: a DONE test stop shows the board reason and wording true for the dwell');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_flag_names: ['test_stop'] })) + ',null,false,false)');
  assert(!m.accept && /Accept is unavailable: the result is flagged/.test(m.text) && !/\(\)/.test(m.text), 'M1: a DONE test stop without a reason adds no empty parentheses');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_result: [{ zone: 0, kind: 'refused', kp: 0, ti_s: 0 }] })) + ',null,false,false)');
  assert(!m.accept && /no refused result/.test(m.text), 'a refused zone result blocks Accept');
  { // atplan: a planned result says what level it was taken at, in the user's unit; no sentence for other causes or equal levels
    wdw.kcUnit = { toDisplay: (c) => c, label: () => '\u00b0C' };
    const pl = (extra) => J(Object.assign({}, AZ_OK, { t_test_c: 1000, t_test_stated_c: 1105, az_flag_names: ['dwell_done', 't_test_planned'] }, extra || {}));
    m = run('rcModel(' + pl() + ',null,false,false)');
    assert(m.accept && /You asked for 1105 \u00b0C\. The run was predicted not to finish at that level inside the 16 hour limit, so it tested at 1000 \u00b0C\./.test(m.text), 'atplan: the dashboard result says the planned level, in the selected unit');
    wdw.kcUnit = { toDisplay: (c, k) => k === 'delta' ? c * 9 / 5 : c * 9 / 5 + 32, label: () => '\u00b0F' };
    m = run('rcModel(' + pl() + ',null,false,false)');
    assert(/You asked for 2021 \u00b0F\..* tested at 1832 \u00b0F\./.test(m.text), 'atplan: the same sentence in Fahrenheit');
    m = run('rcModel(' + pl({ t_test_c: 1105 }) + ',null,false,false)');
    assert(!/predicted not to finish/.test(m.text), 'atplan: no sentence when the levels agree');
    m = run('rcModel(' + pl({ az_flag_names: ['dwell_done', 't_test_planned', 'hr_fired'] }) + ',null,false,false)');
    assert(!/predicted not to finish/.test(m.text), 'atplan: the climb detector wins over planned');
    m = run('rcModel(' + pl({ az_flag_names: ['dwell_done', 't_test_planned', 't_test_budget'] }) + ',null,false,false)');
    assert(!/predicted not to finish/.test(m.text), 'atplan: the budget hold wins over planned');
    m = run('rcModel(' + pl({ az_flag_names: ['dwell_done', 't_test_planned', 'reach_stop'] }) + ',null,false,false)');
    assert(!/predicted not to finish/.test(m.text), 'atplan: a reach stop wins over planned');
    m = run('rcModel(' + pl({ az_flag_names: ['t_test_planned'] }) + ',null,false,false)');
    assert(!/predicted not to finish/.test(m.text), 'atplan: no sentence without a dwell (no test was taken)');
    wdw.kcUnit = undefined;
  }
  { // atrelay: saveable on request: the note, Accept offered; accepted: no note; blocked: no Accept, no note
    const NOTE = 'The relay step did not run (most often because the run ran out of time), so these values come from the hold at the test temperature alone. They were not cross-checked by the relay step and can be less accurate, more so on a small, fast kiln. You can save them, or discard them and run again at a lower test temperature.';
    const mkr = (names, extra) => Object.assign({}, AZ_OK, { az_save_on_request: true, az_flag_names: names, az_result: [{ zone: 0, kind: 'skipped', kp: 5, ti_s: 100 }] }, extra || {});
    m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'])) + ',null,false,false)');
    assert(m.accept && m.discard && m.text.indexOf(NOTE) >= 0 && !/Accept is unavailable/.test(m.text) && /not saved/.test(m.text), 'atrelay: saveable on request: note shown, Accept offered');
    m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped', 'relay_time'])) + ',null,false,false)');
    assert(m.accept && m.text.indexOf(NOTE) >= 0, 'atrelay: relay_time also');
    { // ATBOUND rule FB: a fall-back result (zone flag relay_fallback) shows its own note, a plain relay-skipped one does not
      const FBN = 'The relay test gave gains outside the safe range for at least one zone, so all zones use gains from the hold measurement only. They were not cross-checked by the relay test and can be less accurate. Save them if you want to use them.';
      m = run('rcModel(' + J(mkr(['dwell_done', 'relay_done', 'relay_skipped'], { az_result: [{ zone: 0, kind: 'skipped', kp: 5, ti_s: 100, flag_names: ['relay_fallback', 'tangent_l'] }] })) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(FBN) >= 0 && m.text.indexOf('The relay step did not run') < 0, 'FB: a fall-back result shows the fall-back note, not the relay-did-not-run note');
      m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'])) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(FBN) < 0, 'FB: a plain relay-skipped result shows no fall-back note');
    }
    { // ATHEADROOM P2: a zone flagged unconverged shows the plain sentence; a relay (full) result has its own save note, never the relay-did-not-run one
      const UCN = 'Zone 2\'s hold power had not clearly levelled off at the end of the hold, so its value is an estimate from the last part of the hold. Its gains can be less accurate.';
      const ucr = [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }, { zone: 1, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point', 'unconverged', 'some_future_flag_z'] }];
      m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done', 'some_future_flag'], az_result: ucr })) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(UCN) >= 0 && m.text.indexOf('not applied automatically') < 0 && m.text.indexOf('The relay step did not run') < 0, 'P2: an unconverged zone in a relay result: the sentence, no save note (it is accepted as usual), a newer flag is harmless');
      m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'], { az_result: [{ zone: 0, kind: 'skipped', kp: 5, ti_s: 100, flag_names: ['unconverged'] }] })) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(UCN.replace('Zone 2', 'Zone 1')) >= 0 && m.text.indexOf(NOTE) >= 0, 'P2: a hold-only result keeps the generic note and adds the sentence');
      m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'])) + ',null,false,false)');
      assert(m.text.indexOf('had not clearly levelled off') < 0, 'P2: no sentence without the flag');
      { // TCNOISE (c): a zone flagged tc_disturbed shows the plain sentence before the result is saved; flag only: accept, discard and the save notes are those of the same result without it
        const TDN = 'The numbers of zone 2 may be wrong because its thermocouple was disturbed: its reading jumped when its heater switched. Check the thermocouple, its tube and wires when the kiln is cold and unplugged.';
        const mkt = function (flags2) { return Object.assign({}, AZ_OK, { az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'], az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }, { zone: 1, kind: 'full', kp: 5, ti_s: 100, flag_names: flags2 }] }); };
        const mf = run('rcModel(' + J(mkt(['two_point', 'tc_disturbed', 'some_future_flag_z'])) + ',null,false,false)');
        const mc = run('rcModel(' + J(mkt(['two_point'])) + ',null,false,false)');
        assert(mf.text.indexOf(TDN) >= 0 && mc.text.indexOf('thermocouple was disturbed') < 0, 'TCNOISE: the result text names the disturbed zone; absent without the flag; a newer flag is harmless');
        assert(mf.accept === mc.accept && mf.discard === mc.discard && mf.text.replace(' ' + TDN, '') === mc.text, 'TCNOISE: flag only: accept, discard and the rest of the text are exactly those of the same result without it');
        const mh = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'], { az_result: [{ zone: 0, kind: 'skipped', kp: 5, ti_s: 100, flag_names: ['tc_disturbed'] }] })) + ',null,false,false)');
        assert(mh.accept && mh.text.indexOf('The numbers of zone 1 may be wrong') >= 0 && mh.text.indexOf(NOTE) >= 0, 'TCNOISE: a hold-only result keeps the generic note and adds the sentence');
      }
      m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'], az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }, { zone: 1, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point', 'unconverged', 'low_confidence'] }] })) + ',null,false,false)');
      assert(m.text.indexOf(UCN) >= 0 && m.text.indexOf('Low confidence for zone') < 0, 'M2: an unconverged zone with low_confidence shows the sentence, not the generic low-confidence reason');
      m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'], az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point', 'low_confidence'] }, { zone: 1, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point', 'unconverged', 'low_confidence'] }] })) + ',null,false,false)');
      assert(m.text.indexOf(UCN) >= 0 && m.text.indexOf('Low confidence for zone 1:') >= 0 && m.text.indexOf('Low confidence for zone 1, 2') < 0, 'M2: low_confidence on another zone keeps the generic reason for that zone only');
    }
    m = run('rcModel(' + J(AZ_OK) + ',null,false,false)');
    assert(m.accept && m.text.indexOf('The relay step did not run') < 0, 'atrelay: an accepted result shows no note');
    m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped', 'relay_limit'])) + ',null,false,false)');
    assert(!m.accept && m.text.indexOf('The relay step did not run') < 0 && /Accept is unavailable/.test(m.text), 'atrelay: relay_skipped plus another blocker: blocked, no note');
    m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped'], { az_save_on_request: false })) + ',null,false,false)');
    assert(!m.accept && m.text.indexOf('The relay step did not run') < 0, 'atrelay: without the server field no save is offered');
    m = run('rcModel(' + J(mkr(['dwell_done', 'relay_skipped', 'not_soaked'])) + ',null,false,false)');
    assert(!m.accept && m.text.indexOf('The relay step did not run') < 0, 'atrelay: not soaked: blocked, no note');
    m = run('rcModel(' + J(mkr(['relay_skipped'])) + ',null,false,false)');
    assert(!m.accept, 'atrelay: no dwell: blocked');
    { // atbudget2: a budget run is saveable on request with one note naming both levels in the user's unit
      const bud = (names, extra) => mkr(names, Object.assign({ t_test_c: 900, t_test_stated_c: 1000 }, extra || {}));
      wdw.kcUnit = { toDisplay: (c) => c, label: () => '\u00b0C' };
      m = run('rcModel(' + J(bud(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time'])) + ',null,false,false)');
      assert(m.accept && m.discard && /tested at 900 \S+ instead of 1000 \S+/.test(m.text) && /relay step did not run, so these values come from the hold at 900 \S+ alone/.test(m.text) && /save them, or discard them/.test(m.text) && !/Accept is unavailable/.test(m.text), 'atbudget2: budget run: note with both levels, Accept offered');
      assert((m.text.match(/relay step did not run/g) || []).length === 1 && m.text.indexOf(NOTE) < 0, 'atbudget2: one note, not stacked with the generic one');
      wdw.kcUnit = { toDisplay: (c, k) => k === 'delta' ? c * 9 / 5 : c * 9 / 5 + 32, label: () => '\u00b0F' };
      m = run('rcModel(' + J(bud(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time'])) + ',null,false,false)');
      assert(/tested at 1652 \S+ instead of 1832 \S+/.test(m.text), 'atbudget2: the note is in the user unit');
      wdw.kcUnit = { toDisplay: (c) => c, label: () => '\u00b0C' };
      m = run('rcModel(' + J(bud(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time'], { t_test_stated_c: null })) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(NOTE) >= 0 && m.text.indexOf('instead of') < 0, 'atbudget2: a budget result without the stated level shows the generic note, no "instead of"');
      wdw.kcUnit = undefined;
      m = run('rcModel(' + J(bud(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time'])) + ',null,false,false)');
      assert(m.accept && m.text.indexOf(NOTE) >= 0, 'atbudget2: without the unit helper the generic saveable note shows');
      ['reach_stop', 'relay_limit', 'relay_window', 'cp_stop', 'dwell_none', 'pinned_low', 'not_soaked'].forEach((x) => {
        m = run('rcModel(' + J(bud(['dwell_done', 't_test_budget', 'relay_skipped', x])) + ',null,false,false)');
        assert(!m.accept && m.text.indexOf('The run ran short of time') < 0 && /Accept is unavailable/.test(m.text), 'atbudget2: budget + ' + x + ' blocked, no note');
      });
      m = run('rcModel(' + J(bud(['t_test_budget', 'relay_skipped'])) + ',null,false,false)');
      assert(!m.accept, 'atbudget2: budget without a dwell blocked');
    }
  }
  // single-zone result (H2): no Discard/Accept, link, only after this page saw the run
  const SZ = { state: 'done', method: 'step', zone: 0 };
  m = run('rcModel(' + J(SZ) + ',null,true,false)');
  assert(m.show && !m.accept && !m.discard && m.dismiss && m.link && /Zones page/.test(m.text), 'single-zone result: review link and Dismiss, no Accept or Discard');
  m = run('rcModel(' + J(SZ) + ',null,false,false)');
  assert(!m.show, 'an old single-zone result this page did not see run is not shown');
  m = run('rcModel({state:"done",method:"relay",zone:0,relay_model_ok:false,relay_model_note:"noisy"},null,true,false)');
  assert(/gains only/.test(m.text) && /noisy/.test(m.text), 'relay result mentions the plant-model note');
  // cross-run flags (H3)
  reset(); ctx.window.kcSessionRole = 'admin';
  run('rcTrack({state:"stepping"},null)');
  assert(run('rcAtSeen') === true && run('rcSwSeen') === false, 'autotune active sets only the autotune flag');
  m = run('rcModel({state:"idle"},{state:"done"},rcAtSeen,rcSwSeen)');
  assert(!m.show, 'an autotune run seen does not make an old sweep result appear');
  run('rcTrack({state:"idle"},{state:"running"})');
  assert(run('rcAtSeen') === false && run('rcSwSeen') === true, 'idle autotune clears its flag; sweep active sets the sweep flag');
  m = run('rcModel({state:"done",method:"step",zone:0},{state:"done"},rcAtSeen,rcSwSeen)');
  assert(m.text.indexOf('Autotune') < 0 && /saved/.test(m.text), 'a sweep run seen does not make an old single-zone result appear');
  // sweep outcomes (M2)
  let t = run('rcSweepText({state:"failed",reason:"CT not installed"})');
  assert(/failed: CT not installed/.test(t) && !/saved/.test(t), 'sweep failed shows its reason, not saved');
  t = run('rcSweepText({state:"aborted",reason:"aborted"})');
  assert(/aborted: aborted/.test(t), 'sweep aborted shows its reason');
  t = run('rcSweepText({state:"done",ct_map_derived_mask:1,k_ct_derived_mask:1,summed_unmeasured_mask:0,nameplate_mismatch_mask:0})');
  assert(/The measured values were saved\./.test(t) && !/but:/.test(t), 'clean sweep says saved');
  t = run('rcSweepText({state:"done",ct_map_derived_mask:0,ct_map_reason:"no match",k_ct_derived_mask:0,summed_unmeasured_mask:6,nameplate_mismatch_mask:1})');
  assert(/CT map NOT derived \(no match\)/.test(t) && /CT scale NOT calibrated/.test(t) && /zone 2, 3 not measured -- re-sweep/.test(t) && /nameplate check: zone 1/.test(t) && /but:/.test(t), 'sweep advisories are not hidden behind "saved"');
  m = run('rcModel({state:"idle"},{state:"failed",reason:"x"},false,true)');
  assert(m.show && m.link && m.dismiss, 'a failed sweep always shows the Zones link');
  // warning notice: carried, shown, cleared when the run ends (L2)
  reset();
  win.sessionStorage.setItem('kcRunNotice', 'about 15 h of 16 h'); win.sessionStorage.setItem('kcRunNoticeAt', String(Date.now())); win.sessionStorage.setItem('kcRunKind', 'sweep'); win.sessionStorage.setItem('kcRunAt', String(Date.now()));
  run('rcBoot()');
  assert(run('rcNotice') === 'about 15 h of 16 h' && win.sessionStorage.getItem('kcRunNotice') === null && run('rcSweepFastUntil') > Date.now(), 'boot takes the warning once and arms fast sweep polling');
  run('rcLastAt = {state:"stepping",zone:0}; runCardRender()');
  assert(!els.runCardNotice.hidden && /15 h/.test(els.runCardNotice.textContent), 'start warning shown on the dashboard while the run is active');
  run('rcLastAt = {state:"idle"}; runCardRender()');
  assert(els.runCardNotice.hidden && run('rcNotice') === '', 'warning cleared once the run has ended');
  win.sessionStorage.setItem('kcRunNotice', 'old'); win.sessionStorage.setItem('kcRunNoticeAt', String(Date.now() - 61000));
  run('rcNotice = ""; rcBoot()');
  assert(run('rcNotice') === '', 'a warning older than 60 s is dropped');
  // Accept / Discard (all-zones)
  reset();
  run('rcLastAt = ' + J(AZ_OK));
  answers = [{ ok: true, text: '{"ok":true,"zones_written":2}' }];
  await run('runCardAccept()');
  assert(calls[0].url === '/api/autotune/accept' && calls[0].method === 'POST' && calls[0].body === '', 'Accept posts /api/autotune/accept');
  assert(/^Accepted: 2 zones were saved/.test(run('rcMsg')) && loadZ === 1 && pollAt === 1, 'Accept shows the server reply, reloads zones and re-polls');
  answers = [{ ok: true, text: '{"ok":true,"zones_written":1,"warning":"w1","coupling_note":true}' }];
  await run('runCardAccept()');
  assert(/1 zone was saved/.test(run('rcMsg')) && /\(w1\)/.test(run('rcMsg')) && /coupling data/.test(run('rcMsg')), 'Accept renders warning and coupling note');
  await run('runCardDiscard()');
  assert(calls.some((c) => c.url === '/api/autotune/abort' && c.method === 'POST'), 'Discard posts /api/autotune/abort');
  answers = [{ ok: false, status: 409, text: '{"error":"not acceptable"}' }];
  await run('runCardAccept()');
  assert(/Accept failed: not acceptable/.test(run('rcMsg')) && /Nothing was written/.test(run('rcMsg')), 'Accept refusal shown');
  answers = [{ ok: false, status: 500, text: 'plain text failure' }];
  await run('runCardAccept()');
  assert(/Accept failed: plain text failure/.test(run('rcMsg')), 'non-JSON error body falls back to the text');
  answers = [{ reject: { name: 'AuthCancelled' } }]; ctx.window.kcIsAuthCancelled = (e) => e && e.name === 'AuthCancelled';
  await run('runCardAccept()');
  assert(/Sign-in cancelled/.test(run('rcMsg')), 'cancelled sign-in is reported, nothing written');
  // stale poll ignored (L4)
  reset();
  const seq0 = run('rcSeq'); run('rcSeq++');
  run('runCardUpdate({state:"stepping"},' + seq0 + ')');
  assert(run('rcLastAt') === null, 'a poll response that started before the last POST is ignored');
  // abort + timers (M1)
  run('rcLastAt = {state:"stepping",zone:0}; runCardRender()');
  answers = [{ ok: true, text: '{"state":"stepping"}' }];
  await run('runCardAbort()');
  assert(calls.some((c) => c.url === '/api/autotune/abort' && c.method === 'POST'), 'Abort posts the abort route');
  reset(); run('runCardUpdate({state:"stepping",zone:0})');
  assert(timers.length === 1 && timers[0] === 5000, 'an active run polls every 5 s');
  reset(); run('runCardUpdate({state:"idle"})');
  assert(timers.length === 0, 'idle schedules no extra fast poll');
  // sweep polling cadence (M1) and non-admin path
  reset(); run('rcSweepFastUntil = 0'); await run('rcSweepTick()');
  assert(calls.length === 1 && calls[0].url === '/api/zones/current_sweep/status' && timers[0] === 30000, 'sweep status polled slowly (30 s) when no sweep is known');
  reset(); run('rcSweepFastUntil = Date.now() + 60000'); await run('rcSweepTick()');
  assert(timers[0] === 5000, 'sweep status polled every 5 s after a sweep start');
  reset(); ctx.window.kcSessionRole = 'viewer'; await run('rcSweepTick()');
  assert(calls.length === 0, 'non-admin: no sweep fetch');
  run('rcAtSeen = true; rcLastAt = {state:"stepping"}; rcClear()');
  assert(els.runCard.hidden && run('rcAtSeen') === false && run('rcLastAt') === null, 'non-admin: the card is cleared and hidden');
  ctx.window.kcSessionRole = 'admin';
  // pollAutotune drives the card from its own fetch (no second /api/autotune fetch)
  assert(/runCardUpdate\(st, rcStartSeq\)/.test(MAIN) && !/fetch\('\/api\/autotune'[^;]*\)[^;]*runCard/.test(MAIN.slice(start, end)), 'the run card uses pollAutotune\'s response, no extra /api/autotune fetch');
  // ---- zone tile colour == graph series colour (M4)
  {
    const c2 = vm.createContext({});
    vm.runInContext(MAIN.split('\n').find((l) => l.indexOf('const CH_COLORS') === 0).replace('const', 'var'), c2);
    ['chColor', 'zoneTileColor'].forEach((n) => vm.runInContext(extractFunction(MAIN, n), c2));
    // zone 0 reads channel 2, zone 1 channel 1 (zone != channel), J7 is zone 2
    const zones = [{ thermo_mask: 4, relay_mask: 1 }, { thermo_mask: 2, relay_mask: 2 }, { thermo_mask: 8, relay_mask: 4 }];
    const dels = {};
    const mk = () => ({ className: '', innerHTML: '', style: {}, children: [], appendChild(c) { this.children.push(c); }, addEventListener() {}, dataset: {} });
    const rc = { document: { createElement: mk, getElementById: (id) => (dels[id] = dels[id] || mk()) }, zonesCache: { zones }, window: { kcUnit: { fmt: (v) => String(v) } },
      isFiringActive: () => false, chColor: (n) => vm.runInContext('chColor(' + n + ')', c2), zoneTileColor: (a, b) => vm.runInContext('zoneTileColor(' + (a === null ? 'null' : a) + ',' + b + ')', c2),
      zoneName: (zi) => 'Zone ' + (zi + 1), faultText: () => 'x', console, lastChannelsData: null, lastJ7St: null, attachLongPress() {}, renderSafetyCard() { return null; }, renderCurrentCard() { return null; }, setTimeout, clearTimeout };
    vm.createContext(rc);
    ['relayNumbersForChannel', 'relayStatusHtml', 'singleZoneCtTag', 'zoneLoadTagsHtml', 'hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml', 'zoneIndexForChannel', 'j7ZoneRows', 'zoneOrderedRows', 'tcHeldTag', 'pidButtonHtml', 'renderChannels']
      .forEach((n) => vm.runInContext(extractFunction(MAIN, n), rc));
    rc.data = { thermo_ready: true, relays: [], safety_temp_c: 400, channels: [{ channel: 1, valid: true, temp_c: 250, cj_c: 20, fault_status: 0, spi_failed: false, stale: false, age_ms: 100 }, { channel: 2, valid: true, temp_c: 260, cj_c: 20, fault_status: 0, spi_failed: false, stale: false, age_ms: 100 }] };
    vm.runInContext('renderChannels(data, null)', rc);
    const tiles = [];
    const walk = (el) => { (el.children || []).forEach((c) => { tiles.push(c); }); };
    Object.keys(dels).forEach((k) => walk(dels[k]));
    const byName = {};
    tiles.forEach((t) => { const mm = /background:(#[0-9a-f]+)"[^>]*><\/span>(?:<span title="[^"]*">)?(Zone \d)/.exec(t.innerHTML); if (mm) byName[mm[2]] = { swatch: mm[1], border: t.style.borderLeft }; });
    // graph series colour for a zone: the idle dot (channel -> zone) and the firing/autotune line (zone index) both go through zoneTileColor
    const graph = (zi) => vm.runInContext('zoneTileColor(' + zi + ',' + zi + ')', c2);
    const dot = (ch) => vm.runInContext('zoneTileColor(' + (zones.findIndex((z) => z.thermo_mask & (1 << ch))) + ',' + ch + ')', c2);
    assert(Object.keys(byName).length === 3, 'tiles rendered for zones 1-3 (incl. the J7 zone)');
    let same = true;
    ['Zone 1', 'Zone 2', 'Zone 3'].forEach((n, zi) => { const t = byName[n]; if (!t || t.swatch !== graph(zi) || t.border !== '4px solid ' + graph(zi)) same = false; });
    assert(same, 'each tile swatch and left border equals its graph line colour (zone != channel and J7 zone)');
    assert(dot(2) === graph(0) && dot(1) === graph(1) && dot(3) === graph(2), 'idle-graph dot colour for a channel equals its zone tile colour');
    assert(!/chColor\(/.test(MAIN.slice(MAIN.indexOf('function drawIdleDots'), MAIN.indexOf('function drawIdleDots') + 6000).replace(/\/\/[^\n]*/g, '')), 'idle dots no longer use chColor directly');
    const body = MAIN.replace(/function chColor\([^\n]*\n/, '').replace(/function zoneTileColor\(zi, channel\) \{[\s\S]*?\n\}/, '').split('\n').filter((l) => !/^\s*(\/\/|\*)/.test(l)).join('\n');
    assert(!/[^\w.]chColor\(/.test(body.replace(/zoneTileColor\(/g, '')) || (body.match(/[^\w]chColor\(/g) || []).length === 0, 'no graph series or tile uses chColor directly (zoneTileColor only)');
    assert((MAIN.match(/zoneTileColor\(zi, zi\)/g) || []).length >= 6, 'firing and autotune zone lines use zoneTileColor');
  }

  // ---- second review fixes
  // MED-1: Discard sends dismiss=1, Abort sends no body, on both pages
  reset(); run('rcLastAt = ' + J(AZ_OK));
  await run('runCardDiscard()');
  assert(calls[0].url === '/api/autotune/abort' && calls[0].body === 'dismiss=1', 'dashboard Discard posts dismiss=1');
  assert(/getElementById\('azDiscardBtn'\)\.addEventListener\('click'[\s\S]{0,400}azDoDiscard\(st\)/.test(ZONES) && /function azDoDiscard[\s\S]{0,200}body: 'dismiss=1'/.test(ZONES), 'Zones page Discard posts dismiss=1');
  assert(!/getElementById\('azAbortBtn'\)\.addEventListener\('click'[\s\S]{0,200}dismiss/.test(ZONES), 'Zones page Abort sends no dismiss');
  // dashboard Abort: re-checks, posts only while the run is active; disabled while busy
  reset(); run('rcAtSeen = true; rcLastAt = {state:"stepping",zone:0}; runCardRender()');
  answers = [{ ok: true, text: 'ok: no run active' }];
  await run('runCardAbort()');
  assert(calls.filter((c) => c.method === 'POST').length === 1 && calls[0].url === '/api/autotune/abort' && calls[0].method === 'POST' && /already ended\. Nothing was aborted/.test(run('rcMsg')), 'Abort after the run ended: the plain abort is posted and the board reply "ok: no run active" is reported as ended');
  reset(); run('rcAtSeen = true; rcLastAt = {state:"stepping",zone:0}; runCardRender()');
  answers = [{ ok: true, text: 'ok' }];
  await run('runCardAbort()');
  assert(calls.filter((c) => c.method === 'POST').length === 1 && calls[0].url === '/api/autotune/abort' && calls[0].method === 'POST' && calls[0].body === undefined && run('rcMsg') === 'Abort sent.', 'Abort of a live run posts the abort route straight after OK, with no body and no re-check GET');
  run('rcBusy = true; runCardRender()');
  assert(els.runAbortBtn.disabled === true, 'Abort is disabled while busy');
  run('rcBusy = false');
  // M3: stop outcomes. The plain abort is posted straight after OK and reported from the board's reply; nothing may leave Abort disabled for good.
  {
    const setConfirm = (mode) => { ctx.window.kcConfirm = mode === 'missing' ? undefined : mode === 'throw' ? () => { throw new Error('x'); } : mode === 'reject' ? () => Promise.reject(new Error('x')) : () => Promise.resolve(mode === 'ok'); };
    const flush = async () => { for (let i = 0; i < 20; i++) await Promise.resolve(); };
    const settled = async (p) => { const ok = await Promise.race([p.then(() => true), (async () => { for (let i = 0; i < 60; i++) await Promise.resolve(); return false; })()]); if (!ok) assert(false, 'M3: a request that never answers never settled: Abort would stay disabled'); };
    const fire = () => { const fs2 = timerFns.slice(); timerFns = []; fs2.forEach((f) => f()); };
    const atAbort = async (answer, mode) => { reset(); setConfirm(mode || 'ok'); run('rcAtSeen = true; rcLastAt = {state:"stepping",zone:0}; runCardRender()'); answers = [answer]; const p = run('runCardAbort()'); await flush(); if (answer.hang) { fire(); } await settled(p); await flush(); };
    const idle = () => run('rcBusy') === false && run('rcAsking') === false && els.runAbortBtn.disabled === false;
    await atAbort({ ok: true, text: 'ok' }, 'reject');
    assert(calls.filter((c) => c.method === 'POST').length === 1 && calls[0].url === '/api/autotune/abort' && idle(), 'L6: kcConfirm rejecting counts as a broken dialog: the abort is sent and the card is usable');
    reset(); setConfirm('reject'); run('rcLastAt = {state:"done",az_result:[]}; runCardRender()'); answers = [{ ok: true, text: 'ok' }]; await run('runCardDiscard()'); await flush();
    assert(calls.length === 0 && run('rcAsking') === false, 'L6: a rejected dialog never discards a result');
    await atAbort({ ok: true, text: 'ok: no run active' });
    assert(/already ended/.test(run('rcMsg')) && calls.filter((c) => c.method === 'POST').length === 1 && idle(), 'M3: 200 "ok: no run active" reports the run ended after one plain POST');
    await atAbort({ ok: false, status: 500, text: '{"error":"boom"}' });
    assert(/Abort failed: boom/.test(run('rcMsg')) && !/already ended/.test(run('rcMsg')) && calls[0].method === 'POST' && idle(), 'M3: a 500 JSON reply is a failure, never "run ended"');
    await atAbort({ ok: false, status: 409, text: 'mode gate' });
    assert(/Abort failed: mode gate/.test(run('rcMsg')) && idle(), 'M3: a 409 reply is a failure');
    await atAbort({ reject: new Error('net') });
    assert(/Abort failed: could not reach the board/.test(run('rcMsg')) && idle(), 'M3: a network reject is reported, Abort stays usable');
    await atAbort({ hang: true });
    assert(/^No answer from the board\. Check the run state\.$/.test(run('rcMsg')) && idle(), 'M3: no answer: the POST times out, Abort is enabled again, and the message says the result is unknown (L5)');
    await atAbort({ ok: true, text: 'ok' }, 'missing');
    assert(calls.length >= 1 && calls[0].method === 'POST' && idle(), 'L4: kcConfirm missing: the abort goes out directly and the flag clears');
    await atAbort({ ok: true, text: 'ok' }, 'throw');
    assert(calls.length >= 1 && calls[0].method === 'POST' && idle(), 'L4: kcConfirm throwing: the abort goes out directly and the flag clears');
    await atAbort({ ok: true, text: 'ok' }, 'cancel');
    assert(calls.length === 0 && idle(), 'a cancelled dialog sends nothing');
    for (const mode of ['missing', 'throw']) { reset(); setConfirm(mode); run('rcLastAt = ' + J(AZ_OK)); await run('runCardDiscard()'); await flush(); assert(calls.length === 0 && run('rcAsking') === false, 'L4: Discard with kcConfirm ' + mode + ' does nothing and clears the flag'); }
    setConfirm('ok');
    // current sweep: the re-check skips the POST only on a good reply naming an ended state
    const swAbort = async (answer) => { reset(); run('rcSwSeen = true; rcLastSw = {state:"running",zone_index:0,zones_done:0,zones_total:3}; runCardRender()'); answers = [answer]; const p = run('runCardAbort()'); await flush(); if (answer.hang) { fire(); await flush(); } await settled(p); await flush(); };
    const swPost = () => calls.some((c) => c.method === 'POST' && c.url === '/api/zones/current_sweep/abort');
    await swAbort({ ok: true, text: '{"state":"done"}' });
    assert(!swPost() && /already ended/.test(run('rcMsg')) && idle(), 'M3: sweep re-check with an ended state posts nothing');
    await swAbort({ ok: true, text: '{"state":"running"}' });
    assert(swPost() && idle(), 'M3: sweep re-check running: the abort is posted');
    await swAbort({ ok: false, status: 500, text: '{"error":"x"}' });
    assert(swPost() && !/already ended/.test(run('rcMsg')), 'M3: sweep re-check 500: the abort is still posted');
    await swAbort({ ok: true, text: '{"error":"x"}' });
    assert(swPost(), 'M3: sweep re-check with an unknown state: the abort is still posted');
    await swAbort({ reject: new Error('net') });
    assert(swPost() && idle(), 'M3: sweep re-check reject: the abort is still posted');
    await swAbort({ hang: true });
    assert(swPost() && idle(), 'M3: sweep re-check with no answer times out (3 s) and the abort is posted');
    assert(timers.indexOf(3000) >= 0, 'M3: the sweep re-check limit is 3 s');
    reset();
  }
  // MED-2: a start less than 60 s old counts as seen
  reset();
  win.sessionStorage.setItem('kcRunKind', 'autotune'); win.sessionStorage.setItem('kcRunAt', String(Date.now()));
  run('rcBoot()');
  assert(run('rcAtSeen') === true && run('rcSwSeen') === false, 'autotune started <60 s ago: seen on boot');
  m = run('rcModel({state:"done",method:"step",zone:0},null,rcAtSeen,rcSwSeen)');
  assert(m.show && m.dismiss, 'a run that ended before the first poll still shows its result');
  reset(); win.sessionStorage.setItem('kcRunKind', 'sweep'); win.sessionStorage.setItem('kcRunAt', String(Date.now() - 61000));
  run('rcBoot()');
  assert(run('rcSwSeen') === false, 'a start older than 60 s is not treated as seen');
  reset(); win.sessionStorage.setItem('kcRunKind', 'sweep'); win.sessionStorage.setItem('kcRunAt', String(Date.now()));
  run('rcBoot()');
  assert(run('rcSwSeen') === true, 'sweep started <60 s ago: seen on boot');
  // MED-3: the flag lists of the two pages are the same
  {
    const grab = (src, a, b) => { const x = vm.createContext({}); const i = src.indexOf('var ' + a + ' = '); const j = src.indexOf('};', src.indexOf('var ' + b + ' = ')) + 2;
      const t = src.slice(i, j).replace(/\r/g, ''); vm.runInContext(t.replace(/var /g, 'this.'), x); return [x[a], x[b]]; };
    const ra = grab(MAIN, 'RC_FLAGGED', 'RC_FLAG_TEXT'); const za = grab(ZONES, 'AZ_FLAGGED', 'AZ_FLAG_TEXT');
    assert(ra[0].length > 5 && JSON.stringify(ra[0]) === JSON.stringify(za[0]), 'dashboard and Zones page blocking-flag lists are equal');
    assert(Object.keys(ra[1]).length > 5 && JSON.stringify(ra[1]) === JSON.stringify(za[1]), 'dashboard and Zones page flag texts are equal');
  }
  // LOW-1: Dismiss for a message or notice; message cleared when a new run is seen
  reset(); run('rcMsg = "Accepted: x"; rcLastAt = null; runCardRender()');
  assert(els.runDismissBtn.hidden === false, 'Dismiss is shown while a message is showing');
  run('runCardDismiss()');
  assert(run('rcMsg') === '' && els.runCard.hidden === true, 'Dismiss clears the message');
  run('rcMsg = "old"; rcTrack({state:"stepping"}, null)');
  assert(run('rcMsg') === '', 'a new active run clears the old message');
  // LOW-7: Dismiss clears only the shown result
  reset(); run('rcAtSeen = true; rcSwSeen = true; rcLastAt = {state:"done",method:"step",zone:0}; rcLastSw = {state:"done"}; runCardRender()');
  run('runCardDismiss()');
  assert(run('rcAtSeen') === false && run('rcSwSeen') === true, 'Dismiss drops the autotune result only');
  assert(/saved/.test(els.runCardText.textContent) && els.runCard.hidden === false, 'the pending sweep result is shown next');
  // LOW-5: restart and notes
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_restored: true, az_saved_at_s: 1800000000, az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['low_confidence'] }] })) + ',null,false,false)');
  assert(/from before the restart \(finished /.test(m.text) && /Low confidence for zone 1/.test(m.text) && /No loss model for zone 1/.test(m.text), 'done text carries the restart, low-confidence and no-loss-model notes');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['kp_clamped', 'low_confidence'] }] })) + ',null,false,false)');
  assert(/Gains limited for zone 1: .*No action needed/.test(m.text) && !/Low confidence for zone 1/.test(m.text), 'CKPT W: a kp_clamped zone shows the clamp note only, not the low-confidence note');
  m = run('rcModel(' + J(Object.assign({}, AZ_OK, { az_result: [{ zone: 0, kp: 5, ti_s: 100 }] })) + ',null,false,false)');
  assert(!/undefined/.test(m.text), 'a missing result kind does not print "undefined"');
  // LOW-2/3/4: tick schedules first; interval skips while fast timer pending; logout clears
  reset(); ctx.window.kcSessionRole = 'admin'; answers = [{ ok: true, text: '{"state":"idle"}' }];
  run('rcSweepFastUntil = 0'); const p = run('rcSweepTick()'); assert(timers[0] === 30000, 'the next sweep tick is scheduled before the fetch answers'); await p;
  assert(/setInterval\(function \(\) \{ if \(!rcFastTimer\) pollAutotune\(\); \}, 10000\)/.test(MAIN), 'the 10 s tick is skipped while the fast timer is pending');
  assert(/addEventListener\('kc-logout', runCardLogout\)/.test(MAIN), 'the card listens for logout');
  run('rcAtSeen = true; rcLastAt = {state:"stepping"}; runCardLogout()');
  assert(els.runCard.hidden && run('rcLastAt') === null, 'logout clears the card');
  ctx.window.kcSessionRole = 'viewer'; reset(); answers = [{ ok: true, text: '{"state":"done"}' }];
  await run('rcPollSweep()');
  assert(run('rcLastSw') === null, 'a sweep response is ignored when the session is not admin');
  ctx.window.kcSessionRole = 'admin';
  finished = true;
  console.log(`${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})();

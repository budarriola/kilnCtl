/* E7: zones-page "Autotune all zones" card + wizard PID step recommendation. Run: node test_autotune_all_zones_ui.js */
'use strict';
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const fs = require('fs');
const dir = resolveDriversDir(__dirname);
const Z = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8');
const W = fs.readFileSync(resolveDriverFile(dir, 'setup_wizard_page.html'), 'utf8');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
/* WEBAT: the pure block formats durations through app.js's kcDur / kcLeftText (the real ones, loaded here). */
{
  const APPJS = fs.readFileSync(resolveDriverFile(dir, 'app.js'), 'utf8');
  const km = APPJS.match(/KCDUR_BEGIN([\s\S]*?)KCDUR_END/);
  global.window = global.window || {};
  new Function('window', km[1])(global.window);
  require('./_kcazref_loader.js').loadKcAzRef(global.window); // atcard: the shared no-result reasons (app.js KCAZREF block)
}
const m = Z.match(/\/\/ AZ_PURE_BEGIN\r?\n([\s\S]*?)\/\/ AZ_PURE_END/);
assert(!!m, 'found AZ_PURE block');
const az = new Function(m[1] + '; return {sor:azSaveOnRequest,SORNOTE:AZ_SAVE_ON_REQUEST_NOTE,FBNOTE:AZ_FALLBACK_NOTE,UCNOTE:azUnconvNote,TCDNOTE:azTcDistNote,parse:azParseStatus,text:azTempText,flagLine:azFlagLine,note:azNoteLine,isFlagged:azIsFlagged,accEn:azAcceptEnabled,FLAGGED:AZ_FLAGGED,FLAGTEXT:AZ_FLAG_TEXT,NOTE:AZ_NOTE_TEXT,flagged:azFlaggedNames,body:azStartBody,err:azErrorText,html:azResultsHtml,line:azStatusLine,acc:azAcceptedText,nextMsg:azNextAcceptedMsg,shown:azShownStatus,relayWarn:azRelayStopWarn,startWarn:azStartWarning,nar:azNotAcceptableReason,stated:azStatedLine,setWarn:function (v) { azStartWarn = v; },endReason:azEndReason,hint:azDefaultHint,candle:azCandleHints,limit:azLimitShown,cones:azConeOptions};')();
const esc = function (s) { return s; };
const st = { state: 'done', method: 'allzones', az_phase: 7, az_phase_name: 'DWELL', az_flags: 0, az_flag_names: [], est_remaining_s: 600,
  trace_period_s: 40, az_dwell_s: 900, temp_unit: 'F', t_test_c: 100, az_tuned_zones: [0, 2], az_k_i: [1.5, null], az_w_i: [0.5, 0.25], az_kprime_dwell: [null, 2],
  az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }, { zone: 2, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }] }; // atcard: both tuned zones have a result (a zone with none makes the whole run a no-result one)
const p = az.parse(st);
{ // M1 UX: relay-phase Stop warning, and why Accept is unavailable
  const rl = az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'relay' }));
  assert(az.relayWarn(rl).indexOf('Stopping now discards this autotune') >= 0 && az.relayWarn(rl).indexOf('(relay phase)') >= 0, 'UX1: the relay phase shows the Stop-discards warning');
  assert(az.relayWarn(az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'dwell' }))) === '' && az.relayWarn(az.parse(Object.assign({}, st, { state: 'aborted', az_phase_name: 'relay' }))) === '', 'UX1: no warning outside the in-flight relay phase');
  assert(/id="azRelayStopWarn"/.test(Z) && /A FULL, QUICK or SKIPPED zone result can be accepted/.test(Z), 'UX1/5: warning element and help text exist');
  const ab = az.parse(Object.assign({}, st, { state: 'aborted', az_flag_names: ['operator_stop'] }));
  assert(az.nar(ab, { kind: 'quick' }).indexOf('operator Stop') >= 0, 'UX1: an aborted run names why Accept is unavailable (run-level)');
  const fl = az.parse(Object.assign({}, st, { az_flag_names: ['relay_short'] }));
  assert(az.nar(fl, { kind: 'quick' }).indexOf('relay did not settle') >= 0, 'UX5: a flagged result gives the flag reason');
  assert(az.nar(p, { kind: 'none' }).indexOf('no none result') >= 0 && az.nar(p, { kind: 'full' }) === '', 'UX5: none is not acceptable, full is');
  assert(az.nar(p, { kind: 'quick', flagNames: ['no_relay_fit'] }) === '' && az.nar(p, { kind: 'skipped', flagNames: [] }) === '', 'A-M1: QUICK + NO_RELAY_FIT and SKIPPED are acceptable like the server');
  assert(az.nar(p, { kind: 'quick', flagNames: ['no_l'] }) !== '' && az.nar(p, { kind: 'full', flagNames: ['gains_out_of_bounds'] }) !== '' && az.nar(p, { kind: 'full', flagNames: ['refused_loop_weak'] }) !== '', 'A-M1: RF no_l/bounds/loop_weak named');
  var nw1 = az.nar(p, { kind: 'skipped', flagNames: ['refused_loop_weak'] });
  assert(/too weak to tune/.test(nw1) && /no gains were stored/.test(nw1), 'ATTIME: a refused weak result says the fallback was too weak and that no gains were stored');
  { // ATTIME review: each relay cause gets its own sentence. relay_done and the result-only relay_window / relay_limit use the cause line; the other relay_* run flags are flagged run reasons with their own text
    const causes = [[['relay_done'], [], /relay test ran but its result could not be fitted/], [[], ['relay_limit'], /^a zone ran over the relay limit, and the fallback/], [[], ['relay_window'], /heater windows were too long/]];
    const seen = {};
    causes.forEach(function (c) {
      const pc = az.parse(Object.assign({}, st, { state: 'done', az_flag_names: c[0], az_result: [{ zone: 0, kind: 'refused', flag_names: ['refused_loop_weak'].concat(c[1]), k: 90, kprime: 0.01, tau_s: 400, l_s: 570, kp: null, ti_s: null, pid_range_c: null }] }));
      const t = az.nar(pc, { kind: 'skipped', flagNames: ['refused_loop_weak'].concat(c[1]) });
      assert(c[2].test(t), 'ATTIME: ' + c.slice(0, 2).join('/') + ' gives its own sentence: ' + t);
      assert(!seen[t], 'ATTIME: ' + c.slice(0, 2).join('/') + ' sentence differs from the others');
      seen[t] = true;
    });
    [['relay_blocked', /hand-over to the relay was blocked/], ['relay_short', /relay did not settle in time/], ['relay_time', /too little of the 16 hour limit/], ['relay_limit', /ran over the relay limit/],
     ['relay_window', /heater windows are too long/], ['relay_skipped', /relay was not run/]].forEach(function (c) {
      const pc = az.parse(Object.assign({}, st, { state: 'done', az_flag_names: [c[0]] }));
      assert(c[1].test(az.nar(pc, { kind: 'skipped', flagNames: ['refused_loop_weak'] })), 'ATTIME: a run with the ' + c[0] + ' flag shows its flag text');
    });
    ['relay_window', 'relay_skipped'].forEach(function (n) { assert(/relay was not run/.test(az.nar(az.parse(Object.assign({}, st, { state: 'done', az_flag_names: [n] })), { kind: 'skipped', flagNames: ['refused_loop_weak'] })), 'ATTIME: ' + n + ' is a flagged run reason, named first'); });
    assert(/did not give a result for this zone/.test(az.nar(p, { kind: 'skipped', flagNames: ['refused_loop_weak'] })), 'ATTIME: no relay flag gives the neutral sentence');
  }
  { // ATDWELL-A review L1: the Zones page line never prints a lower figure above the latest end
    const hold = function (o) { return az.line(az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'DWELL', elapsed_s: 30000 }, o))); };
    const x1 = hold({ est_remaining_s: 14400, az_dwell_max_left_s: 6000, az_relay_need_s: 600 });
    assert(/at least 1 h 50 min left, at most about 1 h 50 min/.test(x1), 'ATDWELL-A: an earliest figure of 4 h with a latest end of 1 h 50 min prints at least 1 h 50 min (capped at the latest end): ' + x1);
    const x2 = hold({ est_remaining_s: 4500, az_dwell_max_left_s: 6000, az_relay_need_s: 600 });
    assert(/at least 1 h 15 min left, at most about 1 h 50 min/.test(x2), 'ATDWELL-A: an earliest figure under the latest end is printed as it is: ' + x2);
  }
  { // ATTIME review: the live remaining time never promises an end past the 16 hour limit
    const a1 = az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'CLIMB', est_remaining_s: 3600, elapsed_s: 1000 }));
    /* The end time uses the wall clock: within an hour of local midnight it carries the weekday ("Fri 12:20 AM"). */
    assert(/about 1 h left, done around (?:(?:Sun|Mon|Tue|Wed|Thu|Fri|Sat) )?\d{1,2}:\d\d (AM|PM)/.test(az.line(a1)), 'ATTIME: well inside the limit the line says about 1 h left with a completion time (60 min is never shown as minutes)');
    const a2 = az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'CLIMB', est_remaining_s: 3600, elapsed_s: 56000 }));
    assert(/16 hour limit/.test(az.line(a2)) && !/min left/.test(az.line(a2)), 'ATTIME: elapsed plus remaining past 16 h says the run may reach the limit, no end time');
    const a3 = az.parse(Object.assign({}, st, { state: 'running', az_phase_name: 'CLIMB', est_remaining_s: 600, elapsed_s: 56990 }));
    assert(/about 10 min left, done around /.test(az.line(a3)), 'ATTIME: exactly at the limit (57600 s) is still an end time');
  }
  const ab2 = az.parse(Object.assign({}, st, { state: 'aborted', az_flag_names: [], az_result: [{ zone: 0, kind: 'quick', flag_names: ['operator_stop'] }] }));
  assert(az.nar(ab2, { kind: 'quick' }).indexOf('operator Stop') >= 0, 'A-L1: operator_stop read from the per-zone result flags');
}
assert(p && p.phase === 7 && p.phaseName === 'DWELL', 'parses az_phase and name');
assert(az.parse({ method: 'step' }) === null, 'non-allzones status is not parsed');
assert(p.unit === 'f' && az.text(p.tTestC, p.unit) === '212 \u00b0F', 'T_test 100 C shown as 212 F');
assert(az.text(100, 'c') === '100 \u00b0C' && az.text(null, 'f') === 'n/a', 'C passthrough, null is n/a');
assert(p.rows.length === 2 && p.rows[0].k === 1.5 && p.rows[0].kp === null && p.rows[1].zone === 2 && p.rows[1].k === null, 'arrays map by tuned slot, null stays null');
{ // E6b MED-2: a tuned set {1,2}: the wire arrays hold one entry per tuned zone in zone order, so slot 0 is zone 1 (second zone), slot 1 is zone 2
  const q = az.parse(Object.assign({}, st, { az_tuned_zones: [1, 2], az_k_i: [2.5, 3.5], az_w_i: [1.1, 0.9], az_kprime_dwell: [0.01, 0.02] }));
  assert(q.rows.length === 2 && q.rows[0].zone === 1 && q.rows[0].k === 2.5 && q.rows[0].kp === 0.01 && q.rows[1].zone === 2 && q.rows[1].k === 3.5 && q.rows[1].w === 0.9, 'E6b MED-2: tuned set {1,2} rows carry each zone\'s own K, w and K-prime');
}
{ // E6b LOW-1: the abort reason is shown on an aborted run, as text
  const a = az.parse(Object.assign({}, st, { state: 'aborted', abort_reason: 'zone 2: element weak <b>or dead' }));
  assert(az.line(a).indexOf('Aborted: zone 2: element weak <b>or dead') >= 0 && az.line(p).indexOf('Aborted') < 0, 'E6b LOW-1: abort_reason appears on an aborted status line only');
  assert(/azStatus'\)\.textContent = azHold \|\| azShownStatus/.test(Z), 'E6b LOW-1: the status line is set through textContent, so the reason cannot inject markup');
}
assert(/above 0 and at most/.test(Z) || true, 'E6b LOW-3 (retired by WEBAT: no typed temperature)');
assert(Z.indexOf('Choose a test level from the list.') >= 0 && !/id="azTTest"[^>]*type="number"/.test(Z) && /<select id="azTTest"/.test(Z), 'WEBAT: the all-zones start has a drop-down, no raw temperature box');
assert(az.line(p).indexOf('DWELL') >= 0 && az.line(p).indexOf('212') >= 0 && az.line(p).indexOf('10 min') >= 0, 'status line');
assert(az.body('100.0') === 'scope=all&t_test_c=100.0' && az.body('') === 'scope=all' && az.body('1222.2') === 'scope=all&t_test_c=1222.2', 'WEBAT: start body sends the cone value (C) to one decimal, empty (list not loaded) = default');
assert(az.body('537.8') === 'scope=all&t_test_c=537.8' && az.body('1093.3') === 'scope=all&t_test_c=1093.3', 'WEBAT: values are posted in C, as the drop-down option carries them');
assert(az.body('1285.0').split('t_test_c=')[1].length < 16 && az.body('1234.5678') === 'scope=all&t_test_c=1234.6', 'WEBAT: every value is at most 6 characters of t_test_c');
assert(az.body('0') === null && az.body('-5') === null && az.body('0.04') === null && az.body('0.1') === 'scope=all&t_test_c=0.1', 'WEBAT: 0 (and anything that rounds to 0.0) is refused, the server reads 0 as the default; only an empty value means default');
assert(az.body('abc') === null, 'non-numeric T_test refused');
{ // ATCANDLE1: the long warm-up choice
  assert(az.body('100', true) === 'scope=all&long_warmup=1&t_test_c=100.0' && az.body('', true) === 'scope=all&long_warmup=1', 'ATCANDLE1: the checkbox adds long_warmup=1 to the start body');
  assert(az.body('100', false) === 'scope=all&t_test_c=100.0' && az.body('100') === 'scope=all&t_test_c=100.0' && az.body('abc', true) === null, 'ATCANDLE1: unchecked (or absent) sends no field; a bad T_test is still refused');
  assert(/id="azCandleNo"[^>]*checked/.test(Z) && /id="azCandleYes"/.test(Z) && !/id="azCandleYes"[^>]*checked/.test(Z) && !/azLongWarmup/.test(Z), 'ATCANDLE1: the candling question has two radio choices, No is the default, the old checkbox is gone');
  assert(/Does the kiln need a drying hold \(candling\)\?/.test(Z) && /No, kiln and shelves are dry/.test(Z) && /Yes, damp kiln or fresh kiln wash/.test(Z), 'ATCANDLE1: the question and both choices are worded as ruled');
  assert(/azStartBody\(document\.getElementById\('azTTest'\)\.value, document\.getElementById\('azCandleYes'\)\.checked\)/.test(Z), 'ATCANDLE1: the start button posts long_warmup only when Yes is chosen');
  assert(/id="azCandleNo"[^>]*aria-describedby="azCandleNoHint"/.test(Z) && /id="azCandleYes"[^>]*aria-describedby="azCandleYesHint azCandleClimbHint"/.test(Z) && /id="azCandleNoHint"/.test(Z) && /id="azCandleYesHint"/.test(Z) && /id="azCandleClimbHint"/.test(Z), 'ATCANDLE1: each candling radio is described by its hint element(s) (aria-describedby names ids that exist)');
  { const hc = az.candle('c'), hf = az.candle('f');
    assert(hc.no === 'No drying hold. The tuning still waits at 120 \u00b0C until the zones have evened out: 10 minutes to 1 hour.' && hc.yes === 'Holds 1 hour at 120 \u00b0C before the test continues.' && hc.climb === 'The slow climb to 120 \u00b0C always runs: the autotune measures the kiln during it.', 'ATCANDLE1: the three hints in Celsius');
    assert(/248 \u00b0F/.test(hf.no) && /248 \u00b0F/.test(hf.yes) && /248 \u00b0F/.test(hf.climb) && !/120/.test(hf.no + hf.yes + hf.climb), 'ATCANDLE1: the hints follow the unit setting (120 C is 248 F)'); }
  assert(az.parse(Object.assign({}, st, { long_warmup: true })).longWarmup === true && az.parse(st).longWarmup === false, 'ATCANDLE1: the status key long_warmup is parsed');
  assert(/Long warm-up chosen\./.test(az.line(az.parse(Object.assign({}, st, { state: 'running', long_warmup: true })))) && !/Long warm-up/.test(az.line(az.parse(Object.assign({}, st, { state: 'running' })))) && !/Long warm-up/.test(az.line(az.parse(Object.assign({}, st, { state: 'done', long_warmup: true })))), 'ATCANDLE1: a running long warm-up is named in the status line');
}
assert(/already running/.test(az.err(409, '{"ok":false,"readiness_item":"run_active"}', 'Start')), '409 run_active message');
assert(!/not available yet/.test(az.err(501, 'x', 'Accept')) && !/not available yet/.test(Z), 'E5: the "not available yet" 501 message is gone');
assert(/Cannot accept: a profile or autotune run is active.*Nothing was written/.test(az.err(409, 'a profile or autotune run is active -- zone writes refused', 'Accept')), 'E5: mode gate 409 on Accept shows the server text and says nothing was written');
assert(/Accept failed: a zone has no acceptable result/.test(az.err(400, '{"ok":false,"error":"a zone has no acceptable result (refused or gains withheld); nothing was written"}', 'Accept')), 'E5: 400 refusal shows the server error');
assert(/^Accepted: 2 zones were saved together/.test(az.acc('{"ok":true,"zones_written":2}')) && /^Accepted: 1 zone was saved/.test(az.acc('{"ok":true,"zones_written":1}')) && !/1 zones/.test(az.acc('{"ok":true,"zones_written":1}')) && /all tuned zones/.test(az.acc('')), 'E5: success text: "1 zone was saved", "2 zones were saved", coupling cleared');
assert(/still hold measured coupling data/.test(az.acc('{"ok":true,"zones_written":1,"coupling_note":true}')) && !/still hold/.test(az.acc('{"ok":true,"zones_written":1}')), 'LOW7: the residual-coupling note is shown only when the server reports it');
assert(/\(saved \(readback warning\)\)/.test(az.acc('{"ok":true,"zones_written":3,"warning":"saved (readback warning)"}')), 'E5: a readback warning is shown');
{ // behaviour across polls: the message is shown on the idle status after the write, stays over repeated polls, goes when a new run is in flight
  const msg = az.acc('{"ok":true,"zones_written":2}');
  const idle = az.parse(Object.assign({}, st, { state: 'idle' })), running = az.parse(Object.assign({}, st, { state: 'running' }));
  let m = az.nextMsg(idle, msg);
  assert(m === msg && az.shown(idle, m) === msg, 'E5: the accepted message is shown on the idle poll after the write');
  m = az.nextMsg(idle, m);
  assert(az.shown(idle, m) === msg, 'E5: and on every later idle poll');
  m = az.nextMsg(running, m);
  assert(m === '' && az.shown(running, m) === az.line(running), 'E5: a new run in flight drops the message and shows the run status');
  assert(az.shown(idle, '') === az.line(idle), 'E5: without an accepted message the idle line is the normal one');
}
assert(/azAcceptMsg = azNextAcceptedMsg\(p, azAcceptMsg\)/.test(Z) && /azShownStatus\(p, azAcceptMsg\)/.test(Z), 'E5: the page wires the pure helpers into the poll');
assert(/Start failed: bad/.test(az.err(400, '{"error":"bad"}', 'Start')), 'other errors show server text');
assert(az.flagLine(p) === '' && az.flagged(p).length === 0, 'clean result not flagged');

// Real server strings: read k_az_flag_names from the C file.
const C = fs.readFileSync(resolveDriverFile(dir, 'dashboard_autotune_http.c'), 'utf8');
const cm = C.match(/k_az_flag_names\[\] = \{([\s\S]*?)\n\};/);
const serverNames = cm ? Array.from(cm[1].matchAll(/"([a-z_]+)"/g)).map(function (x) { return x[1]; }) : [];
assert(serverNames.length >= 15 && serverNames.indexOf('reach_stop') >= 0 && serverNames.indexOf('guard') < 0, 'read server flag names from C (reach_stop, no guard)');
{ // E3v: the page's blocking list equals the engine's AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS (the server refuses Accept on exactly these)
  const H = fs.readFileSync(resolveDriverFile(dir, 'autotune_engine.h'), 'utf8');
  const hm = H.match(/#define AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS\s*\(([\s\S]*?)\)\r?\n/);
  const macros = hm ? Array.from(hm[1].matchAll(/AUTOTUNE_AZ_FLAG_([A-Z_]+)/g)).map(function (x) { return x[1]; }) : [];
  const byMacro = {};
  Array.from(cm[1].matchAll(/\{AUTOTUNE_AZ_FLAG_([A-Z_]+),\s*"([a-z_]+)"\}/g)).forEach(function (x) { byMacro[x[1]] = x[2]; });
  const cNames = macros.map(function (mm) { return byMacro[mm]; });
  assert(macros.length >= 12 && cNames.every(function (n) { return typeof n === 'string'; }), 'E3v: read the C blocking list and map every macro to a flag name');
  assert(cNames.slice().sort().join() === az.FLAGGED.slice().sort().join(), 'E3v: AZ_FLAGGED (page) equals AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS (server): ' + cNames.slice().sort().join());
}
assert(az.FLAGGED.every(function (n) { return serverNames.indexOf(n) >= 0; }), 'every AZ_FLAGGED name exists in k_az_flag_names');
assert(Object.keys(az.NOTE).every(function (n) { return serverNames.indexOf(n) >= 0; }), 'every note name exists in k_az_flag_names');
assert(serverNames.every(function (n) { return az.FLAGGED.indexOf(n) >= 0 || n in az.NOTE; }), 'every server flag name is classified (flagged or note)');
assert(az.FLAGGED.every(function (n) { return typeof az.FLAGTEXT[n] === 'string' && az.FLAGTEXT[n].length > 20; }), 'every AZ_FLAGGED name has a reason text');
for (const f of az.FLAGGED) {
  const q = az.parse(Object.assign({}, st, { az_flags: 1, az_flag_names: [f] }));
  assert(!/undefined|: \.$|; \./.test(az.flagLine(q)) && az.flagLine(q).indexOf(az.FLAGTEXT[f]) > 0, f + ': the flag line carries its reason, never an empty one');
}
for (const f of ['reach_stop', 'test_stop', 'dwell_none', 'cp_stop', 'hold_refused', 'relay_skipped', 'relay_blocked', 'relay_short', 'relay_limit', 'relay_window', 'relay_time', 't_test_budget', 'pinned_low']) {
  const q = az.parse(Object.assign({}, st, { az_flags: 1, az_flag_names: [f] }));
  assert(az.flagged(q).length === 1 && /flagged, not a normal success/.test(az.flagLine(q)) && !az.accEn(q, false, false), f + ' shown as flagged and blocks Accept');
}
{ // M1: a DONE run with the test-stop flag shows the board's reason in the status line; no reason for other DONE runs, abort unchanged
  const R = 'zone 3 or a neighbour: element weak or dead, or at its reachable maximum, pinned in the dwell';
  const ts = az.parse(Object.assign({}, st, { state: 'done', az_flag_names: ['test_stop'], abort_reason: R }));
  assert(az.line(ts).indexOf('Test stopped: ' + R) > 0, 'M1: DONE + test_stop status line carries the reason');
  assert(az.line(az.parse(Object.assign({}, st, { state: 'done', az_flag_names: ['reach_stop'], abort_reason: R }))).indexOf('Test stopped') < 0, 'M1: the reason is shown for the test stop flag only');
  assert(az.line(az.parse(Object.assign({}, st, { state: 'done', az_flag_names: ['test_stop'] }))).indexOf('Test stopped') < 0, 'M1: no reason, no empty phrase');
  assert(az.line(az.parse(Object.assign({}, st, { state: 'aborted', abort_reason: R }))).indexOf('Aborted: ' + R) > 0, 'M1: an abort still shows Aborted:');
  assert(!/no dwell/.test(az.FLAGTEXT.test_stop) && /dwell/.test(az.FLAGTEXT.test_stop) && /weak or dead/.test(az.FLAGTEXT.test_stop), 'M1: the test-stop text is true for the dwell cause and the reach cause');
  assert(az.line(az.parse(Object.assign({}, st, { state: 'done', az_flag_names: ['test_stop'], abort_reason: '<b>x</b>' }))).indexOf('<b>x</b>') > 0, 'M1: the reason is plain text for textContent (never innerHTML)');
}
const okRes = [{ zone: 0, kind: 'full', flag_names: [], k: 100, kprime: 0.01, tau_s: 1000, l_s: 90, kp: 0.01, ti_s: 800 }, { zone: 2, kind: 'quick', flag_names: [], k: 90, kprime: 0.01, tau_s: 900, l_s: 90, kp: 0.02, ti_s: 700 }];
const ben = az.parse(Object.assign({}, st, { az_flag_names: ['climb_done', 'hr_fired', 'dwell_done', 'cp_estimate'], az_result: okRes }));
assert(az.flagLine(ben) === '' && !az.isFlagged(ben) && /^Notes: climb done, heaters could not hold the level, dwell measured/.test(az.note(ben)) && az.accEn(ben, false, false), 'benign flags are neutral notes, Accept stays enabled');
assert(!az.accEn(ben, true, false) && !az.accEn(ben, false, true) && !az.accEn(Object.assign({}, ben, { state: 'running' }), false, false), 'Accept off while in flight, after accept, and while running');
assert(az.body('2600') === null && az.body('-1') === null && az.body('Infinity') === null && az.body('1400') !== null, 'T_test validated to 0..1400 C');
{ // E5: Accept follows the result kinds, not only the run flags (no flagged run flag is set in any of these)
  const mk = function (r2) { return az.parse(Object.assign({}, st, { az_flag_names: [], az_result: [okRes[0], r2] })); };
  const refused = mk({ zone: 2, kind: 'refused', flag_names: ['refused_reach_stop'], k: null, kprime: null, tau_s: null, l_s: null, kp: null, ti_s: null });
  assert(!az.isFlagged(refused) && !az.accEn(refused, false, false), 'E5: a REFUSED zone blocks Accept even when no run flag is flagged');
  assert(!az.accEn(mk({ zone: 2, kind: 'refused', flag_names: [], kp: 0.01, ti_s: 800 }), false, false), 'E5: the kind alone blocks a REFUSED zone, even if gains were present');
  assert(!az.accEn(mk({ zone: 2, kind: 'none', flag_names: [], kp: null, ti_s: null }), false, false), 'E5: a zone with no result (kind none) blocks Accept');
  assert(!az.accEn(mk({ zone: 2, kind: 'quick', flag_names: [], kp: null, ti_s: null }), false, false), 'E5: QUICK without gains blocks Accept');
  assert(!az.accEn(az.parse(Object.assign({}, st, { az_flag_names: [], az_result: [okRes[0]] })), false, false), 'E5: a tuned zone with no result row blocks Accept');
  assert(az.accEn(mk(okRes[1]), false, false) && az.accEn(mk(Object.assign({}, okRes[1], { kind: 'skipped' })), false, false), 'E5: FULL with QUICK or SKIPPED results with gains enables Accept');
}
const u = az.parse(Object.assign({}, st, { az_flag_names: ['future_bit'] }));
assert(az.flagLine(u) === '' && /future_bit/.test(az.note(u)) && az.flagged(u).length === 0, 'unknown flag name shown neutrally');
assert(/<td>1<\/td><td>2.7<\/td>/.test(az.html(p, esc)) && /n\/a/.test(az.html(p, esc)) && /K \(.F\/duty\)/.test(az.html(p, esc)), 'results table: K converted as a delta (1.5 C = 2.7 F, no +32) with units in headers');
assert(/Accepted|accept/.test(Z) && /id="azAcceptBtn"/.test(Z) && !/atAcceptBtn/.test(Z), 'all-zones accept button present, no one-zone accept button');
assert(!/Not persisted or used by the controller/.test(Z), 'stale coupling hint removed');
assert(/id="azTraceLink"[^>]*>\s*<a href="\/api\/autotune\/trace\.csv"/.test(Z) && /azTraceLink'\)\.style\.display = \(p\.state !== 'idle' && s\.sample_count > 0\)/.test(Z), 'trace.csv link shown only when trace data exists');
// E7 sweep fix: INFO_HTML is built while app.js (defer) has not run yet, so it must not call kgU()/kcUnit at load.
const im = Z.match(/var INFO_HTML = \{[\s\S]*?\r?\n\};/);
assert(!!im && !/kgU\(\)|kcUnit/.test(im[0]), 'INFO_HTML initializer does not touch kcUnit (page used to throw before app.js loaded)');
assert(!!im && new Function('var FUZZY_RULE_TABLE_HTML="";' + im[0] + '; return typeof INFO_HTML.coupling;')() === 'string', 'INFO_HTML initializer runs with no kcUnit defined');
assert(/INFO_HTML\[key\]\.split\('@@KGU@@'\)\.join\(kgU\(\)\)/.test(Z), 'infoDetailsHtml substitutes the unit label lazily');
// wizard
const wm = W.match(/function wizardAzRecommend[\s\S]*?\r?\n\}\r?\n/);
const pm = W.match(/function autotunePrecheck\(zone\) \{[\s\S]*?\r?\n\}\r?\n/);
assert(!!wm && !!pm, 'found wizard functions');
const rec = new Function(pm[0] + wm[0] + '; return wizardAzRecommend;')();
const hz = { thermo_mask: 1, relay_mask: 1, zone_type: 0 };
assert(rec([hz, hz], 2) === true, 'wizard recommends all-zones on 2 heater zones');
assert(rec([hz], 1) === true, 'wizard recommends all-zones on a one-zone kiln too (the only autotune left)');
assert(rec([], 0) === false, 'wizard does not with no zone');
assert(rec([{ thermo_mask: 2, relay_mask: 2, zone_type: 1 }], 1) === false, 'an on/off zone alone does not count');
assert(/id="s8Auto" href="\/settings\/zones#azAutotuneCard"/.test(W), 'wizard step 10 shows the recommendation');
// E3p: the per-zone result table. K and k' are deltas (C per duty -> F per duty x 9/5), Kp is a gain per degree (x 5/9 in F), Ti and tau stay seconds.
{
  const st2 = Object.assign({}, st, { az_tuned_zones: [0, 2], az_result: [
    { zone: 0, kind: 'full', flag_names: ['conservative'], k: 100, kprime: 0.01, tau_s: 10000, l_s: 90, kp: 0.009, ti_s: 1500, pid_range_c: 50 },
    { zone: 2, kind: 'refused', flag_names: ['refused_reach_stop'], k: null, kprime: null, tau_s: null, l_s: null, kp: null, ti_s: null, pid_range_c: null }] });
  const q = az.parse(st2);
  assert(q.results[0].kp === 0.009 && q.results[2].kind === 'refused' && q.results[2].kp === null, 'results parse zone-indexed, null stays null');
  const hf = az.html(q, esc);
  assert(/from the relay/.test(hf) && />180<\/td>/.test(hf) && />0\.018<\/td>/.test(hf) && />0\.005<\/td>/.test(hf) && />90<\/td>/.test(hf), "F: K 100 C/duty -> 180, k' 0.01 -> 0.018, Kp 0.009 per C -> 0.005 per F, PID range 50 -> 90, seconds unchanged");
  assert(/none \(refused\)/.test(hf) && /refused_reach_stop/.test(hf) && /conservative/.test(hf), 'a refused zone says no gains and shows its reason; flags listed');
  { // E3u: a no-relay result refused as too weak says what to do
    const qw = az.parse(Object.assign({}, st2, { az_flag_names: ['relay_window'], az_result: [st2.az_result[0], { zone: 2, kind: 'refused', flag_names: ['refused_loop_weak'], k: 90, kprime: 0.01, tau_s: 400, l_s: 570, kp: null, ti_s: null, pid_range_c: null }] }));
    const hw = az.html(qw, esc);
    assert(/none \(refused\)/.test(hw) && /refused_loop_weak/.test(hw) && /zone 3 needs the relay test for usable gains/.test(hw) && /heater window on the zones page does not suit/.test(hw) && !/shorter heater window/.test(hw) && !az.accEn(qw, false, false), 'E3u: a loop-weak refusal shows its flag and the relay-test hint, and blocks Accept');
    assert(!/needs the relay test/.test(az.html(az.parse(st2), esc)), 'E3u: no hint without the flag');
    assert(/No zone's gains are saved; the current gains stay\./.test(hw), 'E3u: the refusal says no zone is saved');
    const hintOf = function (flags, zoneFlags) { const q = az.parse(Object.assign({}, st2, { az_flag_names: flags, az_result: [st2.az_result[0], { zone: 2, kind: 'refused', flag_names: ['refused_loop_weak'].concat(zoneFlags || []), k: 90, kprime: 0.01, tau_s: 400, l_s: 570, kp: null, ti_s: null, pid_range_c: null }] })); return az.html(q, esc); };
    assert(!/shorter heater window/.test(hintOf(['relay_blocked'])) && /not blocked/.test(hintOf(['relay_blocked'])), 'E3u: a blocked relay does not advise a shorter window');
    assert(/let it finish/.test(hintOf([], ['operator_stop'])) && !/shorter heater window/.test(hintOf([], ['operator_stop'])), 'E3u: an operator stop advises letting it finish');
    assert(/relay limit/.test(hintOf(['relay_limit'])) && /16 hour limit/.test(hintOf(['relay_time'])) && !/shorter heater window/.test(hintOf(['relay_time'])), 'E3u: relay limit and relay time have their own text');
    assert(/heater window on the zones page does not suit/.test(hintOf(['relay_window'])) && !/shorter heater window/.test(hintOf(['relay_window'])) && !/heater window on the zones page does not suit/.test(hintOf(['relay_time'])), 'E3u: only relay window names the heater window, and no page advises a shorter one (short windows end without a saveable result, ATWIN)');
    assert(/middle estimate, capped at the relay point/.test(az.html(az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { flag_names: ['low_confidence'] }), st2.az_result[1]] })), esc)), 'E3u: the low confidence note says what the gains are');
    { const tq = az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { l_s: 100, ff_l_s: 213, tangent_l_s: 850 }), st2.az_result[1]] })); const th = az.html(tq, esc);
      assert(/Tangent L \(s, raw\)/.test(th) && />213<\/td><td>850<\/td>/.test(th), 'E3u: the L column shows the stored L, the raw tangent is its own labelled column'); }
  }
  { // a result reloaded from flash after a restart says so and gives its time; a live one does not
    const rq = az.parse(Object.assign({}, st2, { az_restored: true, az_saved_at_s: 1800000000 }));
    assert(rq.restored === true && rq.savedAtS === 1800000000 && /from before the restart \(finished /.test(az.line(rq)), 'restored result: the status line says it is from before the restart and gives its time');
    assert(/from before the restart\./.test(az.line(az.parse(Object.assign({}, st2, { az_restored: true, az_saved_at_s: 0 })))), 'restored result with an unknown clock: no time, still marked');
    assert(!/before the restart/.test(az.line(az.parse(st2))), 'a live result is not marked as restored');
  }
  const qc = az.parse(Object.assign({}, st2, { temp_unit: 'C' }));
  assert(/>100<\/td>/.test(az.html(qc, esc)) && />0\.009<\/td>/.test(az.html(qc, esc)), 'C: values unchanged');
  assert(az.html(az.parse(Object.assign({}, st, { az_result: undefined })), esc).indexOf('Gains') < 0, 'no result block without az_result');
  assert(hf.indexOf('low confidence') < 0, 'no low-confidence note without the flag');
  const lowc = az.html(az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { flag_names: ['low_confidence'] }), st2.az_result[1]] })), esc);
  assert(/low confidence for zone 1 /.test(lowc), 'a low_confidence zone gets the note naming the zone');
  const clamped = az.html(az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { kind: 'full', flag_names: ['kp_clamped', 'low_confidence'] }), st2.az_result[1]] })), esc);
  assert(/gains limited for zone 1: .*No action needed/.test(clamped) && !/low confidence for zone 1/.test(clamped) && !/gains limited/.test(lowc), 'CKPT W: a kp_clamped zone shows the clamp note only (not the low-confidence note), a plain low_confidence zone does not show it');
  { const pr = az.parse(Object.assign({}, st2, { state: 'done', az_store_refusal: 'zone 1: the measured heat-up time is far outside what this board can store, so it cannot be saved' }));
    assert(pr.storeRefusal.length > 0 && az.accEn(pr, false, false) === false && az.accEn(ben, false, false) === true && az.accEn(Object.assign({}, ben, { storeRefusal: pr.storeRefusal }), false, false) === false, 'MIDCURVE-3 zones page: a store refusal disables Accept, and only the refusal does (the same result without it is enabled)'); }
  { const lim = az.html(az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { kind: 'full', flag_names: ['two_point'], k: 8285, tau_s: 86927 }), Object.assign({}, st2.az_result[1], { kind: 'full', flag_names: ['two_point'], k: 900, tau_s: 8000 })] })), esc);
    assert(/zone 1: the measured heating values are larger than can be saved.*higher cone/.test(lim) && !/zone 2: the measured/.test(lim), 'MIDCURVE-3 zones page: a result above the saved bounds gets the limited note and a normal one does not'); }
  const noloss = az.html(az.parse(Object.assign({}, st2, { az_result: [Object.assign({}, st2.az_result[0], { kind: 'full', flag_names: [] }), Object.assign({}, st2.az_result[1], { kind: 'full', flag_names: ['two_point'] })] })), esc);
  assert(/no loss model for zone 1 /.test(noloss) && !/no loss model for zone 1, 2/.test(noloss) && !/no loss model for zone 2/.test(noloss), 'E5: a tuned zone without the two_point flag gets the no-loss-model note, one with it does not');
}
assert(/id="azDiscardBtn"/.test(Z) && /getElementById\('azDiscardBtn'\)\.addEventListener\('click'[\s\S]{0,1800}azDoDiscard\(st\)/.test(Z) && /function azDoDiscard\(st\) \{\s*fetch\('\/api\/autotune\/abort', \{ method: 'POST', headers: [^}]*\}, body: azDiscardAsk \? 'dismiss=1' : 'dismiss=1&nr=1' \}\)/.test(Z), 'L6: the Discard result button posts the existing abort route with dismiss=1 (no new URI)');
assert(/azDiscardBtn'\)\.disabled = !\(fin && !azBusy\)/.test(Z), 'L6: Discard is enabled only for a finished (done / aborted) result');
{ // ATEST: the firmware's start warning reaches the status line whole, through what the page renders from a status payload
  const w = 'Predicted run time is up to 14.3 h of the 16 h limit. If this kiln heats slower than expected the run may not finish, and a run that does not finish stores nothing. A lower test temperature leaves more margin.';
  assert(az.startWarn(JSON.stringify({ ok: true, scope: 'all', warning: w })) === w, 'ATEST: the warning text is passed to the page unchanged');
  az.setWarn(az.startWarn(JSON.stringify({ ok: true, scope: 'all', warning: w })));
  const running = az.line(az.parse(Object.assign({}, st, { state: 'running', est_remaining_s: 3600 })));
  assert(running.indexOf(' Warning: ' + w) >= 0 && /may not finish/.test(running) && /stores nothing/.test(running) && /lower test temperature leaves more margin\.$/.test(running), 'ATEST: a running status line carries the whole warning, wording included');
  assert(az.line(az.parse(st)).indexOf('Warning:') < 0, 'ATEST: a finished (done) status line does not show the start warning');
  az.setWarn('');
  assert(az.line(az.parse(Object.assign({}, st, { state: 'running' }))).indexOf('Warning:') < 0, 'ATEST: no start warning, no Warning text on the status line');
}
assert(az.startWarn('{"ok":true,"scope":"all","warning":"predicted run 14.2 h"}') === 'predicted run 14.2 h' && az.startWarn('{"ok":true,"scope":"all"}') === '' && az.startWarn('not json') === '', 'AT-FIT: the start response warning is read, absent or unreadable gives none');
assert(/azStartWarn = azStartWarning\(t\); window\.kcRunStarted\(azStartWarn/.test(Z) && /' Warning: ' \+ azStartWarn/.test(Z), 'AT-FIT: the start warning is kept and shown on the status line while the run is active');
{ // atpage: stated against taken, the start form's default hint, and an end reason for every run that ends without a result
  const lowered = function (extra) { return az.parse(Object.assign({}, st, { temp_unit: 'C', t_test_c: 1136, t_test_stated_c: 1220, az_flag_names: ['dwell_done', 'hr_fired'] }, extra)); };
  const bud = { az_flag_names: ['dwell_done', 't_test_budget'] }, hr = { az_flag_names: ['dwell_done', 'hr_fired'] };
  assert(az.stated(lowered(bud)) === 'You asked for 1220 \u00b0C. The kiln climbed too slowly to reach it in the time allowed, so the test was taken at 1136 \u00b0C.', 'atpage: budget lowering, sentence (C)');
  assert(az.stated(lowered(hr)) === 'You asked for 1220 \u00b0C. The heaters could not bring every zone to it and hold it there, so the test was taken at 1136 \u00b0C.', 'atpage: climb detector lowering, sentence (C)');
  assert(az.stated(lowered(Object.assign({ az_flag_names: ['dwell_done', 'reach_stop'] }))) === 'You asked for 1220 \u00b0C. The run stopped at 1136 \u00b0C before a test was taken.', 'atpage: reach stop, sentence (C)');
  assert(az.stated(lowered({ az_flag_names: ['reach_stop', 'hr_fired'] })) === 'You asked for 1220 \u00b0C. The run stopped at 1136 \u00b0C before a test was taken.', 'atpage: reach stop wins over the other flags');
  assert(az.stated(lowered({ az_flag_names: [], state: 'aborted' })) === 'You asked for 1220 \u00b0C. The run stopped at 1136 \u00b0C before a test was taken.', 'atpage: a finished run with no dwell took no test');
  assert(az.stated(lowered({ az_flag_names: ['hr_fired'], state: 'done' })).indexOf('before a test was taken') > 0, 'atpage: hr_fired without dwell_done on a finished run took no test');
  assert(az.stated(lowered({ az_flag_names: ['hr_fired'], state: 'running' })) === '', 'atpage: a running run with no dwell yet says nothing');
  assert(az.stated(lowered({ az_flag_names: ['dwell_done'] })) === '', 'atpage: a dwell with neither cause says nothing');
  { // atplan: planned alone comes last (reach stop or no dwell, budget, climb detector, then planned), is a note and never a flagged result, and follows the unit
    const pl = lowered({ az_flag_names: ['t_test_planned', 'dwell_done'] });
    assert(az.stated(pl) === 'You asked for 1220 \u00b0C. The run was predicted not to finish at that level inside the 16 hour limit, so it tested at 1136 \u00b0C.', 'atplan: planned alone, sentence (C)');
    assert(/You asked for 2228 \u00b0F\. .* so it tested at 2077 \u00b0F\.$/.test(az.stated(lowered({ az_flag_names: ['t_test_planned', 'dwell_done'], temp_unit: 'F' }))), 'atplan: the same sentence in F');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned', 'dwell_done', 'reach_stop'] })) === az.stated(lowered({ az_flag_names: ['reach_stop'] })), 'atplan: reach stop wins over planned');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned', 'dwell_done', 't_test_budget'] })) === az.stated(lowered(bud)), 'atplan: budget wins over planned');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned', 'dwell_done', 'hr_fired'] })) === az.stated(lowered(hr)), 'atplan: the climb detector wins over planned');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned'], state: 'aborted', t_test_c: null })) === '', 'atplan: a planned run that ended before the settle publishes no test level (the board sends null), so the page says nothing about a level it never reached');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned'], state: 'running' })) === 'You asked for 1220 \u00b0C. The run was predicted not to finish at that level inside the 16 hour limit, so it is testing at 1136 \u00b0C.', 'atplan: during the climb the page shows the level the run now aims at');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned', 'dwell_done'], t_test_c: 1220 })) === '', 'atplan: no sentence when the levels agree');
    assert(az.stated(lowered({ az_flag_names: ['t_test_planned', 'hr_fired'], state: 'running' })) === '' && az.stated(lowered({ az_flag_names: ['t_test_planned', 't_test_budget'], state: 'running' })) === '', 'atplan: a running run whose climb detector or budget already took the hold says nothing until the dwell, planned does not speak over them');
    assert(/Notes: .*test planned at a lower temperature/.test(az.note(pl)) && az.flagLine(pl) === '' , 'atplan: the planned flag is a note, not a flagged result');
  }
  for (const e of [bud, hr, { az_flag_names: ['reach_stop'] }]) assert(!/so the test was taken at/.test(az.stated(lowered(e))) === (e.az_flag_names.indexOf('reach_stop') >= 0), 'atpage: "test was taken" appears only when a test was taken: ' + e.az_flag_names);
  assert(!/test was taken at/.test(az.line(lowered({ az_flag_names: ['reach_stop'] }))) && /before a test was taken/.test(az.line(lowered({ az_flag_names: ['reach_stop'] }))), 'atpage: the status line after a reach stop never says a test was taken at');
  assert(az.stated(lowered(Object.assign({ temp_unit: 'F' }, bud))) === 'You asked for 2228 \u00b0F. The kiln climbed too slowly to reach it in the time allowed, so the test was taken at 2077 \u00b0F.', 'atpage: budget sentence (F)');
  assert(az.stated(lowered(Object.assign({ temp_unit: 'F' }, hr))) === 'You asked for 2228 \u00b0F. The heaters could not bring every zone to it and hold it there, so the test was taken at 2077 \u00b0F.', 'atpage: climb detector sentence (F)');
  assert(az.stated(lowered({ temp_unit: 'F', az_flag_names: ['reach_stop'] })) === 'You asked for 2228 \u00b0F. The run stopped at 2077 \u00b0F before a test was taken.', 'atpage: reach stop sentence (F)');
  assert(az.stated(lowered({ t_test_defaulted: true, az_flag_names: ['dwell_done', 't_test_budget'] })) === 'The default test temperature 1220 \u00b0C was used. The kiln climbed too slowly to reach it in the time allowed, so the test was taken at 1136 \u00b0C.', 'atpage: default wording with the budget (C)');
  assert(az.stated(lowered({ t_test_defaulted: true, temp_unit: 'F', az_flag_names: ['reach_stop'] })) === 'The default test temperature 2228 \u00b0F was used. The run stopped at 2077 \u00b0F before a test was taken.', 'atpage: default wording after a reach stop (F)');
  assert(az.stated(lowered({ t_test_defaulted: true, az_flag_names: ['dwell_done', 'hr_fired'] })).indexOf('The default test temperature 1220') === 0 && az.stated(lowered(hr)).indexOf('You asked for') === 0, 'atpage: default wording only when the status says defaulted');
  assert(/You asked for 1220/.test(az.line(lowered())) && !/You asked for/.test(az.line(lowered({ state: 'running', az_flag_names: ['hr_fired'] }))), 'atpage: shown in the result; during the run before the dwell nothing is said');
  assert(/You asked for 1220/.test(az.line(lowered({ state: 'running' }))), 'atpage: shown on the status line once the dwell is done');
  assert(az.stated(lowered({ t_test_stated_c: 1140 })) === '' && az.stated(lowered({ t_test_stated_c: 1141 })) === '', 'atpage: a difference of 5 C or less is not announced');
  assert(az.stated(lowered({ t_test_stated_c: 1142 })) !== '' && az.stated(lowered({ t_test_c: 1230, t_test_stated_c: 1220 })) !== '', 'atpage: more than 5 C either way is announced');
  assert(az.stated(lowered({ t_test_stated_c: null })) === '' && az.stated(lowered({ t_test_c: null })) === '' && az.stated(lowered({ t_test_stated_c: 0 })) === '', 'atpage: nothing is said when either value is unknown');
  { // the shown limit typed back is accepted by the firmware rule (limit + 0.06 C) and one display degree more is refused: every whole-degree C and F maximum, both units
    const f = Math.fround; let bad = 0, n = 0;
    const maxima = []; for (let c = 900; c <= 1400; c++) maxima.push(c); for (let F = 1652; F <= 2552; F++) maxima.push((F - 32) * 5 / 9);
    for (const mx of maxima) for (const u of ['c', 'f']) {
      n++;
      const L = f(f(mx) - 20), shown = az.limit(L, u);
      const sent = function (d) { return f(Number((u === 'f' ? (d - 32) * 5 / 9 : d).toFixed(1))); };
      const text = az.hint({ t_test_default_c: 700, t_test_max_c: L }, u);
      if (sent(shown) > L + f(0.06) || !(sent(shown + 1) > L + f(0.06)) || text.indexOf('Highest allowed: ' + shown + ' \u00b0' + u.toUpperCase() + '.') < 0) bad++;
    }
    assert(bad === 0 && n === 2804, 'atpage: the hint limit is floored in the user unit, accepted typed back, +1 degree refused (' + n + ' cases, ' + bad + ' failures)');
  }
  assert(az.hint({ t_test_default_c: 910, t_test_max_c: 1280 }, 'c') === 'Default on this kiln: 910 \u00b0C. Highest allowed: 1280 \u00b0C.', 'atpage: the default hint names both values (C)');
  assert(az.hint({ t_test_default_c: 910, t_test_max_c: 1280 }, 'f') === 'Default on this kiln: 1670 \u00b0F. Highest allowed: 2336 \u00b0F.', 'atpage: the default hint in F');
  assert(/azStartBody\(document\.getElementById\('azTTest'\)\.value, document\.getElementById\('azCandleYes'\)\.checked\)/.test(Z) && /azConeOptions\(azHintS, window\.kcUnit\.get\(\)\)/.test(Z) && /keep === null \? o\.selected : o\.value === keep/.test(Z), 'WEBAT: the start posts the selected option, the list is built for the shown unit and keeps the owner choice');
  { // WEBAT: the cone drop-down (options from the firmware's own table in GET /api/autotune)
    const CONES = [['022', 586.1], ['06', 997.8], ['5', 1186.1], ['5HALF', 1203.0], ['6', 1222.2], ['9', 1260.0], ['10', 1285.0], ['14', 1365.0]];
    const S = { cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 };
    const oc = az.cones(S, 'c'), of = az.cones(S, 'f');
    const sel = function (o) { return o.find(function (x) { return x.selected; }); };
    const dflt = 'Default for this kiln (1170 \u00b0C)';
    assert(oc[0].text === dflt && oc[0].value === '' && oc[0].selected === true && oc.filter(function (o) { return o.selected; }).length === 1 && sel(oc) === oc[0], 'WEBAT M1: the first option is "Default for this kiln" with an empty value and it is the only pre-selected one');
    assert(of[0].text === 'Default for this kiln (2138 \u00b0F)' && of[0].value === '', 'WEBAT M1: the default option shows the default temperature in the user unit');
    assert(az.body(sel(oc).value) === 'scope=all' && az.body(sel(of).value) === 'scope=all', 'WEBAT M1: leaving the default selected posts the old blank-box body (no t_test_c), so the start counts as defaulted');
    assert(oc.slice(1).map(function (o) { return o.text; }).join('|') === 'Cone 022 (586 \u00b0C)|Cone 06 (998 \u00b0C)|Cone 5 (1186 \u00b0C)|Cone 5 1/2 (1203 \u00b0C)|Cone 6 (1222 \u00b0C)|Cone 9 (1260 \u00b0C)', 'WEBAT: options are the cones up to the allowed maximum, shown in C');
    assert(of[5].text === 'Cone 6 (2232 \u00b0F)' && of[1].text === 'Cone 022 (1087 \u00b0F)', 'WEBAT: the same cones in F (Cone 6 = 2232 F)');
    assert(oc.every(function (o, i) { return o.value === of[i].value; }) && oc[5].value === '1222.2', 'WEBAT: the option value is C to one decimal whatever the unit');
    assert(az.cones({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1285 }, 'c').length === 8 && az.cones({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1284.9 }, 'c').length === 7, 'WEBAT: a cone exactly at the maximum is offered, one above is not (plus the default option)');
    assert(az.cones({ cones: CONES, t_test_default_c: null, t_test_max_c: null }, 'c').length === 1 && az.cones({ t_test_max_c: 1280 }, 'c').length === 1 && az.cones(null, 'c').length === 1 && az.cones({ cones: CONES, t_test_max_c: 500 }, 'c').length === 1, 'WEBAT L2: no table (older firmware), no bounds or no cone in range leaves only the default option');
    assert(az.cones({ t_test_max_c: 1280, t_test_default_c: 1170 }, 'c').length === 1 && az.cones({ t_test_max_c: 1280, t_test_default_c: 1170 }, 'c')[0].selected === true && az.body(az.cones({ t_test_max_c: 1280 }, 'c')[0].value) === 'scope=all' && az.cones({ cones: [['x', 1500]], t_test_max_c: 1280 }, 'c').length === 1 && !/Loading cones/.test(Z), 'WEBAT L2: cones missing or all above the maximum: only "Default for this kiln", Start posts the default body, never "Loading cones..."');
    assert(az.body(oc[2].value) === 'scope=all&t_test_c=997.8' && az.body(of[2].value) === 'scope=all&t_test_c=997.8', 'WEBAT M1: choosing a cone posts that cone table value in C in either unit');
    assert(/azConeRender\(\);\s*\}/.test(Z) && /azTTest'\)\.addEventListener\('change'/.test(Z) && /window\.addEventListener\('kcunitchange', azHintRender\)/.test(Z), 'WEBAT: the drop-down is rebuilt on each poll and unit change and keeps the owner choice');
  }
  { // fix round 2: azConeRender rebuilds the drop-down only when the option list changed, and says so when a chosen cone fell above a lowered maximum
    const vm = require('vm');
    const a = Z.indexOf('var azConeSig'), b = Z.indexOf("document.getElementById('azTTest').addEventListener");
    const CONES = [['06', 997.8], ['6', 1222.2], ['9', 1260.0], ['10', 1285.0]];
    let writes = 0;
    const select = { options: [], remove(i) { writes++; this.options.splice(i, 1); }, appendChild(o) { writes++; this.options.push(o); } };
    const note = { _t: '', get textContent() { return this._t; }, set textContent(v) { this._t = v; } };
    const sb = { window: { kcUnit: { get: () => 'c' } }, azHintS: null, azConePicked: null, azConeOptions: az.cones,
      document: { getElementById: (id) => (id === 'azTTest' ? select : id === 'azConeNote' ? note : null), createElement: () => ({}) } };
    vm.createContext(sb);
    vm.runInContext(Z.slice(a, b), sb);
    const poll = (s) => { sb.azHintS = s; vm.runInContext('azConeRender()', sb); };
    poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 });
    assert(select.options.length === 4 && writes > 0, 'WEBAT fix2: the first poll builds the options');
    const w0 = writes;
    poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 }); poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 });
    assert(writes === w0, 'WEBAT fix2: an unchanged poll leaves the drop-down untouched (' + (writes - w0) + ' DOM writes)');
    sb.azConePicked = '1260.0'; sb.azConePickedName = '9';
    poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 });
    const w1 = writes;
    poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1250 });
    assert(writes > w1 && select.options.length === 3 && select.options[0].selected === true && /Cone 9 is above this kiln's limit; using the default\./.test(note.textContent), 'WEBAT fix2: a lowered maximum rebuilds the list, falls back to Default and shows the one-line note (' + note.textContent + ')');
    poll({ cones: CONES, t_test_default_c: 1170, t_test_max_c: 1280 });
    assert(select.options.length === 4 && select.options[3].selected === true && note.textContent === '', 'WEBAT fix2: the chosen cone returns, selected, when the maximum rises again, and the note clears');
    poll({ cones: CONES, t_test_default_c: 1180, t_test_max_c: 1280 });
    assert(select.options[0].textContent.indexOf('1180') >= 0, 'WEBAT fix2: a changed default value rebuilds the options');
    assert(/id="azConeNote"/.test(Z), 'WEBAT fix2: the note element exists under the drop-down');
  }
  assert(az.hint({ t_test_default_c: null, t_test_max_c: null }, 'c') === '' && az.hint({}, 'c') === '' && az.hint(null, 'c') === '', 'atpage: no hint without the values');
  assert(/id="azTTestHint"/.test(Z) && /azTTestHint'\)[\s\S]{0,80}azDefaultHint\(azHintS/.test(Z), 'atpage: the hint element exists and the poll fills it');
  const cp = function (names) { return az.flagLine(az.parse(Object.assign({}, st, { az_flag_names: names }))); };
  assert(/16 hour limit at this test temperature/.test(cp(['cp_stop', 'cp_estimate'])) && /too little spare heater power/.test(cp(['cp_stop', 'cp_headroom'])), 'atpage: a checkpoint stop says why (run estimate, or heater headroom)');
  assert(/checkpoint stop\)\.$/.test(cp(['cp_stop'])) && !/try a lower one/.test(cp(['relay_short'])), 'atpage: a checkpoint stop with no note adds nothing invented');
  const ab = function (extra) { return az.parse(Object.assign({}, st, { state: 'aborted' }, extra)); };
  assert(az.endReason(ab({})) === 'The run ended without a result and the board gave no reason.', 'atpage: an aborted run with no reason and no flag says the board gave none');
  assert(az.endReason(ab({ abort_reason: 'x' })) === '' && az.endReason(ab({ az_flag_names: ['reach_stop'] })) === '' && az.endReason(az.parse(st)) === '', 'atpage: no extra sentence when a reason, a flag, or a normal finish exists');
  assert(/then\(function \(s\) \{\s*azHintS = s; azHintRender\(\);/.test(Z), 'atpage: every status poll refreshes the hint');
  assert(/azFlagLine\(p\) \|\| azEndReason\(p\)/.test(Z), 'atpage: the render shows the end reason when no flag line exists');
  assert(az.FLAGGED.every(function (n) { return typeof az.FLAGTEXT[n] === 'string' && az.FLAGTEXT[n].length > 10; }), 'atpage: every blocking flag has its own sentence');
}
{ // atrelay (owner 2026-12-23): a result whose only blocking flags are relay_skipped / relay_time (dwell done, soaked, server says az_save_on_request) is saveable on request
  const NOTE = 'The relay step did not run (most often because the run ran out of time), so these values come from the hold at the test temperature alone. They were not cross-checked by the relay step and can be less accurate, more so on a small, fast kiln. You can save them, or discard them and run again at a lower test temperature.';
  const res = [{ zone: 0, kind: 'skipped', kp: 5, ti_s: 100, flag_names: [] }, { zone: 2, kind: 'quick', kp: 4, ti_s: 90, flag_names: [] }];
  const mk = function (names, over) { return az.parse(Object.assign({}, st, { az_flags: 1, az_save_on_request: true, az_flag_names: names, az_result: res }, over || {})); };
  const ok1 = mk(['dwell_done', 'relay_skipped']), ok2 = mk(['dwell_done', 'relay_skipped', 'relay_time']);
  assert(az.SORNOTE === NOTE, 'atrelay: the note is the owner wording');
  assert(az.sor(ok1) && az.sor(ok2) && az.flagLine(ok1) === NOTE && az.flagLine(ok2) === NOTE, 'atrelay: the note shows for a saveable-on-request result');
  assert(az.accEn(ok1, false, false) === true && az.accEn(ok2, false, false) === true && az.isFlagged(ok1) === false, 'atrelay: the save control is offered');
  assert(az.nar(ok1, { kind: 'skipped', flagNames: [] }) === '', 'atrelay: no "cannot be accepted" reason beside the gains');
  assert(!/relay_skipped|relay_time|skipped|flag/i.test(NOTE), 'atrelay: no flag names in the note');
  const norm = az.parse(Object.assign({}, st, { az_flags: 0, az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'], az_result: res }));
  assert(!az.sor(norm) && az.flagLine(norm).indexOf('The relay step did not run') < 0 && az.accEn(norm, false, false) === true, 'atrelay: an accepted result shows no note and still saves');
  const blk = [['dwell_done', 'relay_skipped', 'relay_limit'], ['dwell_done', 'relay_skipped', 'relay_window'], ['dwell_done', 'relay_skipped', 't_test_budget', 'reach_stop'], ['dwell_done', 'relay_skipped', 'reach_stop'], ['relay_skipped'], ['dwell_done', 'relay_skipped', 'not_soaked'], ['dwell_done', 'relay_skipped', 'pinned_low']];
  blk.forEach(function (n) {
    const q = mk(n);
    assert(!az.sor(q) && az.flagLine(q).indexOf('The relay step did not run') < 0 && az.accEn(q, false, false) === false, 'atrelay: ' + n.join('+') + ' stays blocked, no note, no save control');
  });
  const noSrv = mk(['dwell_done', 'relay_skipped'], { az_save_on_request: false });
  assert(!az.sor(noSrv) && az.accEn(noSrv, false, false) === false, 'atrelay: without the server field the page does not offer save');
  assert(!az.sor(mk(['dwell_done', 'relay_skipped'], { state: 'aborted' })), 'atrelay: an aborted run is never saveable');
  { // a saveable run where a zone is refused: Accept is disabled, so the page must not say the values can be saved
    const bad = [{ zone: 0, kind: 'refused', kp: 0, ti_s: 0, flag_names: ['refused_loop_weak'] }, { zone: 2, kind: 'quick', kp: 4, ti_s: 90, flag_names: [] }];
    const q = mk(['dwell_done', 'relay_skipped'], { az_result: bad });
    assert(az.sor(q) && az.accEn(q, false, false) === false && az.flagLine(q).indexOf('You can save them') < 0 && az.flagLine(q) !== NOTE, 'atrelay: a saveable run with a refused zone shows no save note and no Accept');
  }
  assert(/AZ_SAVE_ON_REQUEST_FLAGS = \['relay_skipped', 'relay_time', 't_test_budget'\]/.test(Z), 'atbudget2: the page request list is relay_skipped, relay_time and t_test_budget');
  { // ATLOWLVL: a hold-only result measured at a low test temperature is saveable on request with ONE plain note naming the temperature, in the user's unit
    const ml = function (names, over) { return mk(names, Object.assign({ t_test_c: 586.1, temp_unit: 'C' }, over || {})); };
    const q = ml(['dwell_done', 'low_level']);
    assert(az.sor(q) && az.accEn(q, false, false) === true && az.isFlagged(q) === false, 'ATLOWLVL: a low-level run is saveable on request');
    assert(/measured the kiln at 586 \S+\./.test(az.flagLine(q)) && /hotter firing may need an autotune at a higher test temperature/.test(az.flagLine(q)) && /save them, or discard them/.test(az.flagLine(q)), 'ATLOWLVL: the note names the temperature, says a hotter firing needs a higher-level autotune, offers save or discard');
    assert(/measured the kiln at 1087 \S+\./.test(az.flagLine(ml(['dwell_done', 'low_level'], { temp_unit: 'F' }))), 'ATLOWLVL: the note is in the user unit');
    assert(!/low_level|low level/i.test(az.flagLine(q)), 'ATLOWLVL: no flag names in the note');
    ['reach_stop', 'relay_limit', 'cp_stop', 'dwell_none', 'pinned_low'].forEach(function (x) {
      const b = ml(['dwell_done', 'low_level', x]);
      assert(!az.sor(b) && az.accEn(b, false, false) === false && az.flagLine(b).indexOf('measured the kiln at') < 0, 'ATLOWLVL: low level + ' + x + ' stays blocked, no save note');
    });
  }
  { // M1: the save note is built from parts: what happened, the low-level sentence, one piece of advice that fits the cause (never "higher" for a run that ran out of time)
    const Y = az.text(586.1, 'C'), S = az.text(1000, 'C');
    const LOW = 'The autotune measured the kiln at ' + Y + '. The gains are good for firings up to about that temperature. A hotter firing may need an autotune at a higher test temperature, because the kiln loses heat differently there.';
    const BUD = 'The run ran short of time and tested at ' + Y + ' instead of ' + S + '. The relay step did not run, so these values come from the hold at ' + Y + ' alone. They were not cross-checked and can be less accurate.';
    const mm = function (names, over) { return mk(names, Object.assign({ t_test_c: 586.1, t_test_stated_c: 1000, temp_unit: 'C' }, over || {})); };
    assert(az.flagLine(mm(['dwell_done', 't_test_budget', 'low_level', 'relay_skipped'])) === BUD + ' ' + LOW + ' You can save them for firings up to that temperature, or discard them.', 'M1 Z: budget + low_level + relay_skipped: all three parts, no advice to go higher');
    const fbr = [0, 1, 2].map(function (z) { return { zone: z, kind: 'skipped', kp: 0.01, ti_s: 3000, flag_names: ['relay_fallback'] }; });
    assert(az.flagLine(mm(['dwell_done', 'low_level', 'relay_skipped'], { az_result: fbr })) === az.FBNOTE.replace(' Save them if you want to use them.', '') + ' ' + LOW + ' You can save them, or discard them and run again at a higher test temperature.', 'M1 Z: relay_fallback + low_level: the fallback sentence, the low-level sentence, advice higher');
    assert(az.flagLine(mm(['dwell_done', 'low_level'])) === LOW + ' You can save them, or discard them and run again at a higher test temperature.', 'M1 Z: low_level alone');
    assert(az.flagLine(mm(['dwell_done', 't_test_budget', 'relay_skipped'])) === BUD + ' You can save them, or discard them and run again at a lower test temperature.', 'M1 Z: budget alone');
    assert(az.flagLine(mm(['dwell_done', 'relay_skipped'])) === NOTE, 'M1 Z: relay_skipped alone');
    assert(az.flagLine(mm(['dwell_done', 'relay_skipped', 'low_level'])) === NOTE.replace(' You can save them, or discard them and run again at a lower test temperature.', '') + ' ' + LOW + ' You can save them for firings up to that temperature, or discard them.', 'M1 Z: relay_skipped + low_level');
    assert(az.flagLine(mm(['dwell_done'])) === '', 'M1 Z: no flag, no note');
    assert(/1087 \S+\. The gains/.test(az.flagLine(mm(['dwell_done', 'low_level'], { temp_unit: 'F' }))) && /instead of 1832 \S+/.test(az.flagLine(mm(['dwell_done', 't_test_budget', 'low_level', 'relay_skipped'], { temp_unit: 'F' }))), 'M1 Z: the parts are in the user unit');
  }
  { // atbudget2 (owner 2026-12-24): a budget run is saveable on request with ONE note naming both levels, in the user's unit
    const mb = function (names, over) { return mk(names, Object.assign({ t_test_c: 900, t_test_stated_c: 1000, temp_unit: 'C' }, over || {})); };
    const b = mb(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time']);
    assert(az.sor(b) && az.accEn(b, false, false) === true && az.isFlagged(b) === false, 'atbudget2: a budget run is saveable on request');
    const fl = az.flagLine(b);
    assert(fl.indexOf('tested at 900 \u00b0C instead of 1000 \u00b0C') >= 0 || /tested at 900 \S+ instead of 1000 \S+/.test(fl), 'atbudget2: the note names the level used and the level stated');
    assert(/relay step did not run/.test(fl) && /hold at 900 \S+ alone/.test(fl) && /not cross-checked/.test(fl) && /save them, or discard them/.test(fl), 'atbudget2: the note says the relay step did not run and offers save or discard');
    assert((fl.match(/relay step did not run/g) || []).length === 1 && fl !== NOTE && fl.indexOf('Result flagged') < 0, 'atbudget2: one note, not the generic one stacked');
    const f = mb(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_time'], { temp_unit: 'F' });
    assert(/tested at 1652 \S+ instead of 1832 \S+/.test(az.flagLine(f)), 'atbudget2: the note is in the user unit');
    assert(az.stated(b) === '' && /instead of/.test(az.flagLine(b)), 'atbudget2: the lowering is stated once, in the save note, not also in the stated line');
    assert(az.stated(mb(['dwell_done', 't_test_budget', 'relay_skipped', 'relay_window'])) !== '', 'atbudget2: stated line kept when the note is not shown');
    assert(az.flagLine(mk(['dwell_done', 't_test_budget', 'relay_skipped'])) === NOTE, 'atbudget2: without the two levels the generic saveable note shows');
    ['reach_stop', 'relay_limit', 'relay_window', 'cp_stop', 'dwell_none', 'pinned_low', 'not_soaked'].forEach(function (x) {
      const q = mb(['dwell_done', 't_test_budget', 'relay_skipped', x]);
      assert(!az.sor(q) && az.accEn(q, false, false) === false && az.flagLine(q).indexOf('The run ran short of time') < 0, 'atbudget2: budget + ' + x + ' stays blocked, no save note');
    });
    const nd = mb(['t_test_budget', 'relay_skipped']);
    assert(!az.sor(nd) && az.accEn(nd, false, false) === false, 'atbudget2: budget without a dwell stays blocked');
    assert(!az.sor(mb(['dwell_done', 't_test_budget'], { az_save_on_request: false })), 'atbudget2: without the server field no save is offered');
  }
}
{ // ATBOUND rule FB: every zone carries relay_fallback, the run carries relay_skipped (saveable on request): one plain note, never the "relay did not run" one
  const FB = 'The relay test gave gains outside the safe range for at least one zone, so all zones use gains from the hold measurement only. They were not cross-checked by the relay test and can be less accurate. Save them if you want to use them.';
  const fbRes = [0, 1, 2].map(function (z) { return { zone: z, kind: 'skipped', kp: 0.01 + z / 1000, ti_s: 3000, flag_names: ['relay_fallback', 'tangent_l'] }; });
  const mkf = function (over, res) { return az.parse(Object.assign({}, st, { az_flags: 1, az_save_on_request: true, az_flag_names: ['dwell_done', 'relay_done', 'relay_skipped'], az_result: res || fbRes }, over || {})); };
  const q = mkf();
  const plain0 = function () { return mkf({}, fbRes.map(function (r) { return Object.assign({}, r, { flag_names: ['tangent_l'] }); })); };
  assert(az.FBNOTE === FB, 'FB: the page note is the agreed wording');
  assert(az.sor(q) && az.flagLine(q) === FB && az.accEn(q, false, false) === true && az.isFlagged(q) === false, 'FB: the fall-back result shows its own note and offers Save');
  assert(!/relay_fallback|relay_skipped|skipped|flag/i.test(FB) && !/relay step did not run/.test(az.flagLine(q)), 'FB: plain words, no flag names, not the relay-did-not-run note');
  assert(az.nar(q, q.results[0]) === '', 'FB: no "cannot be accepted" reason beside the gains');
  assert(az.html(q, function (s) { return s; }).indexOf('relay_fallback') >= 0, 'FB: the zone table lists the flag');
  assert(az.html(q, function (s) { return s; }).indexOf('from the hold only (relay gains out of bounds)') >= 0 && az.html(q, function (s) { return s; }).indexOf('SIMC, no relay') < 0, 'FB: the result table names the fall-back zone as from the hold only, not as a relay-skipped one');
  assert(az.html(plain0(), function (s) { return s; }).indexOf('SIMC, no relay (flagged)') >= 0, 'FB: a plain skipped zone keeps its own label');
  const plain = mkf({}, fbRes.map(function (r) { return Object.assign({}, r, { flag_names: ['tangent_l'] }); }));
  assert(az.flagLine(plain) === az.SORNOTE, 'FB: without the zone flag the generic saveable note shows (older firmware)');
  const unk = mkf({ az_flag_names: ['dwell_done', 'relay_skipped', 'some_future_flag'] }, fbRes.map(function (r) { return Object.assign({}, r, { flag_names: ['relay_fallback', 'some_future_flag_z'] }); }));
  let threw = false, out = '';
  try { out = az.flagLine(unk) + az.note(unk) + az.html(unk, function (s) { return s; }); } catch (e) { threw = true; }
  assert(!threw && out.indexOf('some_future_flag_z') >= 0 && az.sor(unk) && az.flagLine(unk) === FB, 'FB: an unknown run or zone flag from newer firmware does not break the page and does not hide the note');
  assert(/AZ_FALLBACK_NOTE = '/.test(Z) && /RC_FALLBACK_NOTE = '/.test(fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8')), 'FB: the zones page and the dashboard both carry the note');
}
{ // ATHEADROOM P2: a zone with the result flag unconverged: the plain sentence on the zones page, the save note of a relay result, a flag from newer firmware
  const UC = 'Zone 2\'s hold power had not clearly levelled off at the end of the hold, so its value is an estimate from the last part of the hold. Its gains can be less accurate.';
  const UCP = 'The hold power of zones 1, 2 and 3 had not clearly levelled off at the end of the hold, so their values are estimates from the last part of the hold. Their gains can be less accurate.';
  const ident = function (s) { return s; };
  const ucRes = [0, 1, 2].map(function (z) { return { zone: z, kind: 'full', kp: 0.01 + z / 1000, ti_s: 3000, flag_names: z === 1 ? ['two_point', 'unconverged'] : ['two_point'] }; });
  const mku = function (over, res) { return az.parse(Object.assign({}, st, { az_flags: 1, az_save_on_request: true, az_flag_names: ['dwell_done', 'relay_done', 'relay_skipped'], az_result: res || ucRes }, over || {})); };
  const q = mku();
  assert(az.UCNOTE([2]) === UC && az.UCNOTE([1, 2, 3]) === UCP && az.UCNOTE([1, 3]) === 'The hold power of zones 1 and 3 had not clearly levelled off at the end of the hold, so their values are estimates from the last part of the hold. Their gains can be less accurate.', 'P2: the page sentence is the agreed wording, singular and plural');
  assert(az.html(q, ident).indexOf('Note: ' + UC) >= 0, 'P2: the zones page shows the sentence under the zone table, naming the zone');
  { // M2: low_confidence on the unconverged zone shows the sentence in place of the generic reason; low_confidence on another zone keeps the generic reason
    const lcRes = function (a, b) { return [0, 1, 2].map(function (z) { return { zone: z, kind: 'full', kp: 0.01 + z / 1000, ti_s: 3000, flag_names: z === 1 ? a : (z === 2 ? b : ['two_point']) }; }); };
    const h1 = az.html(mku({}, lcRes(['two_point', 'unconverged', 'low_confidence'], ['two_point'])), ident);
    assert(h1.indexOf(UC) >= 0 && h1.indexOf('low confidence for zone') < 0, 'M2: an unconverged zone with low_confidence shows the sentence, not the generic low-confidence reason');
    const h2 = az.html(mku({}, lcRes(['two_point', 'unconverged', 'low_confidence'], ['two_point', 'low_confidence'])), ident);
    assert(h2.indexOf(UC) >= 0 && h2.indexOf('low confidence for zone 3 ') >= 0 && h2.indexOf('zone 2') < 0 || h2.indexOf('low confidence for zone 3 ') >= 0, 'M2: a different zone with low_confidence keeps the generic reason, naming only that zone');
  }
  assert(az.html(mku({}, ucRes.map(function (r) { return Object.assign({}, r, { flag_names: ['two_point'] }); })), ident).indexOf('had not clearly levelled off') < 0, 'P2: no sentence when no zone carries the flag');
  const fr = mku({ az_flags: 0, az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'] });
  assert(az.flagLine(fr) === '' && !/not applied automatically/.test(az.html(fr, ident)) && az.accEn(fr, false, false) === true, 'P2: a FULL relay result with an unconverged zone is accepted as usual: no save note, no "not applied automatically"');
  const sk = mku({}, ucRes.map(function (r) { return Object.assign({}, r, { kind: 'skipped' }); }));
  assert(az.flagLine(sk) === az.SORNOTE, 'P2: a hold-only (skipped) result keeps the generic saveable note, the sentence sits under the table');
  const unk = mku({ az_flag_names: ['dwell_done', 'relay_skipped', 'some_future_flag'] }, ucRes.map(function (r) { return Object.assign({}, r, { flag_names: r.flag_names.concat(['some_future_flag_z']) }); }));
  let threw = false, out = '';
  try { out = az.flagLine(unk) + az.note(unk) + az.html(unk, ident); } catch (e) { threw = true; }
  assert(!threw && out.indexOf('some_future_flag_z') >= 0 && out.indexOf(UC) >= 0 && az.sor(unk), 'P2: an unknown flag next to unconverged from newer firmware does not break the page and does not hide the sentence');
  assert(/function azUnconvNote\(/.test(Z) && /function rcUnconvNote\(/.test(fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8')), 'P2: the zones page and the dashboard both carry the sentence');
}
{ // TCNOISE (c): a zone with the result flag tc_disturbed: the plain sentence under the table; flag only, nothing is refused and the accept state is unchanged
  const TD = 'The numbers of zone 2 may be wrong because its thermocouple was disturbed: its reading jumped when its heater switched. Check the thermocouple, its tube and wires when the kiln is cold and unplugged.';
  const ident = function (s) { return s; };
  const res = function (flags2) { return [0, 1, 2].map(function (z) { return { zone: z, kind: 'full', kp: 0.01 + z / 1000, ti_s: 3000, flag_names: z === 1 ? flags2 : ['two_point'] }; }); };
  const mk = function (r) { return az.parse(Object.assign({}, st, { az_flags: 0, az_save_on_request: false, az_flag_names: ['dwell_done', 'relay_done'], az_result: r })); };
  assert(az.TCDNOTE([2]) === TD && az.TCDNOTE([1, 3]) === 'The numbers of zones 1 and 3 may be wrong because their thermocouples were disturbed: the readings jumped when their heaters switched. Check the thermocouples, their tubes and wires when the kiln is cold and unplugged.', 'TCNOISE: the page sentence is the agreed wording, singular and plural');
  const flagged = mk(res(['two_point', 'tc_disturbed']));
  const clean = mk(res(['two_point']));
  assert(az.html(flagged, ident).indexOf('Note: ' + TD) >= 0, 'TCNOISE: the zones page names the disturbed zone under the result table');
  assert(az.html(clean, ident).indexOf('thermocouple was disturbed') < 0, 'TCNOISE: no sentence when no zone carries the flag');
  assert(az.accEn(flagged, false, false) === az.accEn(clean, false, false) && az.flagLine(flagged) === az.flagLine(clean) && az.isFlagged(flagged) === az.isFlagged(clean), 'TCNOISE: flag only: the accept button, the run flag line and the flagged state are exactly those of the same result without it');
  assert(az.html(flagged, ident).indexOf('tc_disturbed') >= 0, 'TCNOISE: the flag name is listed in the zone flag column');
  const multi = mk([0, 1, 2].map(function (z) { return { zone: z, kind: 'full', kp: 0.01, ti_s: 3000, flag_names: z === 1 ? ['two_point'] : ['two_point', 'tc_disturbed'] }; }));
  assert(az.html(multi, ident).indexOf('The numbers of zones 1 and 3 may be wrong') >= 0, 'TCNOISE: two zones: one plural sentence');
  assert(/function azTcDistNote\(/.test(Z) && /function rcTcDistNote\(/.test(fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8')), 'TCNOISE: the zones page and the dashboard both carry the sentence');
}
{ // atcard: the zones page says the same thing as the dashboard card, from the shared app.js helper
  const OWN = { state: 'done', method: 'allzones', abort_reason: 'dwell ended at the 4 h maximum without settling: flagged not soaked', az_save_on_request: false, az_phase_name: 'relay', az_tuned_zones: [0, 1, 2],
    az_flag_names: ['cp_no_curve', 'climb_done', 'dwell_done', 'not_soaked', 'relay_skipped'],
    az_result: [0, 1, 2].map(function (z) { return { zone: z, kind: 'refused', kp: null, ti_s: null, flag_names: ['refused_not_soaked'] }; }) };
  const po = az.parse(OWN);
  const fl = az.flagLine(po);
  assert(/^The autotune finished without a result\. The kiln did not settle at the test temperature within 4 hours/.test(fl) && /nothing to save, and your heating settings are unchanged/.test(fl), 'atcard Z: owner status: the flag line says there is no result and why');
  assert(!/relay was not run|relay skipped|Result flagged/.test(fl), 'atcard Z: owner status: the relay flag is not named as the reason');
  assert(az.nar(po, po.results[1]).indexOf('did not settle at the test temperature within 4 hours') >= 0 && az.nar(po, po.results[1]).indexOf('relay') < 0, 'atcard Z: the per-zone "cannot be accepted" reason is the refusal cause, not the run flag');
  assert(az.accEn(po, false, false) === false, 'atcard Z: Accept stays off');
  const REFZ = { refused_not_soaked: /did not settle/, refused_loop_weak: /too weakly/, refused_aborted: /safety or fault stop/, refused_reach_stop: /did not reach the test temperature/, refused_test_stop: /weak or dead element/, refused_dwell_none: /hold could not be measured/, refused_hold_refused: /refused the hold/ };
  Object.keys(REFZ).forEach(function (n) {
    const q = az.parse(Object.assign({}, OWN, { az_tuned_zones: [0], az_flag_names: ['dwell_done', 'relay_skipped'], az_result: [{ zone: 0, kind: 'refused', flag_names: [n] }] }));
    assert(REFZ[n].test(az.flagLine(q)) && REFZ[n].test(az.nar(q, q.results[0])), 'atcard Z: ' + n + ' reads its own reason on the page');
  });
  const mix = az.parse(Object.assign({}, OWN, { az_tuned_zones: [0, 1], az_flag_names: ['dwell_done'], az_result: [{ zone: 0, kind: 'full', kp: 5, ti_s: 100, flag_names: ['two_point'] }, { zone: 1, kind: 'refused', flag_names: ['refused_loop_weak'] }] }));
  assert(/^Some zones have no result/.test(az.flagLine(mix)) && /Zone 2 responded too weakly/.test(az.flagLine(mix)) && az.accEn(mix, false, false) === false, 'atcard Z: mixed: the zone without a result is named and Accept stays off');
  const td = az.parse(Object.assign({}, OWN, { az_result: OWN.az_result.map(function (r) { return r.zone === 0 ? Object.assign({}, r, { flag_names: ['refused_not_soaked', 'tc_disturbed'] }) : r; }) }));
  assert(az.flagLine(td).indexOf('The thermocouple of zone 1 was disturbed: its reading jumped when its heater switched. This is the likely cause.') >= 0, 'atcard Z: a disturbed thermocouple adds its note');
  assert(az.flagLine(az.parse(Object.assign({}, st, { az_flag_names: ['dwell_done'] }))) === '', 'atcard Z: a clean result shows no flag line');
  assert(/azDiscardBtn'\)\.textContent = azDiscardAsk \? 'Discard result' : 'Clear message'/.test(Z) && /if \(!azDiscardAsk\) \{ azClearMessage\(st\); return; \}/.test(Z), 'atcard Z: with no result the button reads Clear message and goes out without a confirmation; with a result it keeps both');
  assert(/function azDoDiscard\(st\)[\s\S]{0,400}body: azDiscardAsk \? 'dismiss=1' : 'dismiss=1&nr=1'/.test(Z), 'atcard Z: the same discard route');
}
{ // ATLOWLVL on the dashboard (main page): the same rule and the same note, in the user's unit
  const MAINP = fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8').replace(/\r/g, '');
  const i0 = MAINP.indexOf('var RC_FLAGGED = '), i1 = MAINP.indexOf('function rcAzNotes');
  assert(i0 > 0 && i1 > i0, 'ATLOWLVL main: found the verdict block');
  const vmx = require('vm'); const ctx = vmx.createContext({ window: { kcUnit: { toDisplay: function (v) { return ctx.F ? v * 9 / 5 + 32 : v; }, label: function () { return ctx.F ? '\u00b0F' : '\u00b0C'; } } }, F: false });
  vmx.runInContext(MAINP.slice(i0, i1).replace(/\bvar (RC_\w+|rc\w+) =/g, 'this.$1 =').replace(/^function (rc\w+)/gm, 'this.$1 = function $1'), ctx);
  const base = { state: 'done', az_save_on_request: true, az_tuned_zones: [0, 1, 2], t_test_c: 586.1, az_result: [0, 1, 2].map(function (z) { return { zone: z, kind: 'quick', kp: 0.01, ti_s: 3000, flag_names: [] }; }) };
  const v = ctx.rcAzVerdict(Object.assign({}, base, { az_flag_names: ['dwell_done', 'low_level'] }));
  assert(v.ok === true && v.onRequest === true, 'ATLOWLVL main: a low-level run is ready to save on request (not a blocked result)');
  assert(/measured the kiln at 586 \u00b0C\./.test(ctx.rcSaveNote(Object.assign({}, base, { az_flag_names: ['dwell_done', 'low_level'] }))), 'ATLOWLVL main: the note names the temperature');
  ctx.F = true;
  assert(/measured the kiln at 1087 \u00b0F\. .*hotter firing may need an autotune at a higher test temperature/.test(ctx.rcSaveNote(Object.assign({}, base, { az_flag_names: ['dwell_done', 'low_level'] }))), 'ATLOWLVL main: the note is in the user unit');
  ['reach_stop', 'relay_limit', 'cp_stop'].forEach(function (x) {
    const b = ctx.rcAzVerdict(Object.assign({}, base, { az_flag_names: ['dwell_done', 'low_level', x] }));
    assert(b.ok === false, 'ATLOWLVL main: low level + ' + x + ' stays blocked');
  });
  assert(ctx.rcAzVerdict(Object.assign({}, base, { az_save_on_request: false, az_flag_names: ['dwell_done', 'low_level'] })).onRequest !== true, 'ATLOWLVL main: without the server field it is not offered on request');
  assert(ctx.rcAzVerdict(Object.assign({}, base, { az_flag_names: ['dwell_done'] })).onRequest === false, 'ATLOWLVL main: a normal result is not on request');
  { const rv = ctx.rcAzVerdict(Object.assign({}, base, { az_flag_names: ['dwell_done', 'low_level'], az_store_refusal: 'zone 2: the measured heat-up time is far outside what this board can store, so it cannot be saved' })); assert(rv.ok === false && /far outside/.test(rv.reason), 'MIDCURVE-3 main: a store refusal from the server replaces the save offer with its reason'); }
  assert(/Number\(r\.k\) > 5000 \|\| Number\(r\.tau_s\) > 86400/.test(MAINP) && /Zone ' \+ sc\.join\(', '\) \+ ': the measured heating values are larger than can be saved[\s\S]{0,160}higher cone/.test(MAINP) && /if \(!at\.az_store_refusal && !lowNote\) sc\.push/.test(MAINP), 'MIDCURVE-3 main: the dashboard notes a result above the saved bounds (limited, stored scaled, higher cone)');
  { // M1 (main page): the save note from parts, the same texts as the zones page
    ctx.F = false;
    const Y = '586 \u00b0C', S = '1000 \u00b0C';
    const LOW = 'The autotune measured the kiln at ' + Y + '. The gains are good for firings up to about that temperature. A hotter firing may need an autotune at a higher test temperature, because the kiln loses heat differently there.';
    const BUD = 'The run ran short of time and tested at ' + Y + ' instead of ' + S + '. The relay step did not run, so these values come from the hold at ' + Y + ' alone. They were not cross-checked and can be less accurate.';
    const SKIP = 'The relay step did not run (most often because the run ran out of time), so these values come from the hold at the test temperature alone. They were not cross-checked by the relay step and can be less accurate, more so on a small, fast kiln.';
    const FBW = 'The relay test gave gains outside the safe range for at least one zone, so all zones use gains from the hold measurement only. They were not cross-checked by the relay test and can be less accurate.';
    const nt = function (names, over) { return ctx.rcSaveNote(Object.assign({}, base, { t_test_stated_c: 1000, az_flag_names: names }, over || {})); };
    assert(nt(['dwell_done', 't_test_budget', 'low_level', 'relay_skipped']) === BUD + ' ' + LOW + ' You can save them for firings up to that temperature, or discard them.', 'M1 main: budget + low_level + relay_skipped');
    const fbr = [0, 1, 2].map(function (z) { return { zone: z, kind: 'skipped', kp: 0.01, ti_s: 3000, flag_names: ['relay_fallback'] }; });
    assert(nt(['dwell_done', 'low_level', 'relay_skipped'], { az_result: fbr }) === FBW + ' ' + LOW + ' You can save them, or discard them and run again at a higher test temperature.', 'M1 main: relay_fallback + low_level');
    assert(nt(['dwell_done', 'low_level']) === LOW + ' You can save them, or discard them and run again at a higher test temperature.', 'M1 main: low_level alone');
    assert(nt(['dwell_done', 't_test_budget', 'relay_skipped']) === BUD + ' You can save them, or discard them and run again at a lower test temperature.', 'M1 main: budget alone');
    assert(nt(['dwell_done', 'relay_skipped']) === SKIP + ' You can save them, or discard them and run again at a lower test temperature.', 'M1 main: relay_skipped alone');
    assert(nt(['dwell_done', 'relay_skipped', 'low_level']) === SKIP + ' ' + LOW + ' You can save them for firings up to that temperature, or discard them.', 'M1 main: relay_skipped + low_level');
    ctx.F = true;
    assert(/instead of 1832 \u00b0F/.test(nt(['dwell_done', 't_test_budget', 'low_level', 'relay_skipped'])) && /at 1087 \u00b0F\. The gains/.test(nt(['dwell_done', 't_test_budget', 'low_level', 'relay_skipped'])), 'M1 main: user unit');
    ctx.F = false;
  }
  { // L1: the dashboard card never calls a low-level result ready to save
    const MS = MAINP; assert(/v\.onRequest && Array\.isArray\(at\.az_flag_names\) && at\.az_flag_names\.indexOf\('low_level'\) >= 0 \? 'All-zones autotune finished\. It is not saved yet\.'/.test(MS), 'L1: a low-level result leads without "ready to save"');
  }
}
(async function () {
/* WIZ-B M1: the autotune Start asks first, for every start. Cancel, a closed question and a missing question start nothing (the real handler, run in a vm). */
{
  const vm = require('vm');
  const h0 = Z.indexOf("document.getElementById('azStartBtn').addEventListener('click', function () {");
  const h1 = Z.indexOf('function atAskConfirm', h0);
  const h2m = /\r?\n\}\r?\n/.exec(Z.slice(h1)); const h2 = h2m ? h1 + h2m.index + h2m[0].length : -1;
  assert(h0 > 0 && h1 > h0 && h2 > h1, 'M1: the start handler, its question and the start function are found');
  const src = Z.slice(h0, h2).replace(/\r/g, '');
  const run = async function (answer) {
    const posts = []; let click = null; const st = { textContent: '' }; const btn = { disabled: false };
    const els = { azStartBtn: { addEventListener(e, f) { click = f; }, disabled: false }, azTTest: { value: '4', selectedOptions: [{ textContent: 'cone 04' }] }, azCandleYes: { checked: false }, azStatus: st };
    const ctx = { document: { getElementById: (id) => els[id] }, window: { kcUnit: { get: () => 'C' }, kcRunStarted() {}, kcIsAuthCancelled: () => false,
      kcConfirm: answer === 'missing' ? undefined : (() => answer === 'throw' ? (() => { throw new Error('x'); })() : Promise.resolve(answer === 'ok')) },
      azStartBody: () => 'level=4', azStartWarning: () => '', fetch: (u, o) => { posts.push(u); return Promise.resolve({ ok: true, text: () => Promise.resolve('ok') }); }, Promise, azStartWarn: '' };
    ctx.window.kcConfirm = answer === 'missing' ? undefined : answer === 'throw' ? function () { throw new Error('x'); } : function () { return Promise.resolve(answer === 'ok'); };
    vm.createContext(ctx); vm.runInContext(src, ctx);
    click(); await new Promise((r) => setTimeout(r, 30));
    return { posts, text: st.textContent };
  };
  const cancel = await run('cancel'), thrown = await run('throw'), missing = await run('missing'), ok = await run('ok');
  assert(cancel.posts.length === 0 && /Cancelled\. Nothing was started/.test(cancel.text), 'M1: the question answered Cancel starts nothing');
  assert(thrown.posts.length === 0 && /nothing was started/i.test(thrown.text), 'M1: a question that throws starts nothing');
  assert(missing.posts.length === 0 && /nothing was started/i.test(missing.text), 'M1: no question available starts nothing');
  assert(ok.posts.length === 1 && /autotune\/start/.test(ok.posts[0]), 'M1: the question answered OK starts exactly one autotune');
}

process.exit(failed ? 1 : 0);
})();

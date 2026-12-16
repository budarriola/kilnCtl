/* E7: zones-page "Autotune all zones" card + wizard PID step recommendation. Run: node test_autotune_all_zones_ui.js */
'use strict';
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const fs = require('fs');
const dir = resolveDriversDir(__dirname);
const Z = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8');
const W = fs.readFileSync(resolveDriverFile(dir, 'setup_wizard_page.html'), 'utf8');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const m = Z.match(/\/\/ AZ_PURE_BEGIN\r?\n([\s\S]*?)\/\/ AZ_PURE_END/);
assert(!!m, 'found AZ_PURE block');
const az = new Function(m[1] + '; return {parse:azParseStatus,text:azTempText,flagLine:azFlagLine,flagged:azFlaggedNames,body:azStartBody,err:azErrorText,html:azResultsHtml,line:azStatusLine};')();
const esc = function (s) { return s; };
const st = { state: 'done', method: 'allzones', az_phase: 7, az_phase_name: 'DWELL', az_flags: 0, az_flag_names: [], est_remaining_s: 600,
  trace_period_s: 40, az_dwell_s: 900, temp_unit: 'F', t_test_c: 100, az_tuned_zones: [0, 2], az_k_i: [1.5, null], az_w_i: [0.5, 0.25], az_kprime_dwell: [null, 2] };
const p = az.parse(st);
assert(p && p.phase === 7 && p.phaseName === 'DWELL', 'parses az_phase and name');
assert(az.parse({ method: 'step' }) === null, 'non-allzones status is not parsed');
assert(p.unit === 'f' && az.text(p.tTestC, p.unit) === '212 \u00b0F', 'T_test 100 C shown as 212 F');
assert(az.text(100, 'c') === '100 \u00b0C' && az.text(null, 'f') === 'n/a', 'C passthrough, null is n/a');
assert(p.rows.length === 2 && p.rows[0].k === 1.5 && p.rows[0].kp === null && p.rows[1].zone === 2 && p.rows[1].k === null, 'arrays map by tuned slot, null stays null');
assert(az.line(p).indexOf('DWELL') >= 0 && az.line(p).indexOf('212') >= 0 && az.line(p).indexOf('10 min') >= 0, 'status line');
assert(az.body('212', 'f') === 'scope=all&t_test_c=100' && az.body('', 'f') === 'scope=all' && az.body('100', 'c') === 'scope=all&t_test_c=100', 'start body sends C, blank = default');
assert(az.body('abc', 'c') === null, 'non-numeric T_test refused');
assert(/already running/.test(az.err(409, '{"ok":false,"readiness_item":"run_active"}', 'Start')), '409 run_active message');
assert(/not available yet/.test(az.err(501, 'not available yet (E5)', 'Accept')), '501 accept message');
assert(/Start failed: bad/.test(az.err(400, '{"error":"bad"}', 'Start')), 'other errors show server text');
assert(az.flagLine(p) === '' && az.flagged(p).length === 0, 'clean result not flagged');
for (const f of ['REACH_STOP', 'TEST_STOP', 'DWELL_NONE', 'CP_STOP']) {
  const q = az.parse(Object.assign({}, st, { az_flags: 1, az_flag_names: [f] }));
  assert(az.flagged(q).length === 1 && /flagged, not a normal success/.test(az.flagLine(q)), f + ' shown as flagged');
}
const u = az.parse(Object.assign({}, st, { az_flag_names: ['FUTURE_BIT'] }));
assert(/flag FUTURE_BIT/.test(az.flagLine(u)) && az.flagged(u).length === 0, 'unknown flag name handled gracefully');
assert(/<td>1<\/td><td>1.5<\/td>/.test(az.html(p, esc)) && /n\/a/.test(az.html(p, esc)), 'results table');
assert(/Accepted|accept/.test(Z) && /id="azAcceptBtn"/.test(Z) && /atAcceptBtn/.test(Z), 'accept button present');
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
assert(rec([hz], 1) === false, 'wizard does not on 1 zone');
assert(rec([hz, { thermo_mask: 2, relay_mask: 2, zone_type: 1 }], 2) === false, 'on/off zone does not count');
assert(/Recommended: <a href="\/settings\/zones#azAutotuneCard">/.test(W), 'wizard step 10 shows the recommendation');
process.exit(failed ? 1 : 0);

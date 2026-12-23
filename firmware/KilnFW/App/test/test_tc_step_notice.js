/* Node-only test for main_page.html's tcstep notice and the no-heating-model start warning (STEPFAULT_STUDY.md).
 *  - tcStepLine(): the run card line from /api/profile_exec "tc_step" (signed size in C per zone, a DIFFERENCE: x 9/5 in F, never +32); runCardRender() shows it for the notice alone.
 *  - computeNoModelZones() / noModelBodyHtml(): the Start-button warning for a PID zone of the profile with gains but no stored heating model (a missing loss model alone is not checked).
 * Run: node firmware/KilnFW/App/test/test_tc_step_notice.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}
function slice(a, b) {
  const s = SRC.indexOf(a), e = SRC.indexOf(b);
  if (s < 0 || e < 0 || e < s) throw new Error('marker not found: ' + a + ' .. ' + b);
  return SRC.slice(s, e);
}

const els = {};
['runCard', 'runCardNotice', 'runCardCtDrift', 'runCardCtNone', 'runCardText', 'runCardMsg', 'runAbortBtn', 'runAcceptBtn', 'runDiscardBtn', 'runDismissBtn', 'runZonesLink'].forEach((id) => {
  els[id] = { hidden: true, textContent: '', innerHTML: '', disabled: false, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k]; } };
});
const esc = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
let unit = 'c';
const kcUnit = {
  get: () => unit,
  label: () => (unit === 'f' ? '°F' : '°C'),
  fmt: (c, d, kind) => (kcUnit.toDisplay(c, kind || 'abs')).toFixed(d === undefined ? 1 : d) + ' ' + kcUnit.label(),
  toDisplay: (c, kind) => (unit === 'f' ? (kind === 'delta' || kind === 'rate' ? c * 9 / 5 : c * 9 / 5 + 32) : c),
};
const ctx = {
  window: { kcSessionRole: 'admin', kcEscapeHtml: esc, kcUnit }, Math, Number, String, Array, Object, JSON, Date, isNaN, console, Promise,
  setTimeout() { return 1; }, clearTimeout() {}, document: { getElementById: (id) => els[id] },
  pollAutotune() {}, loadZones() {}, fetch() { return Promise.resolve({}); },
  zonesCache: { zones: [] },
};
vm.createContext(ctx);
vm.runInContext('function zoneName(zi) { var raw = (zonesCache.zones[zi] && zonesCache.zones[zi].name) || ("Zone " + zi); return window.kcEscapeHtml(raw); }', ctx);
// the run card section (runCardRender and the notice lines) and the start-warning helpers
vm.runInContext(slice('// Run card: an autotune', 'function isAutotuneActive(state) {'), ctx);
vm.runInContext(slice('function computeNoModelZones(zones, profileData, thermoCount) {', 'function openFeasStartPopup('), ctx);

const ZONES = [{ name: 'Top' }, { name: 'Bottom' }, {}];
const line = (steps, zones) => { ctx.s = steps; ctx.z = zones; ctx.zonesCache.zones = zones || []; return vm.runInContext('tcStepLine(s, z)', ctx); };

assert(line(null, ZONES) === '' && line([0, 0, 0], ZONES) === '', 'no step: no line');
assert(line([-60, 0, 0], ZONES) === 'Zone Top: reading jumped by -60 °C; check the thermocouple. The firing continues.', 'exact wording, negative step in C');
assert(line([0, 75, 0], ZONES) === 'Zone Bottom: reading jumped by +75 °C; check the thermocouple. The firing continues.', 'positive step shows a plus sign');
assert(line([0, 0, -50], ZONES).indexOf('Zone 3: reading jumped by -50') === 0, 'an unnamed zone is shown by its number');
unit = 'f';
assert(line([-60, 0, 0], ZONES) === 'Zone Top: reading jumped by -108 °F; check the thermocouple. The firing continues.', 'Fahrenheit: a difference, 60 C = 108 F, not 140 F');
assert(line([0, 50, 0], ZONES).indexOf('+90 °F') > 0, '+50 C reads +90 F (no +32 offset)');
unit = 'c';
assert(line([-60, 0, -25], ZONES).indexOf('Zone Top:') === 0 && line([-60, 0, -25], ZONES).indexOf('Zone 3: reading jumped by -25') > 0, 'two zones: both in zone order');
assert(line([-60, 0, 0], [{ name: 'A&B <x>' }]).indexOf('Zone A&amp;B &lt;x&gt;:') === 0, 'the zone name is escaped');

ctx.zonesCache.zones = ZONES;
vm.runInContext('rcTcStep = [0, -60, 0]; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtDrift.hidden === false && els.runCardCtDrift.innerHTML.indexOf('Zone Bottom: reading jumped by -60') === 0, 'runCardRender: the card and the line show for the notice alone');
vm.runInContext('rcTcStep = null; runCardRender();', ctx);
assert(els.runCardCtDrift.hidden === true, 'the line is hidden again when the key is absent');
assert(SRC.indexOf("rcTcStep = st && st.tc_step ? st.tc_step : null;") > 0, 'renderExec feeds rcTcStep from st.tc_step');

// start warning
const P = (mask) => ({ zone_mask: mask, segments: [] });
const Z = (over) => Object.assign({ zone_type: 0, relay_mask: 1, control_mode: 2, pid_kp: 5, pid_ki: 0.01, pid_kd: 0, model_k_dc: 1000, model_tau_s: 300, model_dead_time_s: 30, name: 'Top' }, over || {});
const nm = (zones, mask, tcn) => { ctx.zz = zones; ctx.pp = P(mask); ctx.tn = tcn; return vm.runInContext('computeNoModelZones(zz, pp, tn)', ctx).join(','); };
assert(nm([Z(), Z(), Z()], 7) === '', 'all models stored: no warning');
assert(nm([Z(), Z({ model_k_dc: 0, model_tau_s: 0, model_dead_time_s: 0 }), Z()], 7) === '1', 'PID gains but no model: warns for that zone');
assert(nm([Z({ model_dead_time_s: 0 }), Z(), Z()], 7) === '0', 'a model without a dead time is not a usable model (the executor needs all three)');
assert(nm([Z({ model_tau_s: 0 }), Z(), Z()], 7) === '0', 'a model without tau counts as missing');
assert(nm([Z(), Z({ model_k_dc: 0, model_tau_s: 0, model_dead_time_s: 0 }), Z()], 5) === '', 'a zone outside the profile zone mask is not named');
assert(nm([Z({ pid_kp: 0, pid_ki: 0, model_k_dc: 0 }), Z(), Z()], 7) === '', 'no PID constants: the start refuses with its own message, no model warning');
assert(nm([Z({ control_mode: 1, model_k_dc: 0 }), Z({ control_mode: 0, model_k_dc: 0 }), Z({ zone_type: 1, model_k_dc: 0 })], 7) === '', 'bang-bang, OFF and on/off zones have no loop to model');
assert(nm([Z({ control_mode: 3, model_k_dc: 0 }), Z(), Z()], 7) === '0', 'PID_FUZZY counts as PID');
const NOM = { model_k_dc: 0, model_tau_s: 0, model_dead_time_s: 0 };
assert(nm([Z(NOM), Z(NOM), Z(NOM)], 7, 3) === '0,1,2', 'every zone has a thermocouple: all named');
assert(nm([Z(NOM), Z(Object.assign({ relay_mask: 0 }, NOM)), Z()], 7, 3) === '0', 'a monitor-only PID zone (relay_mask 0) is not named');
assert(nm([Z(NOM), Z(NOM), Z(NOM)], 7, 2) === '0,1', 'a zone index at or past the thermocouple count is not named');
assert(nm([Z(NOM), Z(NOM), Z(NOM)], 7, undefined) === '0,1,2', 'no count known: no limit');
// only the loss model is not part of the zones JSON the check reads: a loss-less zone with a model gives nothing
assert(nm([Z({ loss_source: 0 }), Z(), Z()], 7) === '', 'a missing loss model alone gives no warning');
ctx.zonesCache.zones = [Z({ name: 'Top' }), Z({ name: '' }), Z({ name: '' })];
assert(vm.runInContext('noModelBodyHtml([0])', ctx) === '<p class="warn">Zone Top has no heating model; run autotune for best results.</p>', 'exact warning text, named zone');
assert(vm.runInContext('noModelBodyHtml([1,2])', ctx) === '<p class="warn">Zone 2 has no heating model; run autotune for best results.</p><p class="warn">Zone 3 has no heating model; run autotune for best results.</p>', 'unnamed zones by number, one line each');
assert(vm.runInContext('noModelBodyHtml([])', ctx) === '', 'no zones: no text');
// the Start button shows the popup for the warning alone and still proceeds (a warning, not a refusal)
const handler = slice("document.getElementById('runBtn').addEventListener('click'", '// 2026-09-01 (owner:');
assert(handler.indexOf('openFeasStartPopup(startName, summary, function () { proceedToStart(id, startName); }, noModel)') > 0 && handler.indexOf('summary || noModel') > 0, 'the Start handler opens the confirm popup for the warning alone and passes proceedToStart');
assert(handler.indexOf('computeNoModelZones(zonesCache.zones || [], data, zonesCache.thermo_count)') > 0, 'the Start handler passes the thermocouple count (zonesCache.thermo_count) to computeNoModelZones');
// the autotune start path never goes through the Start button handler
assert(SRC.split('computeNoModelZones(').length === 3, 'computeNoModelZones is used only by its definition and the Start handler (autotune starts never show it)');

// startwarn: the slow-kiln start warning (CAPG4_STUDY.md startwarn section). Stored models of the harness's slow plant (g1slow_plants/R_2_22000.txt, zone 0 and 2).
const SZ = (over) => Z(Object.assign({ model_k_dc: 1782.06665, model_tau_s: 21062.666, model_dead_time_s: 90.29, max_temp_c: 1300, name: 'Bottom' }, over || {}));
const SD = { loss_source: 2, loss_alpha: 0.000530265737, loss_beta: 1.40935534e-14, loss_t_amb_c: 19, loss_t_lo_c: 687.25, loss_t_hi_c: 910, model_fit_temp_c: 910, model_fit_ambient_c: 19 };
const seg = (rate, target, dwell) => ({ seg_kind: 0, ramp_c_per_hr: rate, target_c: target, dwell_min: dwell || 0 });
const BRTF6 = { zone_mask: 7, segments: [seg(316, 1083), seg(111, 1222)] };           // 316 C/h cone 6: the slow-kiln row of CAPG4_STUDY
const SLOW = { zone_mask: 7, segments: [seg(60, 1222, 10)] };                        // 60 C/h: the kiln follows it
const slow = (zones, diags, prof, pct, tcn) => { ctx.sz = zones; ctx.sd = diags; ctx.sp = prof; ctx.spct = pct; ctx.stn = tcn; return vm.runInContext('computeSlowKilnWarn(sz, sd, sp, stn, spct, 20)', ctx); };
const w1 = slow([SZ(), SZ(), SZ()], [SD, SD, SD], BRTF6, 100, 3);
assert(w1 && w1.zone >= 0 && w1.frac >= 1.75, 'an over-fast schedule with stored models warns (hold-back at least 1.75 times the budget)');
assert(w1 && w1.tempC > 1000 && w1.tempC < 1230, 'the temperature named is where the schedule outruns the kiln most (high end of the ramp)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], SLOW, 100, 3) === null, 'a schedule the model can follow does not warn');
assert(slow([SZ(NOM), SZ(NOM), SZ(NOM)], [SD, SD, SD], BRTF6, 100, 3) === null, 'zones without a stored model are skipped (they have their own warning)');
const wMix = slow([SZ(NOM), SZ(), SZ(NOM)], [SD, SD, SD], BRTF6, 100, 3);
assert(wMix && wMix.zone === 1, 'only the zone with a model is judged and named');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], BRTF6, 0, 3) === null, 'ramp assist off (stretch 0): no stretch budget, no warning');
assert(slow([SZ(), SZ(), SZ()], null, BRTF6, 100, 3) !== null, 'no loss model data (the diag fetch failed): still evaluated on the stored single K');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 0, segments: BRTF6.segments }, 100, 3) === null, 'a zone outside the profile zone mask is not judged');
assert(slow([SZ({ relay_mask: 0 }), SZ(), SZ()], [SD, SD, SD], { zone_mask: 1, segments: BRTF6.segments }, 100, 3) === null, 'a monitor-only zone is not judged');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 7, segments: BRTF6.segments.concat([seg(500, 1200)]) }, 100, 3).extra_s === w1.extra_s, 'a falling segment after the ramp adds nothing to the predicted hold-back');
// the predicted hold-back itself (threshold lowered to 0 so the fraction is returned): 100 C/h to 1222 on the slow plant's stored model
const fracAt = (diags) => { vm.runInContext('SLOWKILN_BUDGET_FRAC = 0', ctx); const w = slow([SZ(), SZ(), SZ()], diags, { zone_mask: 7, segments: [seg(100, 1222)] }, 100, 3); vm.runInContext('SLOWKILN_BUDGET_FRAC = 1.75', ctx); return w ? w.frac : 0; };
const fLoss = fracAt([SD, SD, SD]), fSingle = fracAt(null);
assert(fLoss > 0.15 && fLoss < 0.19, 'predicted hold-back of 100 C/h to 1222 C is 0.17 of its budget (model rate 0.8 of the open-loop rate)');
assert(fSingle > 0.12 && fSingle < 0.16 && fLoss > fSingle + 0.01, 'the loss model scales K and tau with temperature (0.17 against 0.14 on the single stored K)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 7, segments: [seg(150, 1222)] }, 100, 3) === null, '150 C/h to 1222 C is below the threshold (0.59 of its budget)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 7, segments: [seg(316, 1083)] }, 100, 3).frac > 1.9, '316 C/h to 1083 C predicts about twice its budget');
ctx.zonesCache.zones = [SZ({ name: 'Bottom' }), SZ({ name: '' }), SZ({ name: '' })];
const html = (w) => { ctx.ww = w; return vm.runInContext('slowKilnBodyHtml(ww)', ctx); };
unit = 'c';
assert(html({ zone: 0, tempC: 1222 }) === '<p class="warn">This schedule is faster than this kiln can follow near 1222 °C (Bottom). The firing will wait for the kiln and may end early. Consider a slower ramp.</p>', 'exact wording, named zone, Celsius');
assert(html({ zone: 1, tempC: 1100 }).indexOf('(Zone 2)') > 0, 'an unnamed zone is shown by its number');
assert(html(null) === '', 'no warning: no text');
unit = 'f';
assert(html({ zone: 0, tempC: 1222 }).indexOf(' near 2232 °F (Bottom).') > 0, 'Fahrenheit: 1222 C is shown as an absolute 2232 °F (not a difference)');
unit = 'c';
// the handler: advice only, never refuses; the warning rides in the confirm popup's extra html and Start proceeds from it
assert(handler.indexOf('slowKilnBodyHtml(computeSlowKilnWarn(') > 0 && handler.indexOf('/api/zones_diag') > 0 && handler.indexOf('/api/ramp_assist') > 0, 'the Start handler fetches the loss model and the stretch setting and adds the slow-kiln line');
assert(handler.indexOf('summary || noModel') > 0 && handler.indexOf('proceedToStart(id, startName)') > 0 && handler.split('return;').length === 2, 'the slow-kiln line never blocks Start (it only adds popup text, the handler has no return of its own besides the empty-id one)');
assert(SRC.split('computeSlowKilnWarn(').length === 3, 'computeSlowKilnWarn is used only by its definition and the Start handler');

console.log(passed + '/' + (passed + failed) + ' passed');
process.exit(failed ? 1 : 0);

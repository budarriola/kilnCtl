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
vm.runInContext(slice('// Run card: an autotune', '// Client-side multi-zone trace (2026-08-31'), ctx);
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
assert(w1 && w1.zone >= 0 && w1.frac >= 1.7, 'an over-fast schedule with stored models warns (hold-back at least 1.7 times the budget)');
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
const fracAt = (diags) => { const keepFrac = vm.runInContext('SLOWKILN_BUDGET_FRAC', ctx); vm.runInContext('SLOWKILN_BUDGET_FRAC = 0', ctx); const w = slow([SZ(), SZ(), SZ()], diags, { zone_mask: 7, segments: [seg(100, 1222)] }, 100, 3); vm.runInContext('SLOWKILN_BUDGET_FRAC = ' + keepFrac, ctx); return w ? w.frac : 0; };
const fLoss = fracAt([SD, SD, SD]), fSingle = fracAt(null);
assert(fLoss > 0.15 && fLoss < 0.19, 'predicted hold-back of 100 C/h to 1222 C is 0.17 of its budget (model rate 0.8 of the open-loop rate)');
assert(fSingle > 0.12 && fSingle < 0.16 && fLoss > fSingle + 0.01, 'the loss model scales K and tau with temperature (0.17 against 0.14 on the single stored K)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 7, segments: [seg(150, 1222)] }, 100, 3) === null, '150 C/h to 1222 C is below the threshold (0.59 of its budget)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], { zone_mask: 7, segments: [seg(316, 1083)] }, 100, 3).frac > 1.9, '316 C/h to 1083 C predicts about twice its budget');
ctx.zonesCache.zones = [SZ({ name: 'Bottom' }), SZ({ name: '' }), SZ({ name: '' })];
const html = (w) => { ctx.ww = w; return vm.runInContext('slowKilnBodyHtml(ww)', ctx); };
unit = 'c';
assert(html({ zone: 0, tempC: 1222 }) === '<p class="warn">This schedule is faster than this kiln can follow near 1222 °C (Bottom). The firing will wait for that zone as long as its limit allows, then go on without it; that zone may under-fire and the firing may end early. Consider a slower ramp.</p>', 'exact wording, named zone, Celsius');
assert(html({ zone: 1, tempC: 1100 }).indexOf('(Zone 2)') > 0, 'an unnamed zone is shown by its number');
assert(html(null) === '', 'no warning: no text');
unit = 'f';
assert(html({ zone: 0, tempC: 1222 }).indexOf(' near 2232 °F (Bottom).') > 0, 'Fahrenheit: 1222 C is shown as an absolute 2232 °F (not a difference)');
unit = 'c';
assert(SRC.split('computeSlowKilnWarn(').length === 3, 'computeSlowKilnWarn is used only by its definition and the Start handler');


vm.runInContext(slice('var FEAS_WHY', '// Configured-limit headroom warning'), ctx);
// ---- startwarn2: the stored models of the real slow plant (all three zones), the rows the threshold sits between, and the flow tests ----
const ZR = [
  { k: 1782.06665, tau: 21062.666, dead: 90.2940903, alpha: 0.000530265737, beta: 1.40935534e-14 },
  { k: 1772.30115, tau: 11283.0088, dead: 78.5485535, alpha: 0.000473055872, beta: 4.1614688e-14 },
  { k: 1520.78394, tau: 12811.916, dead: 79.2392426, alpha: 0.000528221135, beta: 5.90269343e-14 },
];
const zr = () => ZR.map((m, i) => Z({ name: ['Bottom', 'Middle', 'Top'][i], model_k_dc: m.k, model_tau_s: m.tau, model_dead_time_s: m.dead, max_temp_c: 1300 }));
const dr = () => ZR.map((m) => ({ loss_source: 2, loss_alpha: m.alpha, loss_beta: m.beta, loss_t_amb_c: 19, loss_t_lo_c: 687.25, loss_t_hi_c: 910, model_fit_temp_c: 910, model_fit_ambient_c: 19 }));
const BRTF6R = { zone_mask: 7, segments: [seg(316, 1083), seg(111, 1222)] };                                   // the over-fast row: 1.80 of its budget
const FSCG1R = { zone_mask: 7, segments: [seg(100, 250), seg(200, 500), seg(500, 1270), seg(999, 1100), seg(10, 1075)] }; // the highest normal row: 1.56
const fracOf = (zones, diags, prof) => { const keepFrac = vm.runInContext('SLOWKILN_BUDGET_FRAC', ctx); vm.runInContext('SLOWKILN_BUDGET_FRAC = 0', ctx); const w = slow(zones, diags, prof, 100, 3); vm.runInContext('SLOWKILN_BUDGET_FRAC = ' + keepFrac, ctx); return w ? w.frac : 0; };
const fB = fracOf(zr(), dr(), BRTF6R), fF = fracOf(zr(), dr(), FSCG1R);
assert(fB > 1.75 && fB < 1.85 && slow(zr(), dr(), BRTF6R, 100, 3) !== null, 'the over-fast row (1.80 of its budget) warns');
assert(fF > 1.5 && fF < 1.65 && slow(zr(), dr(), FSCG1R, 100, 3) === null, 'the highest normal row (1.56 of its budget) does not warn: the threshold 1.7 sits between 1.56 and 1.80');
// the loss model rounding: /api/zones_diag prints the fit temperature with %.2f and the loss ceiling with %.9g of the same float (912.30 against 912.299988)
const SDR = Object.assign({}, SD, { model_fit_temp_c: 912.30, loss_t_hi_c: 912.299988 });
assert(fracAt([SDR, SDR, SDR]) > fracAt(null) + 0.01 && Math.abs(fracAt([SDR, SDR, SDR]) - fracAt([SD, SD, SD])) < 0.01, 'a non-round fit temperature printed 0.00001 above the ceiling still uses the loss model (0.01 C tolerance)');
const SDH = Object.assign({}, SD, { model_fit_temp_c: 911 });
assert((() => { const S0 = Object.assign({}, SD, { loss_source: 0 }); return fracAt([SDH, SDH, SDH]) === fracAt([S0, S0, S0]) && fracAt([SDH, SDH, SDH]) !== fracAt([SD, SD, SD]); })(), 'a fit temperature clearly above the ceiling (911 against 910) is not a usable loss model: the single stored K');
// ambient: the model's fit ambient, 20 C when absent or implausible
const SDA = (a) => Object.assign({}, SD, { model_fit_ambient_c: a });
assert(fracAt([SDA(50), SDA(50), SDA(50)]) < fracAt([SD, SD, SD]) - 0.002, 'the fit ambient of the model is used (a warmer ambient: more headroom, smaller hold-back)');
assert(fracAt([SDA(4), SDA(4), SDA(4)]) === fracAt([SDA(20), SDA(20), SDA(20)]), 'an implausible fit ambient falls back to 20 C');
// zones judged
assert(slow([SZ({ control_mode: 1 }), SZ({ control_mode: 0 }), SZ({ control_mode: 1 })], [SD, SD, SD], BRTF6, 100, 3) === null, 'bang-bang and off zones with a stale model are not judged');
assert(slow([SZ({ control_mode: 0 }), SZ(), SZ({ control_mode: 1 })], [SD, SD, SD], BRTF6, 100, 3).zone === 1, 'only the PID zone is judged and named');
assert(slow([SZ({ control_mode: 3 }), SZ(NOM), SZ(NOM)], [SD, SD, SD], BRTF6, 100, 3).zone === 0, 'PID_FUZZY is judged');
assert(slow([SZ({ zone_type: 1 }), SZ({ zone_type: 1 }), SZ({ zone_type: 1 })], [SD, SD, SD], BRTF6, 100, 3) === null, 'on/off zones are not judged');
assert(slow([SZ(NOM), SZ(NOM), SZ()], [SD, SD, SD], BRTF6, 100, 2) === null && slow([SZ(NOM), SZ(NOM), SZ()], [SD, SD, SD], BRTF6, 100, 3).zone === 2, 'a zone at or past the thermocouple count is not judged');
assert(slow([SZ({ model_dead_time_s: 0 }), SZ({ model_dead_time_s: 0 }), SZ({ model_dead_time_s: 0 })], [SD, SD, SD], BRTF6, 100, 3) === null, 'a stored model without a dead time is no model');
// the budget mirrors arrival_planned_lower_bound_s: ramp time plus dwells, and the dwell of a BLOCKING IO segment (a non-blocking one adds nothing, no segment but a ramp moves the prior temperature)
const io = (blocking, dwell) => ({ seg_kind: 1, io_blocking: blocking, ramp_c_per_hr: 0, target_c: 0, dwell_min: dwell });
const wp = (segs) => ({ zone_mask: 7, segments: segs });
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], wp([seg(316, 1083, 600), seg(111, 1222)]), 100, 3) === null, 'a long dwell enlarges the budget (the hold-back is no longer far above it)');
assert(slow([SZ(), SZ(), SZ()], [SD, SD, SD], wp([seg(316, 1083), io(1, 600), seg(111, 1222)]), 100, 3) === null, 'a blocking IO segment adds its dwell to the budget (as the executor does)');
const wIo = slow([SZ(), SZ(), SZ()], [SD, SD, SD], wp([seg(316, 1083), io(0, 600), seg(111, 1222)]), 100, 3);
assert(wIo && Math.abs(wIo.budget_s - w1.budget_s) < 1, 'a non-blocking IO segment adds nothing and does not move the prior temperature');
// the temperature named is the top of the worst step
const wTop = slow([SZ(), SZ(), SZ()], [SD, SD, SD], wp([seg(600, 1220)]), 100, 3);
assert(wTop && wTop.tempC === 1220 && wTop.seg === 1, 'the temperature and segment reported are those of the worst step (its top: 1220 C, segment 1)');
// the popup sentence under the firmware's own verdict for the same segment
const fb = (sum, notes) =>  { ctx.fs1 = sum; ctx.fn1 = notes; return vm.runInContext('feasBodyHtml(fs1, fn1)', ctx); };
const tfSum = { rollup: 'too_fast', problems: [{ n: 2, v: 'too_fast' }], unknowns: [] };
assert(fb(tfSum, { 2: 'NOTE' }).indexOf('no active cooling).<br>NOTE</li>') > 0, 'the note sits directly under the firmware verdict of its segment, inside the same bullet');
assert(fb(tfSum, { 1: 'NOTE' }).indexOf('NOTE') < 0 && fb(tfSum, null).indexOf('<br>') < 0, 'no note for a segment without a verdict, none without notes');

// ---- the Start flow, executed ----
let timers = [];
ctx.setTimeout = (f, ms) => { timers.push({ f, ms, live: true }); return timers.length; };
ctx.clearTimeout = (h) => { if (timers[h - 1]) timers[h - 1].live = false; };
const fireTimers = () => timers.filter((t) => t.live).forEach((t) => { t.live = false; t.f(); });
const tick = () => new Promise((r) => setImmediate(r));
els.profileSelect = { value: '3' }; els.runBtn = { addEventListener() {} };
vm.runInContext(slice('var START_ADVICE_TIMEOUT_MS', '// 2026-09-01 (owner:'), ctx);
ctx.profileTitleById = { 3: 'Test fire' };
ctx.popups = []; ctx.started = []; ctx.calls = [];
ctx.openFeasStartPopup = (name, summary, onProceed, extra, notes) => { ctx.popups.push({ name, summary, onProceed, extra, notes }); };
ctx.proceedToStart = (id, name) => { ctx.started.push(id + ':' + name); };
const okJson = (o) => Promise.resolve({ ok: true, json: () => Promise.resolve(o) });
const refuse = () => Promise.resolve({ ok: false, status: 403, json: () => Promise.resolve({ error: 'insufficient_role' }) });
const std = (url) => (url === '/api/zones_diag' ? okJson({ zones: dr() }) : okJson({ enabled: true, stretch_max_pct: 100 }));
const WARN = 'faster than this kiln can follow';
async function flow(prof, o) {
  o = o || {};
  ctx.popups = []; ctx.started = []; ctx.calls = []; timers = [];
  ctx.zonesCache.zones = o.zones || zr(); ctx.zonesCache.thermo_count = 3;
  ctx.fetchProfileFeas = () => Promise.resolve(Object.assign({ feasibility: 'ok' }, prof, o.feas || {}));
  ctx.fetch = (url, init) => { ctx.calls.push({ url, init }); return (o.fetch || std)(url, init); };
  const p = vm.runInContext('startButtonFlow()', ctx);
  let q = null;
  if (o.second) q = vm.runInContext('startButtonFlow()', ctx);
  if (o.fire) { await tick(); await tick(); fireTimers(); }
  await p; if (q) await q;
  return { popups: ctx.popups, started: ctx.started, calls: ctx.calls };
}
let finished = false;
(async () => {
  let r = await flow(BRTF6R);
  assert(r.popups.length === 1 && r.popups[0].extra.indexOf(WARN) > 0 && r.popups[0].extra.indexOf('(Bottom)') > 0 && r.started.length === 0, 'normal path: the popup opens and carries the slow-kiln sentence (Start waits for the operator)');
  r.popups[0].onProceed();
  assert(ctx.started.length === 1, 'the popup proceeds into the start');
  assert(r.calls.length === 2 && r.calls.every((c) => c.init && c.init.__kcCallerHandlesAuth === true), 'both reads are marked so a refusal never opens the login modal');
  r = await flow(FSCG1R);
  assert(r.popups.length === 0 && r.started.length === 1, 'a normal schedule (1.56 of its budget at the default stretch 100 and start 20 C): no popup, straight to the start');
  r = await flow(BRTF6R, { fetch: (u) => (u === '/api/ramp_assist' ? okJson({ enabled: false, stretch_max_pct: 100 }) : std(u)) });
  assert(r.popups.length === 0 && r.started.length === 1, 'ramp assist disabled: no warning');
  r = await flow(FSCG1R, { fetch: (u) => (u === '/api/zones_diag' ? okJson({ zones: dr() }) : okJson({ enabled: true })) });
  assert(r.popups.length === 0 && r.started.length === 1, 'a ramp assist answer without a stretch percentage means 100: the normal 1.56 row stays quiet (at 50 it would be 3.1)');
  r = await flow(BRTF6R, { fetch: (u) => (u === '/api/zones_diag' ? okJson({ zones: dr().map(() => Object.assign({}, SD, { loss_source: 0 })) }) : okJson({ enabled: true })) });
  assert(r.popups.length === 1 && r.popups[0].extra.indexOf(WARN) > 0, 'a ramp assist answer without a stretch percentage means the default 100');
  r = await flow(BRTF6R, { fetch: () => refuse() });
  assert(r.popups.length === 0 && r.started.length === 1 && r.calls.length === 2, 'both reads refused (user role, 403): no warning, the popup exactly as without it');
  r = await flow(BRTF6R, { fetch: () => Promise.reject(new Error('net')) });
  assert(r.popups.length === 0 && r.started.length === 1, 'fetch failure: no warning');
  r = await flow(BRTF6R, { fetch: (u) => (u === '/api/zones_diag' ? okJson({ zones: 'x' }) : okJson({ enabled: true })) });
  assert(r.popups.length === 0 && r.started.length === 1, 'unexpected shape (zones not an array): no warning');
  r = await flow(BRTF6R, { fetch: (u) => (u === '/api/zones_diag' ? okJson(null) : okJson(7)) });
  assert(r.popups.length === 0 && r.started.length === 1, 'unexpected shape (null and a number): no warning');
  r = await flow(BRTF6R, { fetch: () => new Promise(() => {}), fire: true });
  assert(r.popups.length === 0 && r.started.length === 1 && timers.some((t) => t.ms === 3000), 'fetches that never answer: after the 3 s timeout the start goes on without the warning');
  const keep = vm.runInContext('computeSlowKilnWarn', ctx);
  vm.runInContext('computeSlowKilnWarn = function () { throw new Error("boom"); }', ctx);
  r = await flow(BRTF6R);
  assert(r.popups.length === 0 && r.started.length === 1, 'the computation throws: caught, no warning, the start goes on');
  r = await flow(BRTF6R, { feas: { feasibility: 'too_fast', segments: [Object.assign(seg(316, 1083), { feasibility: 'too_fast' }), seg(111, 1222)] } });
  assert(r.popups.length === 1 && r.popups[0].summary && !r.popups[0].notes && r.started.length === 0, 'the computation throws: the firmware verdict popup still opens (only the slow-kiln line is lost)');
  ctx.computeSlowKilnWarn = keep;
  r = await flow(BRTF6R, { second: true });
  assert(r.popups.length === 1 && r.calls.length === 2, 'a second click while the first is pending does nothing (one popup, one set of reads)');
  r = await flow(BRTF6R);
  assert(r.popups.length === 1, 'after the first flow finished a new click works again');
  r = await flow(BRTF6R, { zones: [] });
  assert(r.calls.length === 0 && r.started.length === 1, 'a user-role page (empty zones cache): no admin-tier read is made at all');
  r = await flow(BRTF6R, { zones: zr().map((z) => Object.assign(z, { control_mode: 1 })) });
  assert(r.calls.length === 0, 'no zone of the profile that can be judged: no read is made');
  r = await flow(BRTF6R, { zones: zr().map((z) => Object.assign(z, { model_k_dc: 0 })) });
  assert(r.calls.length === 0, 'no stored model: no read is made');
  const tf = { feasibility: 'too_fast', segments: [Object.assign(seg(316, 1083), { feasibility: 'too_fast' }), Object.assign(seg(111, 1222), { feasibility: 'ok' })] };
  r = await flow(BRTF6R, { feas: tf });
  assert(r.popups.length === 1 && r.popups[0].notes && r.popups[0].notes[1].indexOf(WARN) >= 0, 'with a firmware verdict on the same segment the sentence is attached to it');
  assert(r.popups.length === 1 && r.popups[0].extra.indexOf(WARN) < 0, 'the sentence is not repeated in the extra paragraphs when attached to the verdict');
  const tf1 = { feasibility: 'too_fast', segments: [Object.assign(seg(316, 1083), { feasibility: 'ok' }), Object.assign(seg(111, 1222), { feasibility: 'too_fast' })] };
  r = await flow(BRTF6R, { feas: tf1 });
  assert(r.popups.length === 1 && !r.popups[0].notes && r.popups[0].extra.indexOf(WARN) > 0, 'a verdict on another segment: the sentence stands as its own paragraph');

  finished = true;
  console.log(passed + '/' + (passed + failed) + ' passed');
  process.exit(failed ? 1 : 0);
})();
process.on('exit', (code) => { if (!finished) { console.log('FAIL: the flow tests did not finish (a Start flow never settled: it would hang the button)'); process.exitCode = 1; } });

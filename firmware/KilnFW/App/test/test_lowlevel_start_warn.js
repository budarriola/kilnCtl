/* Node-only test for main_page.html's computeLowLevelWarn / lowLevelBodyHtml (ATLOWLVL-START: advice at Start when the firing's peak is far above the temperature the stored heating settings were measured at).
 * Run: node firmware/KilnFW/App/test/test_lowlevel_start_warn.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r/g, '');
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
function slice(a, b) { const s = SRC.indexOf(a), e = SRC.indexOf(b); if (s < 0 || e < 0 || e < s) throw new Error('marker not found: ' + a); return SRC.slice(s, e); }
let unit = 'c';
const kcUnit = { fmt: (c) => (unit === 'f' ? Math.round(c * 9 / 5 + 32) + ' F' : Math.round(c) + ' C') };
const ctx = { window: { kcUnit, kcEscapeHtml: (s) => String(s) }, Math, Number, isFinite, Infinity, zonesCache: { zones: [] } };
vm.createContext(ctx);
vm.runInContext('function zoneName(zi) { return zonesCache.zones[zi].name; }', ctx);
vm.runInContext(slice('function slowKilnZones(', 'function computeSlowKilnWarn('), ctx);
vm.runInContext(slice('var LOWLVL_GAP_C', 'function slowKilnText('), ctx);
const Z = (name) => ({ name: name, zone_type: 0, relay_mask: 1, control_mode: 2, model_k_dc: 1000, model_tau_s: 600, model_dead_time_s: 60 });
const noted = (d) => vm.runInContext('computeLowLevelWarn(z, ' + JSON.stringify(d) + ', p, 3)', ctx);
const prof = (peak) => ({ zone_mask: 7, segments: [{ seg_kind: 0, target_c: 600 }, { seg_kind: 0, target_c: peak }] });
const warn = (zones, fits, peak) => { ctx.zonesCache.zones = zones; ctx.z = zones; ctx.d = fits.map((f) => ({ model_fit_temp_c: f })); ctx.p = prof(peak); return vm.runInContext('computeLowLevelWarn(z, d, p, 3)', ctx); };
const Zs = [Z('Top'), Z('Middle'), Z('Bottom')];
check(warn(Zs, [586, 948, 948], 1063) === null, 'gap 477 C (the simulated case that worked): no warning');
check(warn(Zs, [586, 948, 948], 1093) !== null, 'gap 507 C (failed in simulation): warning');
const w = warn(Zs, [586, 586, 948], 1100);
check(w && w.zones.length === 2 && w.fitC === 586 && w.peakC === 1100, 'two zones named, lowest fit and the peak kept');
check(warn(Zs, [-273.15, 948, 948], 1300) === null || warn(Zs, [-273.15, 948, 948], 1300).zones.indexOf(0) < 0, 'unknown fit temperature: that zone is not judged');
const nm = [Z('Top'), Z('Middle'), Z('Bottom')]; nm[0].model_k_dc = 0;
check(warn(nm, [586, 586, 948], 1300).zones.indexOf(0) < 0, 'a zone without a stored model is not judged');
check(ctx.zonesCache.zones.length === 3 && vm.runInContext('computeLowLevelWarn(z, null, p, 3)', ctx) === null, 'no diagnostics: no warning');
ctx.z = Zs; ctx.zonesCache.zones = Zs; ctx.p = prof(1300);
check(noted([{ model_fit_temp_c: 586, loss_source: 1 }, { model_fit_temp_c: 586, loss_source: 0 }, { model_fit_temp_c: 948 }]).zones.join() === '1', 'a zone with a stored loss curve is not judged');
ctx.p = Object.assign(prof(1300), { zone_mask: 1 });
check(noted([{ model_fit_temp_c: 586 }, {}, {}]) === null, 'a firing with one heating zone is not warned (no neighbour warms it; measured fine)');
check(vm.runInContext('lowLevelBodyHtml({zones:[0,1],fitC:586,fitHiC:620,peakC:1300})', ctx).indexOf('measured at 586 C to 620 C, far') > 0, 'different fit temperatures: the range, not the lowest for both');
const t = vm.runInContext('lowLevelBodyHtml(computeLowLevelWarn(z, [{model_fit_temp_c:586},{model_fit_temp_c:586},{model_fit_temp_c:948}], p, 3))', (ctx.p = prof(1100), ctx));
check(t.indexOf('Top, Middle: their heating settings were measured at 586 C, far below this firing\'s peak of 1100 C. The kiln may fall behind near the top and the firing may end early. For best results run the autotune at a higher cone first.') >= 0, 'exact text, one sentence naming both zones');
unit = 'f';
check(vm.runInContext('lowLevelBodyHtml(computeLowLevelWarn(z, [{model_fit_temp_c:586},{model_fit_temp_c:948},{model_fit_temp_c:948}], p, 3))', ctx).indexOf('measured at 1087 F') > 0, 'the user\'s unit');
check(vm.runInContext('lowLevelBodyHtml(null)', ctx) === '', 'no warning, no text');
/* L5: a login with the role user has no diagnostics; the public zone list carries low_fit_c for a judged zone only. */
const PZ = (n, fit) => Object.assign({ name: n, zone_type: 0, relay_mask: 1 }, fit === undefined ? {} : { low_fit_c: fit });
ctx.pz = [PZ('Top', 586), PZ('Middle', 586), PZ('Bottom', 948)]; ctx.zonesCache.zones = ctx.pz; ctx.p = prof(1100);
const pw = vm.runInContext('computeLowLevelWarn(pz, null, p, 3)', ctx);
check(pw && pw.zones.join() === '0,1' && pw.fitC === 586 && pw.peakC === 1100, 'role user: the warning comes from the public low_fit_c');
ctx.pz = [PZ('Top'), PZ('Middle', 586), PZ('Bottom', 948)];
check(vm.runInContext('computeLowLevelWarn(pz, null, p, 3)', ctx) === null || vm.runInContext('computeLowLevelWarn(pz, null, p, 3)', ctx).zones.join() === '1', 'role user: a zone without low_fit_c is not judged');
ctx.pz = [PZ('Top', 586), PZ('Middle', 586), PZ('Bottom', 948)]; ctx.p = Object.assign(prof(1100), { zone_mask: 1 });
check(vm.runInContext('computeLowLevelWarn(pz, null, p, 3)', ctx) === null, 'role user: one heating zone, no warning');
ctx.p = prof(1063);
check(vm.runInContext('computeLowLevelWarn(pz, null, p, 3)', ctx) === null, 'role user: gap 477 C, no warning');
check(/noModel \+= lowLevelBodyHtml\(computeLowLevelWarn\(zonesCache\.zones \|\| \[\], res\[1\] && Array\.isArray\(res\[1\]\.zones\) \? res\[1\]\.zones : null, data/.test(SRC), 'the call needs no diagnostics (role user: null) and is not inside an "if diagnostics" guard');
check(SRC.indexOf('lowLevelBodyHtml(computeLowLevelWarn(') > SRC.indexOf('function startButtonFlow'), 'startButtonFlow calls it');
if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');

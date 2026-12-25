/* Node-only test for main_page.html's weak-zone release by time cap notice (WZNOTE): capReleaseNoticeHtml() via leadEndNoticeHtml().
 * Run: node firmware/KilnFW/App/test/test_weak_zone_note.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const { loadKcDur } = require('./_kcdur_loader.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(cond, label) { if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const start = SRC.indexOf('// WZNOTE: a weak zone released by the time cap');
const end = SRC.indexOf('// finshort (docs/sim/CAPG4_STUDY.md)');
if (start < 0 || end < 0) throw new Error('WZNOTE section not found in main_page.html');
const esc = (x) => String(x).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
function mk(unit) {
  const win = { kcUnit: loadKcUnit(unit), kcEscapeHtml: esc };
  loadKcDur(win);
  const ctx = { window: win, Math, Number, String, Array, Object, isNaN, zonesCache: { zones: [{ name: 'Top' }, { name: 'Bottom' }, {}, { name: 'A<b>&C' }] } };
  vm.createContext(ctx);
  vm.runInContext('function zoneName(zi) { var raw = (zonesCache.zones[zi] && zonesCache.zones[zi].name) || ("Zone " + (zi + 1)); return window.kcEscapeHtml(raw); }', ctx);
  vm.runInContext(SRC.slice(start, end), ctx);
  return (st) => { ctx.st = st; return vm.runInContext('leadEndNoticeHtml(st)', ctx); };
}
const run = (w, state) => ({ state: state || 'running', weak_release: Object.assign({ zone: 1, mask: 2, reason: 'cap', held_min: 45, e: 0, s: 0, short_c: [0, 38, 0] }, w) });
const c = mk('C'), f = mk('F');
let t = c(run({}));
assert(/Released: Bottom was 38\s.{0,3}C below target after the firing waited 45 min\./.test(t) && /continues without waiting for it; that zone may end under-fired/.test(t), 'C, one zone, running: ' + t);
t = f(run({}));
assert(/Bottom was 68\s.{0,3}F below target/.test(t), 'F: a difference converts by 9/5, no +32: ' + t);
t = c(run({ mask: 3, short_c: [12, 38, 0] }));
t = c(run({ mask: 3, short_c: [12, 38, 0], held_min_z: [20, 135, 0], held_min: 135 }));
assert(/Top was 12\s.{0,3}C below target after the firing waited 20 min/.test(t) && /Bottom was 38\s.{0,3}C below target after the firing waited 2 h 15 min/.test(t), 'two zones released at different times each show their own wait: ' + t);
t = c(run({ mask: 3, short_c: [12, 38, 0] }));
assert(/Top was 12/.test(t) && /Bottom was 38/.test(t) && /them/.test(t), 'two zones both listed: ' + t);
t = c(run({ held_min: 135 }));
assert(/after the firing waited 2 h 15 min/.test(t), 'duration over an hour is not minutes only: ' + t);
t = c(run({}, 'done'));
assert(/Released zone: Bottom was 38\s.{0,3}C below target after the firing waited 45 min\. The firing finished its program; that zone was not waited for and may be under-fired\. This is not a fault\./.test(t) && !/finished short/.test(t), 'end of run (a cap release does not end the firing): ' + t);
t = c(run({ short_c: [0, 0, 0] }));
assert(/Released: Bottom after the firing waited/.test(t), 'shortfall unknown: zone named without a number: ' + t);
t = c(run({ mask: 8, short_c: [0, 0, 0, 20], held_min_z: [0, 0, 0, 5] }));
assert(t.indexOf('A&lt;b&gt;&amp;C was 20') >= 0 && t.indexOf('<b>') < 0, 'a zone name with < and & is escaped: ' + t);
assert(c({ state: 'running', weak_release: { mask: 0, reason: 'none' } }) === '', 'no release: nothing');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

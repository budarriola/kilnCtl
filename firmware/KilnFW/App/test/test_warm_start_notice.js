/* Node-only test for main_page.html's warmStartNoticeHtml (WARMNOTE / STEPCLOCK): the line on the run card when a firing joined its program part way.
 * Real kcDur and kcUnit from app.js. Run: node firmware/KilnFW/App/test/test_warm_start_notice.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcDur } = require('./_kcdur_loader.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r/g, '');
const a = SRC.indexOf('function warmStartNoticeHtml(st) {');
if (a < 0) throw new Error('warmStartNoticeHtml not found');
const body = SRC.slice(a, SRC.indexOf('\n}\n', a) + 2);
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
function load(unit, names) {
  const win = {};
  loadKcDur(win);
  win.kcUnit = loadKcUnit(unit);
  win.kcEscapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  const ctx = { window: win, Array, Number, String, zonesCache: { relay_names: names || [] } };
  vm.createContext(ctx);
  vm.runInContext(body, ctx);
  return ctx.warmStartNoticeHtml;
}
const st = (o) => Object.assign({ state: 'running', segment_count: 6, warm: { c: 337.8, e: 2, r: [[1, 12]] } }, o || {});
const F = load('f', ['Vent', 'Fan']);
const C = load('c', ['Vent', 'Fan']);
const hot = F(st());
check(/The kiln was already at 640\s\u00b0F, so the firing joined the program at step 3 of 6\./.test(hot), 'hot start: kiln temperature in F and step 3 of 6 (entry 2 is 0-based)');
check(hot.indexOf('Vent stays on for 12 min more.') >= 0, 'a relay step still running is named with its minutes');
check(C(st()).indexOf('already at 337.8') < 0 && C(st()).indexOf('already at 338') >= 0, 'C: the temperature in the selected unit');
check(F(st({ warm: { c: 337.8, e: 0, r: [] } })).indexOf('stays on') < 0 && F(st({ warm: { c: 337.8, e: 0, r: [] } })).indexOf('step 1 of 6') >= 0, 'relay step over: only the first sentence');
check(F(st({ warm: { c: 337.8, e: 2, r: [[1, 0]] } })).indexOf('stays on') < 0, 'a relay step with 0 minutes left (over) is not told');
check(F(st({ warm: { c: 337.8, e: 2, r: [[2, 72]] } })).indexOf('Fan stays on for 1 h 12 min more.') >= 0, 'over 59 minutes: 1 h 12 min');
check(F(st({ warm: { c: 337.8, e: 2, r: [[1, 12], [2, 5]] } })).indexOf('Vent stays on for 12 min more. Fan stays on for 5 min more.') >= 0, 'two relay steps, two sentences');
check(F(st({ warm: { c: 337.8, e: 2, r: [[3, 5], [12, 7]] } })).indexOf('Relay 3 stays on for 5 min more. IO 2 stays on for 7 min more.') >= 0, 'unnamed relay and an IO line');
check(F(st({ warm: { c: 337.8, e: 2, r: [[1, 5]] } })).replace('Vent', '').length > 0 && load('f', ['<b>"Vent"</b>'])(st()).indexOf('<b>') < 0, 'the relay name is escaped');
check(F(st({ warm: undefined })) === '' && F({ state: 'running', segment_count: 6 }) === '', 'cold start (no warm key): nothing');
check(F(st({ state: 'done' })) === '' && F(st({ state: 'idle' })) === '' && F(st({ state: 'paused' })) !== '', 'only while running or paused');
check(F(st({ segment_count: 0 })) === '' && F(null) === '', 'no program or no status: nothing');
check(F(st()) !== '' && /stays on/.test(F(st())), 'logged out: the same line (no login field is read)');
process.exit(failed ? 1 : 0);

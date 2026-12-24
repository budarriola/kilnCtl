/* Node-only test for HWINDOW-G3 on zones_page.html: the heater window input's maximum and help text say
 * 30 to 60 s, and heaterWindowView() (extracted verbatim from the page) shows the clamp note ONLY when the
 * stored window is above the served limit, with the clamped value in the input.
 * Run: node firmware/KilnFW/App/test/test_zones_heater_window_note.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8');
const LINES = SRC.split('\n').map((l) => l.replace(/\r$/, ''));

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}

const start = LINES.indexOf('function heaterWindowView(z, maxMs) {');
if (start < 0) throw new Error('heaterWindowView not found in zones_page.html');
const end = LINES.findIndex((l, i) => i > start && l === '}');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(LINES.slice(start, end + 1).join('\n') + '\nthis.view = heaterWindowView;', ctx);
const view = ctx.view;

let v = view({ heater_window_ms: 180000, heater_min_on_ms: 30000, heater_min_off_ms: 2000 }, 60000);
assert(v.note === 'Stored value 180 s is above the limit; the kiln uses 60 s, and minimum on and off times are limited to 20 s. Save to keep 60 s.', 'note text for a stored 180 s window, says min on/off are limited to 20 s');
assert(v.w === 60000, 'input shows the clamped window');
assert(v.on === 20000 && v.off === 2000, 'min on is cut to a third of the window, a small min off is kept');
v = view({ heater_window_ms: 60000, heater_min_on_ms: 10000, heater_min_off_ms: 2000 }, 60000);
assert(v.note === '' && v.w === 60000, 'no note at exactly the limit');
v = view({ heater_window_ms: 30000 }, 60000);
assert(v.note === '' && v.w === 30000, 'no note below the limit');
v = view({}, 60000);
assert(v.note === '' && v.w === 0, 'no note for an unset window');
v = view({ heater_window_ms: 60001 }, 60000);
assert(v.note !== '' && v.w === 60000, 'note one millisecond above the limit');
assert(/class="window"[^>]*max="60000"|max="60000"[^>]*class="window"/.test(SRC), 'window input has max 60000');
assert(SRC.indexOf('Heater window must be between 30000 and 60000 ms (30 to 60 seconds)') !== -1, 'help text gives ms with seconds in brackets');
assert(SRC.indexOf('<label>Window (ms, 30000 to 60000,') !== -1, 'label names the ms unit like the hint');
assert(SRC.indexOf('windowClampNote') !== -1 && /hwv\.note/.test(SRC), 'the note element is rendered from the view');
const SAF = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
// The safety page's re-post helper, extracted verbatim and executed (the wizard's zoneToPostParams is executed in
// test_setup_wizard.js).
const SL = SAF.split('\n').map((l) => l.replace(/\r$/, ''));
const ss = SL.indexOf('function passthroughClamped(z, p, v) {');
if (ss < 0) throw new Error('passthroughClamped not found in safety_config_page.html');
const se = SL.findIndex((l, i) => i > ss && l === '}');
const sctx = {};
vm.createContext(sctx);
vm.runInContext(SL.slice(ss, se + 1).join('\n') + '\nthis.f = passthroughClamped;', sctx);
const pc = sctx.f;
const stored = { heater_window_ms: 180000, heater_min_on_ms: 30000, heater_min_off_ms: 45000 };
assert(pc(stored, ['window'], 180000) === 60000, 'safety page: stored 180000 window re-posts as 60000');
assert(pc(stored, ['minon'], 30000) === 20000, 'safety page: stored min on 30000 re-posts as 20000');
assert(pc(stored, ['minoff'], 45000) === 20000, 'safety page: stored min off 45000 re-posts as 20000');
assert(pc(stored, ['kp'], 7) === 7, 'safety page: other fields untouched');
const ok60 = { heater_window_ms: 60000, heater_min_on_ms: 15000, heater_min_off_ms: 12000 };
assert(pc(ok60, ['window'], 60000) === 60000 && pc(ok60, ['minon'], 15000) === 15000 && pc(ok60, ['minoff'], 12000) === 12000,
  'safety page: a 60000 window keeps its own min values');
assert(/v = passthroughClamped\(z, p, v\);/.test(SAF), 'safety page re-post loop calls the helper');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

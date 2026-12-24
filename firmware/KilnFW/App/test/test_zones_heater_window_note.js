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
assert(v.note === 'Stored value 180 s is above the limit; the kiln uses 60 s. Save to keep 60 s.', 'note text for a stored 180 s window');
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
assert(SRC.indexOf('Heater window must be between 30 and 60 seconds') !== -1, 'help text says 30 to 60 seconds');
assert(SRC.indexOf('windowClampNote') !== -1 && /hwv\.note/.test(SRC), 'the note element is rendered from the view');
const WIZ = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'setup_wizard_page.html'), 'utf8');
const SAF = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'safety_config_page.html'), 'utf8');
assert(/add\('window', hwClamp \? 60000 :/.test(WIZ) && /add\('minon', hwClamp \? Math\.min\(/.test(WIZ),
  'wizard re-posts a stored window above 60 s clamped (window and min on)');
assert(/p\[0\] === 'window'\) v = 60000/.test(SAF) && /v > 20000\) v = 20000/.test(SAF),
  'safety page re-posts a stored window above 60 s clamped (window and min on/off)');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

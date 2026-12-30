/* Node-only test for main_page.html's offZoneStartLine() (WIZ2-R2 M4): the start confirmation names a heater zone of the program that is
 * switched off ("Zone 3 is switched off and will not heat."), the same words as the readiness item. Also pins that proceedToStart()
 * puts the line into the confirmation text.
 * Run: node firmware/KilnFW/App/test/test_off_zone_start.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function slice(a, b) {
  const s = SRC.indexOf(a), e = SRC.indexOf(b);
  if (s < 0 || e < 0 || e < s) throw new Error('marker not found: ' + a + ' .. ' + b);
  return SRC.slice(s, e);
}
const asked = [];
const ctx = { window: { kcConfirm: (t) => { asked.push(t); return Promise.resolve(false); } }, zonesCache: { zones: [] }, Promise, console,
  fetchProfileFeas: () => Promise.resolve({ zone_mask: 7 }), lastWatchdogPanicDisabled: false };
vm.createContext(ctx);
vm.runInContext('var ZONE_CONTROL_MODE_OFF = 0;', ctx);
vm.runInContext(slice('function offZoneStartLine(zones, profileData) {', 'function proceedToStart(id, startName) {'), ctx);
const heater = (mode, relay) => ({ zone_type: 0, control_mode: mode, relay_mask: relay === undefined ? 1 : relay });
const line = (zones, mask) => { ctx.z = zones; ctx.m = mask; return vm.runInContext('offZoneStartLine(z, { zone_mask: m })', ctx); };
assert(line([heater(2), heater(2), heater(0)], 7) === 'Zone 3 is switched off and will not heat.', 'one Off heater zone is named');
assert(line([heater(0), heater(2), heater(0)], 7) === 'Zones 1 and 3 are switched off and will not heat.', 'two Off zones are named together');
assert(line([heater(2), heater(2), heater(0)], 3) === '', 'an Off zone that is not in the program is not mentioned');
assert(line([heater(2), heater(2), heater(2)], 7) === '', 'all On: nothing to say');
assert(line([heater(2), heater(2), { zone_type: 1, control_mode: 0, relay_mask: 4 }], 7) === '', 'an on/off device is not a heater zone');
assert(line([heater(2), heater(2), heater(0, 0)], 7) === '', 'a zone without a relay is not named');
assert(line([], 7) === '' && line(null, 7) === '', 'no zone list: no line');
assert(/offZoneStartLine\(zonesCache\.zones/.test(SRC) && /'Start firing "' \+ startName \+ '" now\? This energises the heaters and will run for hours\.' \+ \(offLine \? ' ' \+ offLine : ''\)/.test(SRC),
  'proceedToStart() puts the line into the start confirmation');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

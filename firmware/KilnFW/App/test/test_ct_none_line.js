/* Node-only test for main_page.html's "relay is on but no current flows" notice (G12): ctNoneLine() builds the run card line from
 * /api/profile_exec "ct_none" (zone bits 0-6, bit 7 = every zone with a usable CT shows it: name the main contactor). runCardRender() is
 * exercised for real (fake DOM): the card shows for the notice alone, also while the run is idle. Advice only.
 * Run: node firmware/KilnFW/App/test/test_ct_none_line.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}

const start = SRC.indexOf('// Run card: an autotune');
const end = SRC.indexOf('// Client-side multi-zone trace (2026-08-31');
if (start < 0 || end < 0) throw new Error('run card section not found in main_page.html');
const els = {};
['runCard', 'runCardNotice', 'runCardCtDrift', 'runCardCtNone', 'runCardText', 'runCardMsg', 'runAbortBtn', 'runAcceptBtn', 'runDiscardBtn', 'runDismissBtn', 'runZonesLink'].forEach((id) => {
  els[id] = { hidden: true, textContent: '', innerHTML: '', disabled: false, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k]; } };
});
const esc = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
const ctx = {
  window: { kcSessionRole: 'admin', kcEscapeHtml: esc }, Math, Number, String, Array, Object, JSON, Date, isNaN, console, Promise,
  setTimeout() { return 1; }, clearTimeout() {}, document: { getElementById: (id) => els[id] },
  pollAutotune() {}, loadZones() {}, fetch() { return Promise.resolve({}); },
  zonesCache: { zones: [] },
};
vm.createContext(ctx);
vm.runInContext('function zoneName(zi) { var raw = (zonesCache.zones[zi] && zonesCache.zones[zi].name) || ("Zone " + zi); return window.kcEscapeHtml(raw); }', ctx);
vm.runInContext(SRC.slice(start, end), ctx);
const line = (mask, zones) => { ctx.m = mask; ctx.zonesCache.zones = zones || []; ctx.z = zones || []; return vm.runInContext('ctNoneLine(m, z)', ctx); };
const ZONES = [{ name: 'Top' }, { name: 'Bottom' }, {}];

assert(line(0, ZONES) === '', 'no bit: no line');
assert(line(1, ZONES) === 'Zone Top: relay is on but no current flows. Check the element, its wiring and the relay.', 'one zone: exact wording');
assert(line(4, ZONES) === 'Zone 3: relay is on but no current flows. Check the element, its wiring and the relay.', 'an unnamed zone is shown by its number');
const two = line(3, ZONES);
assert(two.indexOf('Zone Top: relay') === 0 && two.indexOf('Zone Bottom: relay') > 0, 'two zones: both lines in zone order');
assert(line(135, ZONES) === 'No zone draws current: check the main contactor and the supply.', 'bit 7: the contactor wording replaces the zone lines');
assert(line(128, ZONES) === 'No zone draws current: check the main contactor and the supply.', 'bit 7 alone also names the contactor');
assert(/emergency stop is pressed, which is the likely cause/.test(line(192, ZONES)) && /main contactor and the supply/.test(line(192, ZONES)), 'bit 6 with bit 7: the E-stop is named as the likely cause, contactor and supply as the alternative');
assert(line(195, ZONES).indexOf('emergency stop') > 0 && line(131, ZONES).indexOf('emergency stop') < 0, 'bit 6 only matters with bit 7');
assert(line(1, [{ name: 'A&B <x>' }]).indexOf('Zone A&amp;B &lt;x&gt;: relay') === 0, 'the zoneName() helper escapes the name');

ctx.zonesCache.zones = ZONES;
vm.runInContext('rcCtNone = 1; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtNone.hidden === false && els.runCardCtNone.innerHTML.indexOf('Zone Top: relay is on') === 0, 'runCardRender: the card and the line show for the notice alone (idle)');
vm.runInContext('rcCtNone = 0; runCardRender();', ctx);
assert(els.runCard.hidden === true && els.runCardCtNone.hidden === true, 'runCardRender: no bit, card hidden again');

assert(SRC.indexOf('id="runCardCtNone"') > 0, 'the run card has the element');
assert(/rcCtNone = st \? \(st\.ct_none \| 0\) : 0;/.test(SRC), 'renderExec feeds ct_none (absent = 0, no idle zeroing)');
assert(/document\.getElementById\('runCard'\)\.hidden = !\(m\.show \|\| rcMsg \|\| rcNotice \|\| ctd \|\| ctn\);/.test(SRC), 'the run card shows for the notice alone');

// SENSOR-SILENT: the "current sensor gave no reading" line
const sline = (mask, zones) => { ctx.m = mask; ctx.zonesCache.zones = zones || []; ctx.z = zones || []; return vm.runInContext('ctSilentLine(m, z)', ctx); };
assert(sline(0, ZONES) === '', 'SENSOR-SILENT: no bit, no line');
assert(sline(1, ZONES) === 'The current sensor of Top gave no usable reading for 5 minutes in this firing. Check the current sensor setup.', 'SENSOR-SILENT: exact wording');
assert(sline(4, ZONES).indexOf('The current sensor of Zone 3 gave no usable reading') === 0, 'SENSOR-SILENT: an unnamed zone is shown by its number');
assert(sline(3, ZONES).indexOf('of Top') > 0 && sline(3, ZONES).indexOf('of Bottom') > 0, 'SENSOR-SILENT: two zones, both named');
ctx.zonesCache.zones = ZONES;
vm.runInContext('rcCtNone = 0; rcCtSilent = 2; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtNone.innerHTML.indexOf('of Bottom gave no usable reading') > 0, 'SENSOR-SILENT: the card shows for the notice alone');
vm.runInContext('rcCtSilent = 0; runCardRender();', ctx);
assert(els.runCard.hidden === true, 'SENSOR-SILENT: cleared, card hidden');
assert(/rcCtSilent = st \? \(st\.ct_silent \| 0\) : 0;/.test(SRC), 'SENSOR-SILENT: renderExec feeds ct_silent');
console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed > 0 ? 1 : 0);

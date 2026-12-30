/* Node-only test for main_page.html's TCNOISE notice (docs/sim/TCNOISE_STUDY.md): tcNoiseLine(), the run card line from /api/profile_exec "tc_noise"
 * (bit n = zone n+1: the zone's thermocouple reading jumps when its own heater switches). Advice only; shown for the notice alone; also when logged out (no zone names: Zone n).
 * Run: node firmware/KilnFW/App/test/test_tc_noise_notice.js   (exit 0 all-pass, 1 otherwise) */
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

const ZONES = [{ name: 'Top' }, { name: 'Bottom' }, {}];
const TXT = ' thermocouple reading jumps when its heater switches. Check the thermocouple, its tube and wires when the kiln is cold and unplugged.';
const line = (mask, zones) => { ctx.m = mask; ctx.z = zones; ctx.zonesCache.zones = zones || []; return vm.runInContext('tcNoiseLine(m, z)', ctx); };

assert(line(0, ZONES) === '' && line(undefined, ZONES) === '', 'no bit: no line');
assert(line(1, ZONES) === 'Top' + TXT, 'exact wording, the configured name of the zone');
assert(line(2, ZONES) === 'Bottom' + TXT, 'zone 2 by its name');
assert(line(4, ZONES) === 'Zone 3' + TXT, 'an unnamed zone by number');
assert(line(1, null) === 'Zone 1' + TXT && line(1, []) === 'Zone 1' + TXT, 'logged out (no zone names known): by number');
assert(line(5, ZONES) === 'Top' + TXT + ' Zone 3' + TXT, 'two zones: both, in zone order');
assert(line(1, [{ name: 'A&B <x>' }]).indexOf('A&amp;B &lt;x&gt;' + TXT) === 0, 'the zone name is escaped');
assert(line(1, ZONES).indexOf('jumps when its heater switches') > 0 && !/autotune/i.test(line(1, ZONES)), 'plain words for a potter');

ctx.zonesCache.zones = ZONES;
vm.runInContext('rcTcNoise = 2; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtDrift.hidden === false && els.runCardCtDrift.innerHTML === 'Bottom' + TXT, 'runCardRender: the card and the line show for the notice alone');
vm.runInContext('rcTcStep = [0, -60, 0]; runCardRender();', ctx);
assert(els.runCardCtDrift.innerHTML.indexOf('Zone Bottom: reading jumped by -60') === 0 && els.runCardCtDrift.innerHTML.indexOf('Bottom' + TXT) > 0, 'next to the reading-step notice both show, the step first');
vm.runInContext('rcTcStep = null; rcTcNoise = 0; runCardRender();', ctx);
assert(els.runCardCtDrift.hidden === true, 'the line is hidden again when the key is absent');
assert(SRC.indexOf("rcTcNoise = st ? (st.tc_noise | 0) : 0;") > 0, 'renderExec feeds rcTcNoise from st.tc_noise');
{ const k = SRC.indexOf('rcTcNoise = st ? (st.tc_noise | 0) : 0;'); const ls = SRC.lastIndexOf('\n', k) + 1, le = SRC.indexOf('\n', k); assert(k > 0 && SRC.slice(ls, le).indexOf('kcSessionRole') < 0, 'the line is fed in renderExec without an admin check (monitoring information is public)'); }
process.stdout.write(passed + ' passed, ' + failed + ' failed\n');
process.exit(failed ? 1 : 0);

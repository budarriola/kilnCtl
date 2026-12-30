/* Node-only test for main_page.html's stuck-on relay notice (WELD-REPORT): weldLine() builds the run card line from /api/profile_exec "weld" (bit n = zone n+1).
 * The words are the LCD's (ui_page_home_weld_text): "<zone>: relay stuck on. Breaker off, replace relay". runCardRender() is exercised for real (fake DOM): the card shows
 * for the notice alone, also while the run is idle.
 * Run: node firmware/KilnFW/App/test/test_weld_line.js   (exit 0 all-pass, 1 otherwise) */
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
const line = (mask, zones) => { ctx.m = mask; ctx.zonesCache.zones = zones || []; ctx.z = zones || []; return vm.runInContext('weldLine(m, z)', ctx); };
const ZONES = [{ name: 'Top' }, { name: 'Bottom' }, {}];

assert(line(0, ZONES) === '', 'no bit: no line');
assert(line(1, ZONES) === 'Top: relay stuck on. Breaker off, replace relay.', 'one zone: exact wording (the LCD line without its final full stop)');
assert(line(4, ZONES) === 'Zone 3: relay stuck on. Breaker off, replace relay.', 'an unnamed zone is shown by its number');
const two = line(3, ZONES);
assert(two.indexOf('Top: relay stuck on') === 0 && two.indexOf('Bottom: relay stuck on') > 0, 'two zones: both named, in zone order');
assert(line(8, ZONES) === '', 'bits above the three zones are ignored');
assert(line(1, [{ name: 'A&B <x>' }]).indexOf('A&amp;B &lt;x&gt;: relay') === 0, 'the zoneName() helper escapes the name');

ctx.zonesCache.zones = ZONES;
vm.runInContext('rcWeld = 2; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtNone.hidden === false && els.runCardCtNone.innerHTML.indexOf('Bottom: relay stuck on') === 0, 'runCardRender: the card and the line show for the notice alone (idle)');
vm.runInContext('rcWeld = 0; runCardRender();', ctx);
assert(els.runCard.hidden === true && els.runCardCtNone.hidden === true, 'runCardRender: no bit, card hidden again');
assert(/rcWeld = st \? \(st\.weld \| 0\) : 0;/.test(SRC), 'renderExec feeds weld (absent = 0)');
console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed > 0 ? 1 : 0);

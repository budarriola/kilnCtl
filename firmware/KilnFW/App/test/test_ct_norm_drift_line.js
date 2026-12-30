/* Node-only test for main_page.html's stored-normal-current drift notice (ctnormdrift): ctDriftLine() builds the run card line from
 * /api/profile_exec "ct_drift" (zone bitmask) and "ct_drift_a" (the window mean current behind each bit) and the zones list (name,
 * normal_current_a). runCardRender() is exercised for real (fake DOM) so the card shows for the notice alone, also while the run is idle.
 * Run: node firmware/KilnFW/App/test/test_ct_norm_drift_line.js   (exit 0 all-pass, 1 otherwise) */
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
const line = (mask, means, zones) => { ctx.m = mask; ctx.a = means; ctx.z = zones; ctx.zonesCache.zones = zones || []; return vm.runInContext('ctDriftLine(m, a, z)', ctx); };

const ZONES = [
  { name: 'Top', normal_current_a: 7.6 },
  { name: 'Bottom', normal_current_a: 7.6 },
  { normal_current_a: 12 },
];
const UP = ' If the element was replaced, run Measure Normal Current on the Zones page.';
const DOWN = ' Check the element and its wiring. Run Measure Normal Current only after replacing an element.';

assert(line(0, [13, 0, 0], ZONES) === '', 'no bit set: no line');
assert(line(1, [13.04, 0, 0], ZONES) === 'Zone Top draws 13.0 A; the stored normal is 7.6 A.' + UP, 'above normal: exact wording, stored mean, one decimal');
assert(line(2, [0, 5.04, 0], ZONES) === 'Zone Bottom draws 5.0 A; the stored normal is 7.6 A.' + DOWN, 'below normal: check the element and wiring, measure only after replacing');
assert(line(4, [0, 0, 18], ZONES) === 'Zone 3 draws 18.0 A; the stored normal is 12.0 A.' + UP, 'an unnamed zone is shown by its number');
const two = line(3, [13, 5, 0], ZONES);
assert(two.indexOf('Zone Top draws 13.0 A') === 0 && two.indexOf('Zone Bottom draws 5.0 A') > 0, 'two zones: both lines in zone order');
assert(line(1, [13, 0, 0], [{ name: 'A&B <x>', normal_current_a: 7.6 }]).indexOf('Zone A&amp;B &lt;x&gt; draws') === 0, 'the page zoneName() helper escapes the name');
assert(line(1, [9.0, 0, 0], ZONES) === '', 'hidden once the page-held normal is within 20 pct of the stored mean (re-measured: 9.0 vs 7.6 is 18 pct)');
assert(line(1, [9.2, 0, 0], ZONES) !== '', 'still shown at 21 pct');
assert(line(1, [13, 0, 0], [{ name: 'Top', normal_current_a: 13.4 }]) === '', 'hidden after the normal was re-measured at the new current');
assert(line(1, null, ZONES).indexOf('Zone Top draws a different current') === 0, 'no means (older firmware): the line is shown without numbers');
assert(line(1, [13, 0, 0], [{ name: 'Top' }]).indexOf('draws a different current') > 0, 'no normal held by the page: no numbers');

// runCardRender for real: shown for the notice alone, while idle, hidden when cleared
ctx.zonesCache.zones = ZONES;
vm.runInContext('rcCtMask = 1; rcCtMeans = [13, 0, 0]; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtDrift.hidden === false && els.runCardCtDrift.innerHTML.indexOf('Zone Top draws 13.0 A') === 0, 'runCardRender: the card and the notice line show for the notice alone');
vm.runInContext('rcCtMask = 0; rcCtMeans = [0, 0, 0]; runCardRender();', ctx);
assert(els.runCard.hidden === true && els.runCardCtDrift.hidden === true, 'runCardRender: no bit, card hidden again');
ctx.zonesCache.zones = [{ name: 'Top', normal_current_a: 13.1 }, ZONES[1], ZONES[2]];
vm.runInContext('rcCtMask = 1; rcCtMeans = [13, 0, 0]; runCardRender();', ctx);
assert(els.runCardCtDrift.hidden === true && els.runCard.hidden === true, 'runCardRender: re-measured normal (13.1 vs mean 13.0) hides the notice');

// wiring pinned by source scan: element, the poll feeds mask and means (also when idle), the card shows for the notice alone
assert(SRC.indexOf('id="runCardCtDrift"') > 0, 'the run card has the notice element');
assert(/rcCtMask = st \? \(st\.ct_drift \| 0\) : 0; rcCtMeans = st && st\.ct_drift_a \? st\.ct_drift_a : null;/.test(SRC), 'renderExec feeds ct_drift and ct_drift_a with no idle zeroing');
assert(!/rcCtCur/.test(SRC), 'the live /api/status current is not used for the notice');
assert(/document\.getElementById\('runCard'\)\.hidden = !\(m\.show \|\| rcMsg \|\| rcNotice \|\| ctd \|\| ctn\);/.test(SRC), 'the run card shows for the notice alone');


// tcdrop: the reading-dropout notice. "tc_drops" = held events this run per zone, "tc_drop_s" = the longest, seconds. Shown from 1 event on; advice only.
const tcl = (n, s, names, f) => { ctx.tn_ = n; ctx.ts_ = s; ctx.tnm = names || ZONES; ctx.tf_ = f | 0; ctx.zonesCache.zones = ctx.tnm; return vm.runInContext('tcDropLine(tn_, ts_, tnm, tf_)', ctx); };
assert(tcl([0, 0, 0], [0, 0, 0]) === '' && tcl(null, null) === '', 'tcdrop: no events, no line');
assert(tcl([0, 3, 0], [0, 11, 0]) === 'Zone Bottom thermocouple reading dropped out 3 times this run (longest 11 s). Check its connector.', 'tcdrop: exact wording');
assert(tcl([1, 0, 0], [2, 0, 0]).indexOf('dropped out 1 time this run (longest 2 s)') > 0, 'tcdrop: one event is singular');
assert(tcl([0, 0, 2], [0, 0, 4]).indexOf('Zone 3 thermocouple') === 0, 'tcdrop: an unnamed zone is shown by its number');
assert(tcl([1, 0, 5], [2, 0, 9]).split('Check its connector.').length === 3, 'tcdrop: two zones, two sentences');
assert(tcl([1], [2], [{ name: 'A&B <x>' }]).indexOf('Zone A&amp;B &lt;x&gt; thermocouple') === 0, 'tcdrop: names are escaped');
assert(tcl([0, 2, 0], [0, 7, 0], null, 2) === 'Zone Bottom thermocouple reading dropped 2 times this run (longest 7 s). Check its connector.', 'tcdrop: a fast-fall event says "reading dropped"');
assert(tcl([1, 2, 0], [3, 7, 0], null, 2).indexOf('Zone Top thermocouple reading dropped out 1 time') === 0 && tcl([1, 2, 0], [3, 7, 0], null, 2).indexOf('Zone Bottom thermocouple reading dropped 2 times') > 0, 'tcdrop: a zone without a fall keeps "dropped out" next to one with a fall');
const heldTag = (st, zi) => { ctx.ht_ = st; ctx.hz_ = zi; return vm.runInContext('tcHeldTag(ht_, hz_)', ctx); };
assert(heldTag({ tc_held: 2 }, 1).indexOf('(held)') > 0 && heldTag({ tc_held: 2 }, 0) === '' && heldTag({}, 1) === '' && heldTag(null, 1) === '' && heldTag({ tc_held: 3 }, null) === '', 'tcdrop: the (held) tag shows only on a zone whose bit is set');
assert(/label \+ tcHeldTag\(st, zi\) \+ pidButtonHtml\(zi\) \+ '<\/span><span class="temp">'/.test(SRC) && /zoneName\(zi\) \+ '<\/span>' \+ tcHeldTag\(st, zi\) \+ pidButtonHtml\(zi\)/.test(SRC), 'tcdrop: both the channel tile and the J7 tile carry the held tag');
assert(SRC.indexOf('rcTcdF = st ? (st.tc_fall | 0) : 0;') > 0, 'tcdrop: the poll feeds tc_fall');
ctx.zonesCache.zones = ZONES;
vm.runInContext('rcCtMask = 0; rcCtMeans = null; rcTcdN = [2, 0, 0]; rcTcdS = [7, 0, 0]; runCardRender();', ctx);
assert(els.runCard.hidden === false && els.runCardCtDrift.innerHTML.indexOf('Zone Top thermocouple reading dropped out 2 times') === 0, 'tcdrop: the card shows for the notice alone (also idle)');
vm.runInContext('rcCtMask = 1; rcCtMeans = [13, 0, 0]; runCardRender();', ctx);
assert(els.runCardCtDrift.innerHTML.indexOf('Zone Top draws 13.0 A') === 0 && els.runCardCtDrift.innerHTML.indexOf('dropped out 2 times') > 0, 'tcdrop: both notices can show together');
vm.runInContext('rcCtMask = 0; rcCtMeans = null; rcTcdN = null; rcTcdS = null; runCardRender();', ctx);
assert(els.runCard.hidden === true, 'tcdrop: cleared when the status carries no events');
assert(/rcTcdN = st && st\.tc_drops \? st\.tc_drops : null; rcTcdS = st && st\.tc_drop_s \? st\.tc_drop_s : null;/.test(SRC), 'tcdrop: renderExec feeds the arrays with no idle zeroing');

console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed > 0 ? 1 : 0);

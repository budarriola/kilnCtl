/* Node-only test for main_page.html's stored-normal-current drift notice (ctnormdrift): ctDriftLine() builds the run card line from
 * /api/profile_exec "ct_drift" (zone bitmask), the zones list (name, ct_mask, normal_current_a) and /api/status ct_current_a.
 * Extracts the real source and runs it in a Node vm; no DOM needed for the pure function. Wiring is pinned by source scan.
 * Run: node firmware/KilnFW/App/test/test_ct_norm_drift_line.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
const LINES = SRC.split('\n').map((l) => l.replace(/\r$/, ''));

let passed = 0, failed = 0;
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); }
}

const start = LINES.findIndex((l) => l.indexOf('function ctDriftLine(') === 0);
if (start < 0) throw new Error('ctDriftLine not found in main_page.html');
let end = -1;
for (let i = start + 1; i < LINES.length; i++) { if (LINES[i] === '}') { end = i; break; } }
const FN = LINES.slice(start, end + 1).join('\n');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(FN, ctx);
const line = (mask, zones, cur) => { ctx.m = mask; ctx.z = zones; ctx.c = cur; return vm.runInContext('ctDriftLine(m, z, c)', ctx); };

const ZONES = [
  { name: 'Top', ct_mask: 1, normal_current_a: 7.6 },
  { name: 'Bottom', ct_mask: 2, normal_current_a: 7.6 },
  { ct_mask: 4, normal_current_a: 12 },
];

assert(line(0, ZONES, [13, 7.6, 12]) === '', 'no bit set: no line (hidden)');
assert(line(1, ZONES, [13.04, 7.6, 12]) ===
  'Zone Top draws 13.0 A; the stored normal is 7.6 A. Run Measure Normal Current on the Zones page.', 'zone 0 set: name, one-decimal amps, exact wording');
assert(line(2, ZONES, [13, 5.04, 12]).indexOf('Zone Bottom draws 5.0 A; the stored normal is 7.6 A.') === 0, 'zone 1 set uses its own channel and name');
assert(line(4, ZONES, [13, 7.6, 18]).indexOf('Zone 3 draws 18.0 A; the stored normal is 12.0 A.') === 0, 'an unnamed zone falls back to its number, amps one decimal');
const two = line(3, ZONES, [13, 5, 12]);
assert(two.indexOf('Zone Top draws') === 0 && two.indexOf('Zone Bottom draws') > 0, 'two zones: both named in zone order');
assert(line(1, ZONES, null).indexOf('Zone Top draws a different current than its stored normal.') === 0, 'no live reading: the line is shown without numbers');
assert(line(1, ZONES, [null, 7.6, 12]).indexOf('draws a different current') > 0, 'a null channel reading: no numbers');
assert(line(1, [{ name: 'Top', ct_mask: 1 }], [13, 0, 0]).indexOf('draws a different current') > 0, 'no stored normal known to the page: no numbers');
assert(line(1, [{ name: 'Top', ct_mask: 3, normal_current_a: 20 }], [13, 7, 0]).indexOf('draws 20.0 A; the stored normal is 20.0 A') > 0, 'multiple channels in a zone mask are summed');

// wiring pinned by source scan: element, feed from /api/profile_exec, and the card un-hides for the notice alone
assert(SRC.indexOf('id="runCardCtDrift"') > 0, 'the run card has the notice element');
assert(/rcCtMask = st && st\.state !== 'idle' \? \(st\.ct_drift \| 0\) : 0;/.test(SRC), 'renderExec feeds ct_drift (cleared while idle)');
assert(/document\.getElementById\('runCard'\)\.hidden = !\(m\.show \|\| rcMsg \|\| rcNotice \|\| ctd\);/.test(SRC), 'the run card shows for the notice alone');
assert(/rcCtCur = data\.ct_current_a \|\| null;/.test(SRC), 'the status poll feeds the live CT currents');

console.log('\n' + passed + ' passed, ' + failed + ' failed');
process.exit(failed > 0 ? 1 : 0);

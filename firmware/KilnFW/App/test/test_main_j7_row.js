/* main_page.html F5: a zone with thermo_mask exactly 8 (J7) gets a temperature row from
 * status safety_temp_c; channel rows 0..2 are unchanged (no row from this helper).
 * Run: node firmware/KilnFW/App/test/test_main_j7_row.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0; const failures = [];
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; failures.push(l); console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
function run(zones, data, exec) {
  const ctx = {
    document: { createElement() { return { className: '', innerHTML: '' }; } },
    zonesCache: { zones }, window: { kcUnit: { fmt: (v) => v.toFixed(1) + 'C' } },
    isFiringActive: (x) => x === 'running' || x === 'paused',
    chColor: () => '#000', zoneName: (zi) => 'Zone ' + (zi + 1), console,
  };
  vm.createContext(ctx);
  vm.runInContext(extractFunction(SRC, 'j7ZoneRows'), ctx);
  ctx.data = data;
  return (ctx.exec = exec, vm.runInContext('j7ZoneRows(data, exec)', ctx));
}
const rows = run([{ thermo_mask: 1 }, { thermo_mask: 8 }, { thermo_mask: 2 }], { safety_temp_c: 412.3 });
assert(rows.length === 1, 'F5: exactly one J7 row for one mask-8 zone');
assert(rows[0] && /Zone 2/.test(rows[0].innerHTML) && /412\.3C/.test(rows[0].innerHTML), 'F5: J7 row names zone 2 and shows safety_temp_c');
assert(run([{ thermo_mask: 1 }, { thermo_mask: 9 }], { safety_temp_c: 1 }).length === 0, 'F5: channel-only and mixed masks get no J7 row');
const nr = run([{ thermo_mask: 8 }], { safety_temp_c: null });
assert(nr.length === 1 && /no reading yet/.test(nr[0].innerHTML), 'F5: null safety_temp_c shows no reading, not a number');
const vz = run([{ thermo_mask: 8 }], { safety_temp_c: 412.3 }, { state: 'running', zones: [{ zone: 0, actual_c: 300.5, actual_valid: true }] });
assert(vz.length === 1 && /300\.5C/.test(vz[0].innerHTML) && !/412\.3C/.test(vz[0].innerHTML), 'F7: valid zone shows actual_c');
const iz = run([{ thermo_mask: 8 }], { safety_temp_c: 412.3 }, { state: 'running', zones: [{ zone: 0, actual_c: 0, actual_valid: false }] });
assert(iz.length === 1 && /no reading yet/.test(iz[0].innerHTML) && !/412\.3C/.test(iz[0].innerHTML), 'F7: invalid zone shows no reading, not safety_temp_c');
for (const stt of ['done', 'faulted']) {
  const fz = run([{ thermo_mask: 8 }], { safety_temp_c: 412.3 }, { state: stt, zones: [{ zone: 0, actual_c: 300.5, actual_valid: true }] });
  assert(/412\.3C/.test(fz[0].innerHTML) && !/300\.5C/.test(fz[0].innerHTML), 'JW-01: state ' + stt + ' falls back to safety_temp_c');
}
const az = run([{ thermo_mask: 8 }], { safety_temp_c: 412.3 }, { state: 'running', zones: [{ zone: 3, actual_c: 300.5, actual_valid: true }] });
assert(/412\.3C/.test(az[0].innerHTML), 'JW-01: zone absent from zones[] falls back');
const nz = run([{ thermo_mask: 8 }], { safety_temp_c: 412.3 }, null);
assert(/412\.3C/.test(nz[0].innerHTML), 'JW-01: null exec status falls back');
assert(/j7ZoneRows\(data, st\)\.forEach/.test(SRC), 'F5: renderChannels uses j7ZoneRows');
const rcSrc = extractFunction(SRC, 'renderChannels');
assert(!/lastExecStatus/.test(rcSrc), 'JW-03: renderChannels never reads lastExecStatus');
assert(/ziForDuty !== null && st \?/.test(rcSrc) && /\(st\.zones \|\| \[\]\)/.test(rcSrc), 'JW-03: duty tag reads the same-tick st.zones');
console.log(passed + ' passed, ' + failed + ' failed');
if (failed) { console.log('Failures: ' + failures.join(', ')); process.exit(1); }

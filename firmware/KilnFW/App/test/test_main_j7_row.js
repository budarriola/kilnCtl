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
    document: { createElement() { return { className: '', innerHTML: '', style: {} }; } },
    zonesCache: { zones }, window: { kcUnit: { fmt: (v) => v.toFixed(1) + 'C' } },
    isFiringActive: (x) => x === 'running' || x === 'paused',
    chColor: () => '#000', zoneName: (zi) => 'Zone ' + (zi + 1), console,
  };
  vm.createContext(ctx);
  ['fmtDeltaC', 'zoneLagC', 'zoneLagTagHtml', 'zoneTileColor', 'relayNumbersForChannel', 'relayStatusHtml', 'singleZoneCtTag', 'zoneLoadTagsHtml', 'hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml', 'j7ZoneRows', 'tcHeldTag', 'pidButtonHtml'].forEach((n) => vm.runInContext(extractFunction(SRC, n), ctx));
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
const ltSrc = extractFunction(SRC, 'zoneLoadTagsHtml');
assert(/zi !== null && st \?/.test(ltSrc) && /\(st\.zones \|\| \[\]\)/.test(ltSrc), 'JW-03: duty tag reads the same-tick st.zones');
assert(/zoneLoadTagsHtml\(data, st, ziForDuty\)/.test(rcSrc), 'channel rows and J7 rows share zoneLoadTagsHtml');
// Coordinator item: a J7 zone shows its relay state like a channel zone does (bench zone "Mid": relay_mask 2, thermo_mask 8).
const rz = run([{ thermo_mask: 4, relay_mask: 1 }, { thermo_mask: 8, relay_mask: 2 }], { safety_temp_c: 412.3, relays: [{ relay: 1, on: false }, { relay: 2, on: true }] });
assert(rz.length === 1 && /R1: ON/.test(rz[0].innerHTML) && !/R0/.test(rz[0].innerHTML), 'J7 row renders relay 2 (R1) state ON');
const dz = run([{ thermo_mask: 8, relay_mask: 2 }], { safety_temp_c: 412.3, relays: [{ relay: 2, on: false }] }, { state: 'running', zones: [{ zone: 0, duty: 0.5 }] });
assert(/duty 50%/.test(dz[0].innerHTML) && /R1: off/.test(dz[0].innerHTML), 'J7 row shows duty and relay off');
// Item 3 with the live bench data: channel 0 is assigned to no zone (masks 4, 8, 2), valid=false,
// fault_status=65, stale -- it must not render at all (owner 2026-12-05), never as a red fault.
{
  const els = {};
  const mk = () => ({ className: '', innerHTML: '', style: {}, children: [], appendChild(c) { this.children.push(c); }, addEventListener() {}, dataset: {} });
  const ctx = {
    document: { createElement: mk, getElementById: (id) => (els[id] = els[id] || mk()) },
    zonesCache: { zones: [{ thermo_mask: 4, relay_mask: 1 }, { thermo_mask: 8, relay_mask: 2 }, { thermo_mask: 2, relay_mask: 4 }] },
    window: { kcUnit: { fmt: (v) => v.toFixed(1) + 'C' } },
    isFiringActive: () => false, chColor: () => '#000', zoneName: (zi) => 'Zone ' + (zi + 1),
    faultText: () => 'OPEN', console, lastChannelsData: null, lastJ7St: null,
    attachLongPress() {}, renderSafetyCard() { return null; }, renderCurrentCard() { return null; }, setTimeout, clearTimeout,
  };
  vm.createContext(ctx);
  ['fmtDeltaC', 'zoneLagC', 'zoneLagTagHtml', 'zoneTileColor', 'relayNumbersForChannel', 'relayStatusHtml', 'singleZoneCtTag', 'zoneLoadTagsHtml', 'hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml', 'zoneIndexForChannel', 'j7ZoneRows', 'zoneOrderedRows', 'tcHeldTag', 'pidButtonHtml', 'renderChannels']
    .forEach((n) => vm.runInContext(extractFunction(SRC, n), ctx));
  ctx.data = { thermo_ready: true, relays: [], safety_temp_c: 400,
    channels: [{ channel: 0, valid: false, fault_status: 65, spi_failed: false, stale: true, age_ms: 99999, unassigned: true },
               { channel: 1, valid: true, temp_c: 250, cj_c: 20, fault_status: 0, spi_failed: false, stale: false, age_ms: 100 },
               { channel: 2, valid: true, temp_c: 260, cj_c: 20, fault_status: 0, spi_failed: false, stale: false, age_ms: 100 }] };
  let err = null;
  try { vm.runInContext('renderChannels(data, null)', ctx); } catch (e) { err = e; }
  const kids = (els.channels && els.channels.children) || [];
  assert(!err && kids.length >= 2, 'renderChannels runs on the live-shaped data' + (err ? ': ' + err.message : ''));
  // Owner 2026-11-29: rows follow the zones page order (zone index), J7 in its own slot.
  // Bench: Zone 1 = TC2, Zone 2 = J7, Zone 3 = TC1, TC0 unassigned (owner 2026-12-05: not shown).
  const order = kids.map((k) => (/Zone \d|Channel \d/.exec(k.innerHTML.replace(/title="[^"]*"/g, "")) || ['?'])[0]).join(',');
  assert(order === 'Zone 1,Zone 2,Zone 3', 'dashboard rows in zone order, no unassigned row (got ' + order + ')');
  // Owner 2026-12-05: an unassigned channel is not shown on the dashboard at all (no card,
  // no "unused" placeholder, no fault), while the assigned channel 1 still renders.
  const all = kids.map((k) => k.innerHTML).join('\n');
  assert(!/Channel 0/.test(all) && !/unused/.test(all) && !/class="fault"/.test(all), 'unassigned channel 0 is not rendered');
  assert(/Zone 3/.test(all) && /250\.0C/.test(all), 'assigned channel 1 still renders as its zone');
}
// Owner 2026-12-05: the idle chart, autotune and firing series skip unassigned channels too.
{
  const ds = extractFunction(SRC, 'drawIdleDots');
  assert(/!c\.unassigned/.test(ds), 'drawIdleDots filters out unassigned channels');
  // WEBGRAPH review 2: the series go by zone through its thermo_mask (zoneActualC), so a channel no zone uses is never drawn as a zone
  const n = ['sampleAutotuneZoneTemps', 'sampleFiringZoneTemps'].filter((f) => /zoneActualC\(zi,/.test(extractFunction(SRC, f))).length;
  assert(n === 2, 'autotune and firing per-zone series go by zone (thermo_mask), unassigned channels are skipped (found ' + n + ')');
}
console.log(passed + ' passed, ' + failed + ' failed');
if (failed) { console.log('Failures: ' + failures.join(', ')); process.exit(1); }

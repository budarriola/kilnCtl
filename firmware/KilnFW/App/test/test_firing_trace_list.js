/* histlead: the zones page firing-trace list marks older (compensated) records. Run: node firmware/KilnFW/App/test/test_firing_trace_list.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8').replace(/\r/g, '');
const i = SRC.indexOf('function firingTraceKindNote(f) {');
if (i < 0) throw new Error('firingTraceKindNote not found');
const j = SRC.indexOf('\n}\n', i) + 3;
const ctx = vm.createContext({});
new vm.Script(SRC.slice(i, j)).runInContext(ctx);
let bad = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) bad++; }
check(ctx.firingTraceKindNote({ temp_kind: 'compensated' }).indexOf('temperatures: controller value (older record)') !== -1, 'compensated entry is labelled');
check(ctx.firingTraceKindNote({ temp_kind: 'measured' }) === '', 'measured entry has no note');
check(ctx.firingTraceKindNote({}) === '', 'entry from older firmware (no temp_kind) has no note');
check(SRC.indexOf("firingTraceKindNote(f) + '</li>'") !== -1, 'the list builder calls it');
console.log(bad ? bad + ' FAILED' : 'all passed');
process.exit(bad ? 1 : 0);

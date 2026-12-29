/* Node test for main_page.html's execSegmentRowHtml() (LCDFIX 8): the run card names the segment of a firing, and for an autotune run (the executor's own
 * schedule, segment_count 0, profile id 255) the autotune phase, or no row, never "Segment 1 / 0 (ramping)". Run: node firmware/KilnFW/App/test/test_exec_segment_row.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let failed = 0;
function check(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

const m = SRC.match(/function execSegmentRowHtml\(st\) \{[\s\S]*?\r?\n\}\r?\n/);
check(!!m, 'execSegmentRowHtml found in main_page.html');
const lab = SRC.match(/var AUTOTUNE_PHASE_LABEL = \{[\s\S]*?\r?\n\};/);
check(!!lab, 'AUTOTUNE_PHASE_LABEL found in main_page.html');
const ctx = { window: { kcEscapeHtml: function (s) { return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;'); } }, lastAutotuneStatus: null };
vm.createContext(ctx);
vm.runInContext(lab[0] + '\n' + m[0], ctx);
const f = ctx.execSegmentRowHtml;
const firing = f({ segment_index: 1, segment_count: 4, dwelling: false, profile_id: 3 });
check(/Segment<\/span>.*2 \/ 4 \(ramping\)/.test(firing), 'a firing shows "2 / 4 (ramping)"');
check(/3 \/ 4 \(dwelling\)/.test(f({ segment_index: 2, segment_count: 4, dwelling: true, profile_id: 3 })), 'a dwelling firing shows dwelling');
const atRun = { segment_index: 0, segment_count: 0, dwelling: false, profile_id: 255 };
check(f(atRun) === '', 'an autotune run with no autotune status shows no row');
ctx.lastAutotuneStatus = { state: 'aborted' };
let row = f(atRun);
check(/Autotune phase/.test(row) && /ABORTED/.test(row) && !/Segment/.test(row) && !/ 0 \(/.test(row), 'an ended autotune shows its phase, not a segment');
ctx.lastAutotuneStatus = { state: 'allzones' };
check(f(atRun) === '', 'a running all-zones autotune has no phase label here (the one-zone states settling and relay cycling are gone)');
ctx.lastAutotuneStatus = { state: 'idle' };
check(f(atRun) === '', 'an unknown or idle autotune state shows no row');
check(f({ segment_index: 0, segment_count: 0, dwelling: false, profile_id: 3 }) === '', 'a run with no segments never prints "1 / 0"');
check(/execSegmentRowHtml\(st\)/.test(SRC) && !/\(st\.segment_index \+ 1\) \+ ' \/ ' \+ st\.segment_count/.test(SRC.replace(/function execSegmentRowHtml[\s\S]*?\r?\n\}\r?\n/, '')), 'the run card calls it and keeps no second copy of the row');
process.exit(failed ? 1 : 0);

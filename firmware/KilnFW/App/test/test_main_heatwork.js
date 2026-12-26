/* main_page.html: per-zone heat-work (equivalent cone) bar. Loads the page's real functions.
 * Run: node firmware/KilnFW/App/test/test_main_heatwork.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  if (b === -1) { b = a; } // one-line function
  return lines.slice(a, b + 1).join('\n');
}
const ctx = { window: { kcUnit: { fmt: (v, d, k) => 'U' + v.toFixed(d) + ':' + k } }, console };
vm.createContext(ctx);
['hwConeLabel', 'heatworkBarHtml', 'zoneHeatworkHtml'].forEach((n) => vm.runInContext(extractFunction(SRC, n), ctx));
const bar = (hw, at) => vm.runInContext('heatworkBarHtml(' + JSON.stringify(hw) + ', ' + (at ? 'true' : 'false') + ')', ctx);

let h = bar({ active: true, cone: '5', target_cone: '6', pct: 45.2, eq_c: 1190.4 });
assert(/Heat work: cone 5 reached, 45% of cone 6</.test(h), 'shows cone reached, percent and target');
assert(/width:45\.2%/.test(h), 'fill width is the percent');
assert(/title="[^"]*Equivalent temperature U1190:abs"/.test(h), 'tooltip uses kcUnit.fmt abs');
assert(/title="Estimate only: long holds may read high\./.test(h), 'tooltip says it is an estimate and long holds may read high');
h = bar({ cone: '05HALF', target_cone: '5HALF', pct: 150, eq_c: 1015 });
assert(/cone 05\u00bd reached, 100% of cone 5\u00bd/.test(h) && /width:100%/.test(h), 'half cone labels and pct clamped to 100');
h = bar({ cone: '6', target_cone: '6', pct: 99.9, eq_c: 1222 });
assert(/99% of cone 6/.test(h), 'pct below 100 never displays as 100');
h = bar({ cone: '5', target_cone: null, pct: null, eq_c: 1000 });
assert(/Heat work: cone 5 reached</.test(h) && !/ of cone/.test(h) && !/%</.test(h.replace(/width:0%/, '')) && /width:0%/.test(h), 'no-target text has no percent, empty fill');
h = bar({ cone: null, target_cone: '6', pct: 0, eq_c: null });
assert(/Heat work: below cone 022/.test(h) && !/Equivalent temperature/.test(h), 'below-022 text, no tooltip temperature without eq_c');
// next-cone line: an autotune (no target cone) or a target already reached
h = bar({ cone: '07', target_cone: '08', pct: 100, eq_c: 1000, next_cone: '06', next_pct: 39.4 }, true);
assert(/Heat work: about cone 07, 39% of the way to cone 06</.test(h) && /width:39\.4%/.test(h), 'autotune: about cone X, N% of the way to cone Y; bar shows the next-cone percent');
h = bar({ cone: '07', target_cone: '08', pct: 100, eq_c: 1000, next_cone: '06', next_pct: 39.4 }, false);
assert(/about cone 07, 39% of the way to cone 06/.test(h) && !/reached/.test(h), 'target already reached (pct 100) in a normal firing: same next-cone line');
h = bar({ cone: '07', target_cone: null, pct: null, eq_c: 1000, next_cone: '06', next_pct: 12 }, true);
assert(/about cone 07, 12% of the way to cone 06/.test(h) && /width:12%/.test(h), 'autotune with no target cone at all');
h = bar({ cone: '05HALF', target_cone: '5', pct: 100, eq_c: 1000, next_cone: '6', next_pct: 5 }, true);
assert(/about cone 05\u00bd, 5% of the way to cone 6</.test(h), 'half cone label in the next-cone line');
h = bar({ cone: '5', target_cone: '6', pct: 45.2, eq_c: 1190.4, next_cone: '6', next_pct: 45.2 }, false);
assert(/Heat work: cone 5 reached, 45% of cone 6</.test(h) && /width:45\.2%/.test(h), 'a normal firing below its target cone keeps today text and bar');
h = bar({ cone: '14', target_cone: '14', pct: 100, eq_c: 1000, next_cone: null, next_pct: null }, true);
assert(/Heat work: cone 14 reached, 100% of cone 14</.test(h) && !/of the way/.test(h), 'last cone of the table (no next cone): plain text');
h = bar({ cone: '07', target_cone: '08', pct: 100, eq_c: 1000 }, true);
assert(/cone 07 reached, 100% of cone 08/.test(h), 'firmware without next_cone: unchanged text');
h = bar({ cone: null, target_cone: '6', pct: 0, eq_c: null, next_cone: '022', next_pct: 3 }, true);
assert(/below cone 022/.test(h) && !/of the way/.test(h), 'no cone reached yet: below cone 022 even with a next cone');
assert(bar(null) === '' && vm.runInContext('heatworkBarHtml(undefined)', ctx) === '', 'hidden when object is null/absent');
const z = (st, zi) => { ctx.st = st; ctx.zi = zi; return vm.runInContext('zoneHeatworkHtml(st, zi)', ctx); };
const okHw = { cone: '06', target_cone: '04', pct: 10, eq_c: 1000 };
assert(/cone 06 reached/.test(z({ zones: [{ zone: 0 }, { zone: 1, heatwork: okHw }] }, 1)), 'picks the zone by index');
const atHw = { cone: '07', target_cone: '08', pct: 100, eq_c: 1000, next_cone: '06', next_pct: 39 };
assert(/of the way to cone 06/.test(z({ profile_id: 255, zones: [{ zone: 0, heatwork: atHw }] }, 0)), 'status profile_id 255 (the autotune pseudo-profile) selects the next-cone line');
assert(z({ profile_id: 255, zones: [{ zone: 0, heatwork: Object.assign({}, atHw, { pct: 10 }) }] }, 0).indexOf('of the way') > 0 &&
  z({ profile_id: 3, profile_name: 'autotune', zones: [{ zone: 0, heatwork: Object.assign({}, atHw, { pct: 10 }) }] }, 0).indexOf('of the way') < 0 &&
  z({ profile_name: 'Cone 6', zones: [{ zone: 0, heatwork: Object.assign({}, atHw, { pct: 10 }) }] }, 0).indexOf('of the way') < 0, 'a normal firing below its target is not switched to the next-cone line');
assert(z({ zones: [{ zone: 0, heatwork: okHw }] }, 1) === '' && z(null, 0) === '' && z({ zones: [{ zone: 0 }] }, 0) === '' && z({ zones: [{ zone: 0, heatwork: okHw }] }, null) === '',
  'no bar for missing zone / null status / absent object / null zone index');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

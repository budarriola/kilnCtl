/* PLAN-LEFT: main_page.html's planFromNow() -- the web graph's dashed future line is the plan still to come, joined at
 * the present commanded setpoint. Extracts the real function by marker (same method as test_firing_chart.js).
 * Run: node firmware/KilnFW/App/test/test_plan_from_now.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
const LINES = SRC.split('\n').map((l) => l.replace(/\r$/, ''));
const a = LINES.findIndex((l) => l.startsWith('function planFromNow('));
if (a === -1) throw new Error('planFromNow not found');
const b = LINES.findIndex((l, i) => i > a && l === '}');
const ctx = vm.createContext({});
new vm.Script(LINES.slice(a, b + 1).join('\n')).runInContext(ctx);
const planFromNow = ctx.planFromNow;

let passed = 0, failed = 0;
function assert(c, label) { if (c) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const same = (x, y) => JSON.stringify(x) === JSON.stringify(y);

// 20 -> 400 C at 600 C/h, 60 min hold, 400 -> 700 C at 300 C/h, 30 min hold: 11280 s.
const PLAN = [{ t: 0, c: 20 }, { t: 2280, c: 400 }, { t: 5880, c: 400 }, { t: 9480, c: 700 }, { t: 11280, c: 700 }];
const run = (o) => Object.assign({ state: 'running', elapsed_s: 0, remaining_s: 11280, target_c: 20 }, o);

assert(same(planFromNow(PLAN, 11280, run({})).map((p) => p.t), [0, 2280, 5880, 9480, 11280]), 'plain firing at the start: the plan itself');
// 30 min ramp-lock wait: setpoint held at 320 C, elapsed 3600, remaining 9480.
const w = planFromNow(PLAN, 11280, run({ elapsed_s: 3600, remaining_s: 9480, target_c: 320 }));
assert(same(w, [{ t: 3600, c: 320 }, { t: 4080, c: 400 }, { t: 7680, c: 400 }, { t: 11280, c: 700 }, { t: 13080, c: 700 }]),
  'after a ramp-lock wait: joined at (now, present setpoint), the rest shifted by the wait');
assert(w[w.length - 1].t === 3600 + 9480, 'the dashed line ends at elapsed + remaining');
const hold = planFromNow(PLAN, 11280, run({ elapsed_s: 4680, remaining_s: 6600, target_c: 400 }));
assert(hold[0].t === 4680 && hold[0].c === 400 && hold[hold.length - 1].t === 4680 + 6600, 'mid-hold');
assert(same(planFromNow(PLAN, 11280, run({ elapsed_s: 100, remaining_s: 4200, target_c: 500 })).slice(0, 2), [{ t: 100, c: 500 }, { t: 2500, c: 700 }]),
  'resumed after power loss: starts from the present setpoint');
assert(planFromNow(PLAN, 11280, run({ remaining_s: null })) === PLAN, 'remaining unknown: plan unchanged');
assert(planFromNow(PLAN, 11280, run({ remaining_s: 20000 })) === PLAN, 'remaining longer than the plan: plan unchanged');
assert(planFromNow(PLAN, 11280, { state: 'idle' }) === PLAN, 'idle: plan unchanged');
assert(planFromNow(PLAN, 11280, null) === PLAN, 'no status: plan unchanged');
assert(planFromNow(PLAN, 11280, run({ elapsed_s: 11000, remaining_s: 0, target_c: 700 })).length === 1, 'nothing left: just the present point');

console.log(passed + ' passed, ' + failed + ' failed');
process.exitCode = failed ? 1 : 0;

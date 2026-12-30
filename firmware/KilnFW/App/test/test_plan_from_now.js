/* PLAN-LEFT: main_page.html's planFutureFor() / historyPlanPoints() -- the web graph's dashed future line is the plan still to come (the firmware's
 * plan_ahead points), joined at the present commanded setpoint. Extracts the real function by marker (same method as test_firing_chart.js).
 * Run: node firmware/KilnFW/App/test/test_plan_from_now.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
const LINES = SRC.split('\n').map((l) => l.replace(/\r$/, ''));
function slice(startPrefix) {
  const a = LINES.findIndex((l) => l.startsWith(startPrefix));
  if (a === -1) throw new Error(startPrefix + ' not found');
  const b = LINES.findIndex((l, i) => i > a && l === '}');
  return LINES.slice(a, b + 1).join('\n');
}
const ctx = vm.createContext({ activePlan: null, lastExecStatus: null });
new vm.Script(slice('function planFutureFor(') + '\n' + slice('function historyPlanPoints(')).runInContext(ctx);
const planFutureFor = ctx.planFutureFor;

let passed = 0, failed = 0;
function assert(c, label) { if (c) { passed++; console.log('PASS: ' + label); } else { failed++; console.log('FAIL: ' + label); } }
const same = (x, y) => JSON.stringify(x) === JSON.stringify(y);

// Stored plan: 20 -> 400 C at 600 C/h, 60 min hold, 400 -> 700 C at 300 C/h, 30 min hold: 11280 s.
const PLAN = [{ t: 0, c: 20 }, { t: 2280, c: 400 }, { t: 5880, c: 400 }, { t: 9480, c: 700 }, { t: 11280, c: 700 }];
const run = (o) => Object.assign({ state: 'running', elapsed_s: 0, remaining_s: 11280, target_c: 20, plan_ahead: [[0, 20], [2280, 400], [5880, 400], [9480, 700], [11280, 700]] }, o);

assert(same(planFutureFor(PLAN, run({})).map((p) => p.t), [0, 2280, 5880, 9480, 11280]), 'plain firing at the start: the plan itself');
// Reviewer's case: last hold extended 30 min live, 240 s into ramp 2 at 420 C; the stored plan says otherwise.
const ext = planFutureFor(PLAN, run({ elapsed_s: 6120, target_c: 420, plan_ahead: [[0, 420], [3360, 700], [6960, 700]] }));
assert(same(ext, [{ t: 6120, c: 420 }, { t: 9480, c: 700 }, { t: 13080, c: 700 }]), 'extended last hold: the firmware points, shifted by elapsed, no dip back to 400 and the peak on time');
// ramp-lock wait: the firmware already carries it.
const w = planFutureFor(PLAN, run({ elapsed_s: 3600, target_c: 320, plan_ahead: [[0, 320], [480, 400], [4080, 400], [7680, 700], [9480, 700]] }));
assert(w[0].t === 3600 && w[0].c === 320 && w[w.length - 1].t === 3600 + 9480, 'after a ramp-lock wait: joined at (now, present setpoint), ends at elapsed + remaining');
const cool = planFutureFor(PLAN, run({ elapsed_s: 100, target_c: 700, plan_ahead: [[0, 700], [7200, 200]] }));
assert(cool[1].t === 7300 && cool[1].c === 200, 'a cooling segment is drawn as sent');
assert(planFutureFor(PLAN, run({ state: 'paused', elapsed_s: 50 }))[0].t === 50, 'paused uses the same points');
// Fallbacks: the stored plan as before this work.
assert(planFutureFor(PLAN, run({ plan_ahead: undefined })) === PLAN, 'old firmware (no plan_ahead): the stored plan, unchanged');
assert(planFutureFor(PLAN, run({ plan_ahead: null })) === PLAN, 'plan_ahead null (a segment ahead has no known time): the stored plan');
assert(planFutureFor(PLAN, { state: 'idle' }) === PLAN, 'idle: the stored plan (preview)');
assert(planFutureFor(PLAN, null) === PLAN, 'no status: the stored plan');
assert(planFutureFor(PLAN, run({ plan_ahead: [[0, 'x']] })) === PLAN, 'a malformed point falls back to the stored plan');
// DONE / FAULTED: no future plan at all.
assert(planFutureFor(PLAN, run({ state: 'done', remaining_s: 0 })).length === 0, 'done: no future line');
assert(planFutureFor(PLAN, run({ state: 'faulted', remaining_s: null })).length === 0, 'faulted: no future line');

// The chart must take its plan from historyPlanPoints() (the firmware field), never straight from the stored plan.
ctx.activePlan = { points: PLAN, total_planned_s: 11280 };
ctx.lastExecStatus = run({ elapsed_s: 6120, target_c: 420, plan_ahead: [[0, 420], [3360, 700], [6960, 700]] });
assert(same(vm.runInContext('historyPlanPoints()', ctx).map((p) => p.t), [6120, 9480, 13080]), 'historyPlanPoints() returns the firmware plan, not the stored one');
const dh = LINES.findIndex((l) => l.startsWith('function drawHistoryChart('));
const dhEnd = LINES.findIndex((l, i) => i > dh && l === '}');
const dhSrc = LINES.slice(dh, dhEnd + 1).join('\n');
assert(/var planPts = historyPlanPoints\(\);/.test(dhSrc), 'drawHistoryChart draws the plan from historyPlanPoints()');
assert(dhSrc.indexOf('activePlan.points') === -1, 'drawHistoryChart never reads the stored plan points directly');

console.log(passed + ' passed, ' + failed + ' failed');
process.exitCode = failed ? 1 : 0;

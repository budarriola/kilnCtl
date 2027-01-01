/* PLAN-RELAYSTEP: profiles_page.html's segProfileCurve() (the editor's curve and total) with relay/IO steps: a blocking step holds the temperature for its
 * minutes, one that runs alongside adds nothing, the temperature before it carries to the next ramp (never 0 C). The dashboard graph and finish time take the
 * firmware's points (test_profile_plan_curve.c); main_page.html's slow-kiln budget skips relay steps for ramps (test below).
 * Run: node firmware/KilnFW/App/test/test_relay_step_curve.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const PP = fs.readFileSync(resolveDriverFile(DIR, 'profiles_page.html'), 'utf8').replace(/\r/g, '');
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
function fn(src, name) {
  const a = src.indexOf('function ' + name + '(');
  if (a < 0) throw new Error(name + ' not found');
  const b = src.indexOf('\n}\n', a);
  return src.slice(a, b + 3);
}
const ctx = vm.createContext({ Math, Number, isFinite, isNaN });
vm.runInContext(fn(PP, 'clampNum') + fn(PP, 'segProfileCurve'), ctx);
const ramp = (t, r, d) => ({ kind: 0, target_c: t, ramp_c_per_hr: r, dwell_min: d });
const io = (m, b) => ({ kind: 1, dwell_min: m, io_blocking: b });
const cur = (segs) => vm.runInContext('segProfileCurve(' + JSON.stringify(segs) + ')', ctx);
const last = (r) => r.points[r.points.length - 1];

/* the editor starts its curve flat at the first temperature step's own target, so the first step below only sets the start temperature (100 C) */
const first = ramp(100, 0, 0);
let r = cur([first, ramp(200, 100, 0)]);
check(last(r).t === 60 && last(r).temp === 200, 'no relay step: 60 min to 200 C');
r = cur([first, io(10, 1), ramp(200, 100, 0)]);
check(last(r).t === 70 && last(r).temp === 200, 'blocking relay step between two ramps adds 10 min');
check(r.points.every((p) => p.temp >= 100), 'never drops to 0 C');
check(r.points.some((p) => p.t === 10 && p.temp === 100), 'flat at 100 C for the step, the next ramp starts from 100 C');
r = cur([first, io(10, 0), ramp(200, 100, 0)]);
check(last(r).t === 60, 'alongside relay step adds nothing');
r = cur([first, ramp(200, 100, 30), io(5, 1)]);
check(last(r).t === 60 + 30 + 5 && last(r).temp === 200, 'blocking relay step after a hold adds its minutes');
r = cur([first, ramp(200, 100, 30), io(5, 0)]);
check(last(r).t === 90, 'alongside relay step last adds nothing');
r = cur([first, io(5, 1), io(7, 1), ramp(200, 100, 0)]);
check(last(r).t === 12 + 60 && last(r).temp === 200, 'two blocking relay steps in a row add both');
r = cur([first, io(5, 0), io(7, 1), ramp(200, 100, 0)]);
check(last(r).t === 7 + 60, 'alongside then blocking: only the blocking one counts');
r = cur([io(5, 1), ramp(100, 100, 0)]);
check(r.points.every((p) => p.temp === 100), 'a relay step before any temperature step does not invent a start temperature');

/* main_page.html: the slow-kiln planned time counts a blocking step's minutes only and never reads a relay step's target */
const MP = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8').replace(/\r/g, '');
const a = MP.indexOf('  var plan = 0, prior = startC;');
const b = MP.indexOf('  var budget = plan * stretchPct / 100;');
check(a > 0 && b > a, 'slow-kiln plan loop found');
const planOf = (segs, startC) => vm.runInContext('(function(segs,startC){' + MP.slice(a, b) + ' return plan; })(' + JSON.stringify(segs) + ',' + startC + ')', ctx);
const mseg = (t, r, d) => ({ seg_kind: 0, target_c: t, ramp_c_per_hr: r, dwell_min: d });
const mio = (m, bl) => ({ seg_kind: 1, target_c: 0, ramp_c_per_hr: 0, dwell_min: m, io_blocking: bl });
check(planOf([mseg(100, 100, 0), mio(10, 1), mseg(200, 100, 0)], 20) === 2880 + 600 + 3600, 'slow-kiln plan: ramp 20->100, blocking 10 min, ramp 100->200 (from 100 C, not 0 C)');
check(planOf([mseg(100, 100, 0), mio(10, 0), mseg(200, 100, 0)], 20) === 2880 + 3600, 'slow-kiln plan: alongside step adds nothing');
if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');

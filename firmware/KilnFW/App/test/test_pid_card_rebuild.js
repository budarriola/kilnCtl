/* Dashboard zone cards are rebuilt every poll; a PID button that is pressed or focused must survive that (L2), for at most 4 s, and the PID popup's
 * applying flag must not stay set when the popup was closed during Apply (L1).
 * Run: node firmware/KilnFW/App/test/test_pid_card_rebuild.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const MAIN = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function fn(name) {
  const lines = MAIN.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
let now = 1000, active = null, rendered = 0;
const ctx = { Date: { now: () => now }, document: { get activeElement() { return active; } }, lastChannelsData: null, lastJ7St: null, renderChannels() { rendered++; } };
vm.createContext(ctx);
vm.runInContext('var CH_DEFER_MAX_MS = 4000, chDeferSince = 0, pidBtnDown = false;', ctx);
['channelsRebuildDeferred', 'renderChannelsGuarded'].forEach((n) => vm.runInContext(fn(n), ctx));
const tick = (data) => { ctx.dd = data; vm.runInContext('renderChannelsGuarded(dd, null)', ctx); };
const btn = { classList: { contains: (c) => c === 'pid-btn' } }, other = { classList: { contains: () => false } };
tick({ n: 1 }); assert(rendered === 1, 'no PID button pressed or focused: the cards are rebuilt');
active = other; now += 2000; tick({ n: 2 }); assert(rendered === 2, 'another focused element does not defer the rebuild');
active = btn; now += 2000; tick({ n: 3 });
assert(rendered === 2 && ctx.lastChannelsData.n === 3, 'a focused PID button defers the rebuild, the latest data is still kept for the popup');
now += 2000; tick({ n: 4 }); assert(rendered === 2, 'still deferred 2 s later');
now += 2000; tick({ n: 5 }); assert(rendered === 3, 'after 4 s the cards are rebuilt anyway: live temperatures never freeze longer');
active = null; vm.runInContext('pidBtnDown = true', ctx); now += 2000; tick({ n: 6 }); assert(rendered === 3, 'a pressed (pointer down) PID button defers the rebuild');
vm.runInContext('pidBtnDown = false', ctx); now += 2000; tick({ n: 7 }); assert(rendered === 4, 'released: rebuilt at the next poll');
assert(/pointerdown[\s\S]{0,200}pidBtnDown = /.test(MAIN) && /renderChannelsGuarded\(data, st\)/.test(MAIN), 'the poll goes through the guarded renderer and the press is tracked');
// L1
assert(/if \(pidPopupZone !== zi\) \{ pidPopupApplying = false; return; \}/.test(MAIN), 'L1: the early return after Apply on a closed or moved popup resets pidPopupApplying');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

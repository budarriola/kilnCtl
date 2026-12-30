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
assert(/pointerdown', pidBtnPointerDown/.test(MAIN) && /renderChannelsGuarded\(data, st\)/.test(MAIN), 'the poll goes through the guarded renderer and the press is tracked');
// L1
assert(/if \(pidPopupZone !== zi\) \{ pidPopupApplying = false; return; \}/.test(MAIN), 'L1: the early return after Apply on a closed or moved popup resets pidPopupApplying');
// ---- L2: behaviour of the PID button click, the run check in Apply, and the release; L3: bound of the pressed flag
{
  const opened = []; const timers = [];
  const c2 = { Date: { now: () => now }, openPidPopupOrLogin: (z) => opened.push(z), setTimeout: (f, ms) => { timers.push({ f, ms }); return timers.length; },
    clearTimeout: (id) => { if (timers[id - 1]) timers[id - 1].dead = true; }, listeners: {} };
  vm.createContext(c2);
  vm.runInContext('var CH_DEFER_MAX_MS = 4000, chDeferSince = 0, pidBtnDown = false, pidBtnTimer = null;', c2);
  ['pidBtnSet', 'pidBtnClick', 'pidBtnPointerDown'].forEach((n) => vm.runInContext(fn(n), c2));
  const m = MAIN.match(/\['pointerup', 'pointercancel'\]\.forEach\(function \(ev\) \{ document\.addEventListener[^\n]*\n/);
  assert(!!m, 'L3: pointerup and pointercancel are listened for on the document');
  c2.document = { addEventListener: (ev, f) => { c2.listeners[ev] = f; } };
  vm.runInContext(m[0], c2);
  const pidTarget = { closest: (q) => (q === '.pid-btn' ? { getAttribute: (a) => (a === 'data-zone' ? '3' : null) } : null) };
  const plainTarget = { closest: () => null };
  c2.pidBtnClick({ target: pidTarget });
  assert(opened.length === 1 && opened[0] === 3, 'L2: clicking a PID button opens that zone\'s popup');
  c2.pidBtnClick({ target: plainTarget });
  assert(opened.length === 1, 'L2: a click elsewhere in the cards opens nothing');
  c2.pidBtnPointerDown({ target: pidTarget });
  assert(vm.runInContext('pidBtnDown', c2) === true, 'L2: pressing a PID button sets the flag');
  c2.listeners.pointerup();
  assert(vm.runInContext('pidBtnDown', c2) === false, 'L2/L3: pointerup anywhere on the document clears the flag');
  c2.pidBtnPointerDown({ target: pidTarget }); c2.listeners.pointercancel();
  assert(vm.runInContext('pidBtnDown', c2) === false, 'L3: pointercancel clears it too');
  c2.pidBtnPointerDown({ target: plainTarget });
  assert(vm.runInContext('pidBtnDown', c2) === false, 'a press elsewhere never sets it');
  c2.pidBtnPointerDown({ target: pidTarget });
  const live = timers.filter((t) => !t.dead);
  assert(live.length === 1 && live[0].ms === 4000, 'L3: one one-shot 4 s timer bounds a pressed flag whose release is lost');
  live[0].dead = true; live[0].f();
  assert(vm.runInContext('pidBtnDown', c2) === false, 'L3: the timer clears the flag when no release arrives');
  c2.pidBtnPointerDown({ target: pidTarget }); c2.pidBtnPointerDown({ target: pidTarget });
  assert(timers.filter((t) => !t.dead).length === 1, 'L3: a second press replaces the timer, never stacks one');
  c2.pidBtnClick({ target: pidTarget });
  assert(vm.runInContext('pidBtnDown', c2) === false && timers.filter((t) => !t.dead).length === 0, 'a click clears the flag and the timer');
}
{
  const els = {}; const mk = (id, v) => (els[id] = { value: v, textContent: '', disabled: false });
  const fetches = []; let runActive = true;
  const c3 = { document: { getElementById: (id) => els[id] }, pidPopupZone: 1, pidPopupApplying: false, pidPopupRunActive: () => runActive,
    fetch: (u, o) => { fetches.push({ u, o }); return new Promise(() => {}); }, Math, isFinite, isNaN, Number, Promise };
  vm.createContext(c3);
  vm.runInContext('var PID_BOUND_MIN = 0, PID_BOUND_MAX = 1000;', c3);
  ['validatePidValue', 'applyPidPopup'].forEach((n) => vm.runInContext(fn(n), c3));
  mk('pidPopupMsg', ''); mk('pidPopupKp', '5'); mk('pidPopupKi', '0.01'); mk('pidPopupKd', '0'); mk('pidPopupApplyBtn', '');
  vm.runInContext('applyPidPopup()', c3);
  assert(fetches.length === 0 && /A firing or autotune is running/.test(els.pidPopupMsg.textContent) && els.pidPopupApplyBtn.disabled === false, 'L2: Apply while a run is active sends nothing and says why');
  runActive = false; els.pidPopupMsg.textContent = '';
  vm.runInContext('applyPidPopup()', c3);
  assert(fetches.length === 1 && fetches[0].u === '/api/zones/pid' && /zone=1&kp=5&ki=0\.01&kd=0/.test(fetches[0].o.body) && els.pidPopupApplyBtn.disabled === true, 'L2: with no run Apply posts the gains');
  fetches.length = 0; runActive = true; els.pidPopupKp.value = '-1'; els.pidPopupMsg.textContent = '';
  vm.runInContext('applyPidPopup()', c3);
  assert(fetches.length === 0 && /cannot be negative/.test(els.pidPopupMsg.textContent), 'L2: an invalid value is reported before the run check');
}
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

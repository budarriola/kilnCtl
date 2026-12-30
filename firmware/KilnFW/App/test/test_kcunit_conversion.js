/* Executes app.js's real window.kcUnit IIFE and main_page.html's fmtDeltaC()
 * and pins the C/F conversion rules: absolute readings get the +32 offset,
 * deltas must not, null/NaN pass through, a garbage or missing temp_unit
 * leaves Celsius, set() posts the right form body.
 * Run: node firmware/KilnFW/App/test/test_kcunit_conversion.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const APP = fs.readFileSync(resolveDriverFile(dir, 'app.js'), 'utf8');
const MAIN = fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
function near(a, b) { return Math.abs(a - b) < 1e-9; }

const start = APP.indexOf('window.kcUnit = (function () {');
const end = APP.indexOf('\n  })();', start);
ok(start > 0 && end > start, 'sanity: found the kcUnit IIFE in app.js');

const posts = [];
const events = [];
let fetchRejects = false;
const sb = {
  Event: function (t) { this.type = t; },
  fetch: (u, init) => { posts.push({ u, init }); return fetchRejects ? Promise.reject(new Error('net')) : Promise.resolve({}); },
  console: { warn() {}, log() {} },
};
sb.window = sb;
sb.dispatchEvent = (e) => events.push(e.type);
vm.createContext(sb);
vm.runInContext(APP.slice(start, end + '\n  })();'.length), sb);
const u = sb.kcUnit;

ok(u.get() === 'c', 'default unit is Celsius');
ok(u.toDisplay(100) === 100 && u.fmt(100) === '100.0 °C', 'Celsius: identity and "100.0 °C"');
ok(u.toDisplay(null) === null && u.toDisplay(undefined) === null && u.toDisplay(NaN) === null, 'toDisplay passes null/undefined/NaN through as null');
ok(u.fmt(null) === 'n/a' && u.fmt(NaN) === 'n/a', 'fmt of a missing reading is "n/a", never "NaN" or 32');

u.updateFromStatus({ temp_unit: 'F' });
ok(u.get() === 'f' && events.indexOf('kcunitchange') !== -1, 'status temp_unit "F" switches to Fahrenheit (case-insensitive) and fires kcunitchange');
ok(near(u.toDisplay(100), 212) && near(u.toDisplay(0), 32) && near(u.toDisplay(-40), -40) && near(u.toDisplay(1060), 1940),
  'Fahrenheit: 100C=212F, 0C=32F, -40C=-40F, 1060C=1940F (absolute offset applied)');
ok(u.fmt(1000, 0) === '1832 °F', 'fmt(1000C, 0 decimals) = "1832 °F" (got "' + u.fmt(1000, 0) + '")');
ok(u.toDisplay(0) !== 0 * 9 / 5, 'an absolute 0 C is not shown as 0 F');

const n = events.length;
u.updateFromStatus({ temp_unit: 'F' });
ok(events.length === n, 'unchanged unit does not re-fire kcunitchange');
u.updateFromStatus({});
u.updateFromStatus(null);
u.updateFromStatus({ temp_unit: 7 });
ok(u.get() === 'f', 'status without a string temp_unit leaves the cached unit alone');
u.updateFromStatus({ temp_unit: 'K' });
ok(u.get() === 'c', 'an unknown unit string falls back to Celsius, not Kelvin or a throw');

fetchRejects = true;
u.set('f');
ok(u.get() === 'f' && events[events.length - 1] === 'kcunitchange', 'set("f") updates the cache optimistically and fires the event');
ok(posts[0].u === '/api/unit_pref' && posts[0].init.body === 'unit=F', 'set("f") POSTs unit=F');
u.set('garbage');
ok(u.get() === 'c' && posts[1].init.body === 'unit=C', 'set(garbage) coerces to Celsius and POSTs unit=C');

// main_page.html fmtDeltaC: a delta must scale by 9/5 with no +32.
const m = MAIN.match(/function fmtDeltaC\(c\) \{[\s\S]*?\n\}/);
ok(!!m, 'sanity: found fmtDeltaC in main_page.html');
const dsb = { window: { kcUnit: u } };
vm.createContext(dsb);
vm.runInContext(m[0] + '\nthis.fmtDeltaC = fmtDeltaC;', dsb);
u.set('f');
ok(dsb.fmtDeltaC(10) === '+18.0 °F', 'delta of +10 C shows +18.0 F, not +50 (got "' + dsb.fmtDeltaC(10) + '")');
ok(dsb.fmtDeltaC(-5) === '-9.0 °F', 'delta of -5 C shows -9.0 F with a minus sign');
ok(dsb.fmtDeltaC(0) === '+0.0 °F', 'zero delta shows +0.0 F, not 32');
u.set('c');
ok(dsb.fmtDeltaC(10) === '+10.0 °C', 'Celsius delta is unscaled');
ok(dsb.fmtDeltaC(NaN) === 'n/a', 'NaN delta is n/a');

// ---- Inputs in the selected unit (owner 2026-12-05: unit used everywhere) ----
// Minimal element stand-in: value + attributes, all readInput/bindInput use.
function El(attrs) {
  this.attrs = {};
  this.value = '';
  for (const k in (attrs || {})) this.attrs[k] = attrs[k];
  if ('value' in this.attrs) { this.value = this.attrs.value; delete this.attrs.value; }
}
El.prototype.getAttribute = function (k) { return k in this.attrs ? this.attrs[k] : null; };
El.prototype.setAttribute = function (k, v) { this.attrs[k] = String(v); };
El.prototype.removeAttribute = function (k) { delete this.attrs[k]; };
function parseAttrs(s) {
  const o = {};
  s.replace(/([a-z-]+)="([^"]*)"/g, (m, k, v) => { o[k] = v.replace(/&quot;/g, '"').replace(/&amp;/g, '&'); });
  return o;
}
const NB = ' ';

u.set('f');
ok(near(u.toDisplay(-1, 'delta'), -1.8) && near(u.toDisplay(2, 'delta'), 3.6), 'delta: -1 C = -1.8 F, 2 C = 3.6 F (no +32)');
ok(near(u.toDisplay(100, 'rate'), 180), 'rate: 100 C/hr = 180 F/hr (no +32)');
ok(near(u.toDisplay(100, 'abs'), 212) && near(u.toDisplay(100), 212), 'abs is the default kind');
ok(near(u.fromDisplay(212, 'abs'), 100) && near(u.fromDisplay(3.6, 'delta'), 2) && near(u.fromDisplay(180, 'rate'), 100),
  'fromDisplay inverts each kind');
ok(near(u.fromDisplay(2, 'delta'), 10 / 9), 'typing a 2 F offset stores 1.111 C, not 2 C');
ok(isNaN(u.fromDisplay('', 'abs')) && isNaN(u.fromDisplay(null)), 'fromDisplay of nothing is NaN');
ok(u.fmt(-1, 1, 'delta') === '-1.8' + NB + '°F', 'fmt of a delta has no +32 (got "' + u.fmt(-1, 1, 'delta') + '")');
ok(u.inputText(1060) === '1940' && u.inputText(-1, 'delta') === '-1.8' && u.inputText(33.3, 'rate') === '59.94',
  'inputText: 1940, -1.8, 59.94 (got ' + u.inputText(1060) + ', ' + u.inputText(-1, 'delta') + ', ' + u.inputText(33.3, 'rate') + ')');
ok(u.inputText(null) === '' && u.inputText(NaN, 'delta') === '', 'inputText of nothing is an empty box');

// Untouched box posts the stored C exactly, even when the F text is rounded.
let a = parseAttrs(u.inputAttrs(1 / 3, 'delta'));
let e = new El(a);
ok(a['data-tkind'] === 'delta' && a['data-tunit'] === 'f' && e.value === '0.6', 'inputAttrs: value in F, kind and unit recorded (value "' + e.value + '")');
ok(u.readInput(e) === 1 / 3, 'untouched input reads back the raw C exactly, no round-trip drift');
e.value = '3.6';
ok(near(u.readInput(e), 2), 'edited delta input: 3.6 F reads as 2 C');
e = new El(parseAttrs(u.inputAttrs(1000, 'abs')));
e.value = '212';
ok(near(u.readInput(e), 100), 'edited abs input: 212 F reads as 100 C');
e.value = '';
ok(isNaN(u.readInput(e)), 'emptied input reads NaN');
e.value = 'abc';
ok(isNaN(u.readInput(e)), 'non-number input reads NaN');
e = new El(parseAttrs(u.inputAttrs(null, 'abs')));
ok(e.value === '' && e.getAttribute('data-raw') === null, 'missing C renders an empty box with no data-raw');
e.value = '32';
ok(near(u.readInput(e), 0), 'typed into an empty F box: 32 F reads as 0 C');
ok(near(u.readInput(e, 'delta'), 32 * 5 / 9), 'explicit kind overrides data-tkind');

// A box keeps the unit it was SHOWN in, whatever the selected unit is at Save.
e = new El(parseAttrs(u.inputAttrs(null, 'abs', 'c')));
u.set('f');
e.value = '100';
ok(near(u.readInput(e), 100), 'box rendered in C, unit since switched to F: typed 100 still means 100 C');

// bindInput (DOM-built inputs) records the same attributes as inputAttrs.
e = new El();
u.bindInput(e, 2, 'delta');
ok(e.value === '3.6' && e.getAttribute('data-tkind') === 'delta' && e.getAttribute('data-tunit') === 'f' && u.readInput(e) === 2,
  'bindInput: shows 3.6 F, reads 2 C');
u.bindInput(e, null, 'delta');
ok(e.value === '' && e.getAttribute('data-raw') === null, 'bindInput of nothing clears data-raw');

// convertInputs: untouched boxes keep raw C, edited ones carry their meaning.
u.set('c');
const e1 = new El(parseAttrs(u.inputAttrs(2, 'delta')));
const e2 = new El(parseAttrs(u.inputAttrs(1000, 'abs')));
e2.value = '500';
const e3 = new El(parseAttrs(u.inputAttrs(null, 'rate')));
const e4 = new El(parseAttrs(u.inputAttrs(1 / 3, 'abs')));
const root = { querySelectorAll: () => [e1, e2, e3, e4] };
u.set('f');
u.convertInputs(root);
ok(e1.value === '3.6' && e1.getAttribute('data-tunit') === 'f' && u.readInput(e1) === 2, 'convertInputs: untouched 2 C delta shows 3.6 F, reads 2 C');
ok(e2.value === '932' && near(u.readInput(e2), 500), 'convertInputs: edited 500 C shows 932 F, reads 500 C');
ok(e3.value === '' && e3.getAttribute('data-tunit') === 'f', 'convertInputs: empty box stays empty, unit tag updated');
u.set('c');
u.convertInputs(root);
ok(u.readInput(e4) === 1 / 3 && e4.value === '0.333333', 'C->F->C on an untouched box keeps raw C exactly');
ok(near(u.readInput(e2), 500), 'edited box survives F->C');
u.set('f');
ok(u.fmtRange(-50, 50, 'delta') === '-90 to 90' + NB + '°F', 'fmtRange in F for a delta (got "' + u.fmtRange(-50, 50, 'delta') + '")');
u.set('c');
ok(u.fmtRange(-50, 50, 'delta') === '-50 to 50' + NB + '°C', 'fmtRange in C');

// The page-wide listener is registered right after the module.
ok(/addEventListener\('kcunitchange', function \(\) \{ window\.kcUnit\.convertInputs\(\); \}\)/.test(APP),
  'app.js converts bound inputs on every kcunitchange');

console.log(failed ? failed + ' FAILED' : 'all passed');
process.exit(failed ? 1 : 0);

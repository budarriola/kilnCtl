/* test_number_comma.js -- WIZDRIVE L1: the comma helper at the end of app.js (kcNumberComma + the beforeinput hook).
 * Runs the real code from app.js in a node vm; also checks every page that has a number field loads app.js. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const path = require('path');
const { resolveDriversDir, resolveDriverFile, listDriverFiles } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const src = fs.readFileSync(resolveDriverFile(dir, 'app.js'), 'utf8');
let fails = 0;
function ok(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }

const start = src.indexOf('window.kcNumberComma = (function () {');
ok(start > 0, 'app.js carries kcNumberComma');
const L = { beforeinput: [], input: [], change: [], focusin: [] };
const ALL = [];
let cur = null;
function mkEl(type) {
  const at = {};
  const e = { tagName: 'INPUT', type: type || 'number', value: '', className: '', nextElementSibling: null, style: {}, valid: '',
    getAttribute(k) { return k in at ? at[k] : null; }, setAttribute(k, v) { at[k] = String(v); }, removeAttribute(k) { delete at[k]; },
    setCustomValidity(m) { this.valid = m; }, remove() { if (this.prev) this.prev.nextElementSibling = null; }, textContent: '',
    insertAdjacentElement(w, n) { n.prev = this; this.nextElementSibling = n; }, dispatchEvent(ev) { (L[ev.type] || []).forEach((f) => f({ type: ev.type, target: e })); } };
  ALL.push(e);
  return e;
}
const sandbox = {
  window: {}, Event: function (t) { this.type = t; },
  document: { addEventListener(t, fn) { (L[t] = L[t] || []).push(fn); }, createElement() { return mkEl('span'); },
    querySelectorAll() { return ALL.filter((x) => x.type === 'number' && x.getAttribute('aria-invalid') === 'true'); }, querySelector() { return null; },
    execCommand(c, a, v) { cur.value += v; cur.dispatchEvent({ type: 'input' }); return true; } },
};
sandbox.window.getSelection = () => '';
sandbox.window.document = sandbox.document;
vm.createContext(sandbox);
vm.runInContext(src.slice(start), sandbox);
const fix = sandbox.window.kcNumberComma.fix;

const T = [
  [',', false, '.'], ['1,5', false, '1.5'], ['0,125', false, '0.125'], ['-2,5', false, '-2.5'],
  [',', true, null],                 // second separator typed into "1.5"
  ['1,234.5', false, '1234.5'], ['1.234,5', false, '1234.5'], ['1,234,567.5', false, '1234567.5'],
  ['1,234,5', false, null], ['1,234', false, null], ['1,2,3.4', false, null], ['12,34.5', false, null], ['1.5,5', false, null],
  ['1,234.5.6', false, null], ['5', false, '5'], ['1.5', false, '1.5'],
];
T.forEach(([i, hp, want]) => { const g = fix(i, hp); ok(g === want, 'fix(' + JSON.stringify(i) + ',' + hp + ') = ' + JSON.stringify(g) + ', want ' + JSON.stringify(want)); });

// one typed key or one paste into a fake number field, in the order a browser does it
function key(el, data, paste) {
  cur = el; let prevented = false;
  const ev = { target: el, data, inputType: paste ? 'insertFromPaste' : 'insertText', preventDefault() { prevented = true; } };
  L.beforeinput.forEach((f) => f(ev));
  if (!prevented) { el.value += data; el.dispatchEvent({ type: 'input' }); }
  return prevented;
}
function enter(el) { L.focusin.forEach((f) => f({ target: el })); }
function typeText(el, s) { for (const c of s) key(el, c, false); }
function leave(el) { el.dispatchEvent({ type: 'change' }); }
const noteOf = (el) => (el.nextElementSibling ? el.nextElementSibling.textContent : '');

let el = mkEl();
typeText(el, '1,5'); leave(el);          ok(el.value === '1.5' && !noteOf(el), 'typed 1,5 is 1.5');
el = mkEl(); typeText(el, '1.5'); ok(key(el, ',', false) && el.value === '1.5', 'second separator refused, value stays 1.5');
el = mkEl(); typeText(el, '1,234.5'); leave(el);
ok(el.value === '' && /Write the number/.test(noteOf(el)) , 'typed 1,234.5 is emptied, with a note (' + el.value + ' ' + noteOf(el) + ')');
for (const [txt, w1, w2] of [['10,800', 10800, '10.8'], ['2,300', 2300, '2.3'], ['100,000', 100000, '100'], ['1,234', 1234, '1.234'], ['999,999', 999999, '999.999']]) {
  el = mkEl(); typeText(el, txt);
  ok(noteOf(el) === ' That number can be read two ways. Write ' + w1 + ' or ' + w2 + '.', 'typed ' + txt + ' says "Write ' + w1 + ' or ' + w2 + '." (' + noteOf(el) + ')');
  leave(el); ok(el.value === '', 'typed ' + txt + ' is emptied on leaving, value ' + JSON.stringify(el.value));
}
// a decimal comma or a typed point is never marked
for (const [txt, want] of [['0,125', '0.125'], ['1,5', '1.5'], ['1,25', '1.25'], ['10,8000', '10.8000'], ['1234,567', '1234.567'], ['10.800', '10.800'], ['1.234', '1.234'], ['0,500', '0.500']]) {
  el = mkEl(); typeText(el, txt); leave(el);
  ok(el.value === want && !noteOf(el), 'typed ' + txt + ' stays ' + want + ' (' + el.value + ' ' + noteOf(el) + ')');
}
// pastes: ambiguous (comma or point, with units, spaces, symbols) is refused and explained; the field stays empty
for (const [txt, w] of [['10,800', 'Write 10800 or 10.8.'], ['10.800', 'Write 10800 or 10.8.'], ['10,800 W', 'Write 10800 or 10.8.'], ['2,300 \u00b0F', 'Write 2300 or 2.3.'],
    [' 1,234', 'Write 1234 or 1.234.'], ['$1,234', 'Write 1234 or 1.234.'], ['2,300\n', 'Write 2300 or 2.3.'], ['2.300 F', 'Write 2300 or 2.3.']]) {
  el = mkEl(); const pr = key(el, txt, true);
  ok(pr && el.value === '' && noteOf(el) === ' That number can be read two ways. ' + w, 'paste ' + JSON.stringify(txt) + ' refused with "' + w + '" (' + el.value + ' ' + noteOf(el) + ')');
}
for (const [txt, want] of [['1,234.5', '1234.5'], ['1.234,5', '1234.5'], ['3,5', '3.5'], ['0,125', '0.125'], ['12,5 kW', '12.5']]) {
  el = mkEl(); key(el, txt, true); ok(el.value === want, 'paste ' + JSON.stringify(txt) + ' reads ' + want + ' (' + el.value + ')');
}
el = mkEl(); key(el, '1,234,5', true); ok(el.value === '' && noteOf(el) !== '', 'paste 1,234,5 refused with a note');
el = mkEl(); ok(!key(el, '7', false) && el.value === '7', 'digits untouched');
el = mkEl('text'); ok(!key(el, ',', false), 'text fields untouched');
el = mkEl(); el.tagName = 'TEXTAREA'; ok(!key(el, ',', false), 'textarea untouched');
el = mkEl(); typeText(el, '10,800'); typeText(el, '1'); leave(el);
ok(el.value === '10.8001' && !noteOf(el), 'typing on past 10,800 to 10,8001 is a decimal comma, no note (' + el.value + ' ' + noteOf(el) + ')');
el = mkEl(); typeText(el, '10,800'); ok(el.valid !== '', 'the ambiguous field is marked invalid while it shows 10.800');


// WIZ2-R2 M1: on leaving, the field returns to the value it had when it was entered; the message stays ("Not changed.")
ALL.length = 0;
el = mkEl(); el.value = '7'; enter(el); el.value = ''; typeText(el, '10,800'); leave(el);
ok(el.value === '7' && noteOf(el) === ' Not changed. Write 10800 or 10.8.', 'typed 10,800 over 7 returns to 7 with "Not changed. Write 10800 or 10.8." (' + el.value + ' ' + noteOf(el) + ')');
ok(sandbox.window.kcNumberComma.pending() === null, 'a restored field is not pending');
ALL.length = 0;
el = mkEl(); enter(el); typeText(el, '10,800'); leave(el);
ok(el.value === '' && /read two ways/.test(noteOf(el)) && sandbox.window.kcNumberComma.pending() === el, 'with no earlier value the field stays empty and is pending');
ok(/^Not saved: the number in "/.test(sandbox.window.kcNumberComma.pendingText()), 'pendingText() names the field in a plain sentence (' + sandbox.window.kcNumberComma.pendingText() + ')');
el.value = '5'; el.dispatchEvent({ type: 'input' });
ok(sandbox.window.kcNumberComma.pending() === null && sandbox.window.kcNumberComma.pendingText() === '', 'typing a number ends the pending state');
// L1: a second separator typed after 1.234 is refused and the number is not kept
el = mkEl(); enter(el); typeText(el, '1,234,567'); leave(el);
ok(el.value === '', 'L1: typed 1,234,567 is not kept (' + el.value + ')');
el = mkEl(); enter(el); typeText(el, '1.234,5'); leave(el);
ok(el.value === '', 'L1: typed 1.234,5 is not kept (' + el.value + ')');
// L10: the user types the right number after a comma one
el = mkEl(); enter(el); typeText(el, '1,5'); el.value = ''; typeText(el, '2.125'); leave(el);
ok(el.value === '2.125', 'L10: 1,5 replaced by a typed 2.125 stays (' + el.value + ')');
el = mkEl(); enter(el); typeText(el, '1,234.5'); el.value = ''; typeText(el, '1234.5'); leave(el);
ok(el.value === '1234.5', 'L10: 1,234.5 replaced by a typed 1234.5 stays (' + el.value + ')');
// L8: only a real ambiguity says "read two ways"
el = mkEl(); enter(el); typeText(el, '1,234,5'); leave(el);
ok(!/read two ways/.test(noteOf(el)) && noteOf(el) !== '', 'L8: a second separator does not claim "read two ways" (' + noteOf(el) + ')');
// every save that leaves a number out or reads empty as 0 refuses a pending field (WIZ2-R2 M1)
[['profiles_page.html', /function stepNumberProblem\(\)[\s\S]{0,200}kcNumberComma\.pendingText\(\)/],
 ['safety_config_page.html', /kcNumberComma\.pendingText\(\)[\s\S]{0,120}return;/],
 ['safety_commissioning_page.html', /pendNum = [^\n]*pendingText\(\)[^\n]*\n\s*if \(pendNum\) \{ msg\.textContent = 'Rejected: ' \+ pendNum; return; \}/],
 ['safety_commissioning_page.html', /function gValidateScreen1\(\) \{[\s\S]{0,300}pendingText\(\)[\s\S]{0,160}return false;/],
 ['zones_page.html', /kcNumberComma\.pendingText\(\)[\s\S]{0,120}return;/]].forEach(([name, re]) => {
  const f = pages0().filter((q) => q.name === name)[0];
  ok(f && re.test(fs.readFileSync(f.fullPath, 'utf8')), name + ' refuses a save while a number was not understood');
});
function pages0() { return listDriverFiles(dir, (name) => name.endsWith('.html')); }

// every page with a number field must load app.js
const pages = listDriverFiles(dir, (name) => name.endsWith('.html'));
let n = 0;
pages.forEach((f) => {
  const h = fs.readFileSync(f.fullPath, 'utf8');
  if (!/type\s*=\s*["']?number|type\s*=\s*['"]number['"]|\.type\s*=\s*['"]number['"]/.test(h)) return;
  n++;
  ok(/<script[^>]+src=["']\/?app\.js/.test(h), f.name + ' has a number field but does not load app.js');
});
ok(n >= 9, 'found the pages with number fields (' + n + ')');
if (fails) { console.log(fails + ' FAILED'); process.exit(1); }
console.log('test_number_comma: all passed (' + n + ' pages checked)');

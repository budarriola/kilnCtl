/* Node-only test for profiles_page.html (WIZ2-R2 M1): a blank step number or on/off rule time/threshold is refused with a sentence
 * naming it, never sent as 0; a number that was not understood (kcNumberComma pending) is refused first.
 * Run: node firmware/KilnFW/App/test/test_profile_blank_numbers.js   (exit 0 all-pass, 1 otherwise) */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'profiles_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
const a = SRC.indexOf('function stepNumberProblem() {'), b = SRC.indexOf('// True when any on/off rule row');
if (a < 0 || b < a) throw new Error('markers not found');
let pending = '';
let segRows = [], ooRows = [];
const field = (v) => ({ value: v });
const ctx = { window: { kcNumberComma: { pendingText: () => pending } }, String,
  document: { querySelectorAll: (sel) => (sel === '#segments .seg' ? segRows : ooRows) },
  ooIsValidTarget: () => true, ooAuxTempProblem: () => '' };
vm.createContext(ctx);
vm.runInContext(SRC.slice(a, b), ctx);
const seg = (o) => ({ querySelector: (s) => ({ '.s-target': o.t, '.s-ramp': o.r, '.s-dwell': o.d, '.io-dwell': o.io }[s] || null) });
const rule = (o) => ({ querySelector: (s) => ({ '.oo-zone': field('0'), '.oo-tempcmp': field(o.cmp), '.oo-tempval': field(o.temp), '.oo-start': field(o.start), '.oo-stop': field(o.stop) }[s]) });
const step = () => vm.runInContext('stepNumberProblem()', ctx);
const oo = () => vm.runInContext('ooRuleProblem()', ctx);
segRows = [seg({ t: field('1000'), r: field('100'), d: field('10') })]; pending = '';
assert(step() === '', 'filled step numbers pass');
segRows = [seg({ t: field('1000'), r: field(''), d: field('10') })];
assert(/Step 1: "Ramp" is empty/.test(step()), 'a blank ramp is refused naming step and field (' + step() + ')');
segRows = [seg({ t: field('1000'), r: field('100'), d: field(' ') })];
assert(/"Dwell min" is empty/.test(step()), 'a blank dwell is refused');
segRows = [{ querySelector: (s) => (s === '.io-dwell' ? field('') : null) }];
assert(/"Hold minutes" is empty/.test(step()), 'a blank hold time of a relay step is refused');
pending = 'Not saved: the number in "Target" was not understood. Write the number with one decimal point, for example 1234.5.';
segRows = [seg({ t: field(''), r: field('1'), d: field('1') })];
assert(step() === pending, 'a number that was not understood is refused first, with its own sentence');
pending = '';
ooRows = [rule({ cmp: '1', temp: '1000', start: '1200', stop: '3600' })];
assert(oo() === '', 'a complete rule passes');
ooRows = [rule({ cmp: '1', temp: '', start: '1200', stop: '3600' })];
assert(/rule 1: the temperature is empty/.test(oo()), 'a blank temperature threshold is refused (' + oo() + ')');
ooRows = [rule({ cmp: '0', temp: '', start: '1200', stop: '3600' })];
assert(oo() === '', 'no temperature condition: the blank threshold is fine');
ooRows = [rule({ cmp: '1', temp: '1000', start: '', stop: '3600' })];
assert(/start time is empty/.test(oo()), 'a blank start time is refused (' + oo() + ')');
ooRows = [rule({ cmp: '1', temp: '1000', start: '1200', stop: '' })];
assert(/stop time is empty/.test(oo()), 'a blank stop time is refused (' + oo() + ')');
assert(/var ooBad = stepNumberProblem\(\) \|\| ooRuleProblem\(\);/.test(SRC), 'the save handler calls both');
console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);

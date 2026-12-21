/* Executes app.js's real window.kcUnit and window.kcKiln IIFEs and pins the kiln-size question (setup wizard step 2, zones page):
 * lengths follow the selected temperature unit (F: inches and cubic feet, C: centimeters and liters), the page computes the volume
 * (round / many-sided and rectangular), the range is refused in plain words, an untouched section is omitted from the POST
 * (the board keeps the stored value), "I do not know" posts 0, and both pages wire the same section.
 * Run: node firmware/KilnFW/App/test/test_kiln_size.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const dir = resolveDriversDir(__dirname);
const APP = fs.readFileSync(resolveDriverFile(dir, 'app.js'), 'utf8');
const WIZ = fs.readFileSync(resolveDriverFile(dir, 'setup_wizard_page.html'), 'utf8');
const ZON = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
function near(a, b, t) { return Math.abs(a - b) <= (t || 1e-6); }

function slice(startMark) {
  const s = APP.indexOf(startMark);
  const e = APP.indexOf('\n  })();', s);
  return APP.slice(s, e + '\n  })();'.length);
}
const sb = {
  Event: function (t) { this.type = t; },
  fetch: () => Promise.resolve({}),
  console: { warn() {}, log() {} },
  document: { getElementById: () => null },
};
sb.window = sb;
sb.dispatchEvent = () => {};
vm.createContext(sb);
vm.runInContext(slice('window.kcUnit = (function () {'), sb);
vm.runInContext(slice('window.kcKiln = (function () {'), sb);
const K = sb.kcKiln;
ok(typeof K.toLiters === 'function', 'sanity: kcKiln is defined in app.js');

// Celsius (default): centimeters and liters.
ok(sb.kcUnit.get() === 'c' && K.lengthLabel() === 'cm' && K.volumeLabel() === 'liters', 'C unit: centimeters and liters');
ok(near(K.toLiters('rect', 100, 50, 40), 200), 'C rectangular 100 x 50 x 40 cm = 200 liters');
ok(near(K.toLiters('round', 58.42, 0, 73.66), Math.PI / 4 * 58.42 * 58.42 * 73.66 / 1000), 'C round 58.42 wide x 73.66 high = pi/4 w^2 h');
ok(near(K.volumeToLiters(150), 150), 'C typed volume is liters');

// Fahrenheit: inches and cubic feet. The owner's kiln: 23 in round x 29 in high = about 197 liters (7.0 cubic feet).
vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'F' })", sb);
ok(sb.kcUnit.get() === 'f' && K.lengthLabel() === 'in' && K.volumeLabel() === 'cubic feet', 'F unit: inches and cubic feet');
const owner = K.toLiters('round', 23, 0, 29);
ok(near(owner, 197.0, 0.6), '23 in round x 29 in = about 197 liters (got ' + owner + ')');
ok(near(K.toLiters('rect', 12, 12, 12), 28.316846592, 1e-6), '12 x 12 x 12 in = 1 cubic foot = 28.3 liters');
ok(near(K.volumeToLiters(1), 28.316846592), 'F typed volume 1 cubic foot = 28.3 liters');
ok(near(K.litersToVolume(28.316846592), 1), 'liters back to cubic feet');
ok(K.describe(owner) === 'about 7.0 cubic feet (197 liters)', 'F description: "' + K.describe(owner) + '"');
vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'C' })", sb);
ok(K.describe(owner) === 'about 197 liters (7.0 cubic feet)', 'C description: "' + K.describe(owner) + '"');
ok(K.describe(0) === 'not entered', 'zero is "not entered"');

// Unit conversion both ways: the same kiln typed in either unit gives the same liters.
vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'F' })", sb);
const inF = K.toLiters('rect', 20, 20, 20);
vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'C' })", sb);
const inC = K.toLiters('rect', 50.8, 50.8, 50.8);
ok(near(inF, inC, 1e-6), '20 in cube equals 50.8 cm cube');

// Range and bad input.
ok(K.check(0) === '', '0 (not entered) is accepted');
ok(K.check(1) === '' && K.check(5000) === '' && K.check(197) === '', '1, 197 and 5000 liters are accepted');
ok(K.check(0.9) !== '' && K.check(5000.1) !== '' && K.check(NaN) !== '' && K.check(-3) !== '', 'under 1, over 5000, NaN and negative are refused');
ok(/between 1 and 5000 liters/.test(K.check(9999)), 'the refusal says the range in plain words');
ok(isNaN(K.toLiters('round', 0, 0, 30)) && isNaN(K.toLiters('rect', 30, 0, 30)) && isNaN(K.toLiters('round', 30, 0, -1)), 'a zero or negative dimension (or a missing depth) gives no volume');
ok(K.postValue(197.04) === '197.0' && K.postValue(0.96) === '1.0' && K.postValue(12.25) === '12.3', 'POST value has one decimal (tenths of a liter)');
ok(!/(refus|error|invalid|denied)/i.test(K.describe(owner)), 'the description is never worded as a refusal');

// The reader (what the Save button posts): untouched = omitted, typed = posted, "I do not know" = 0, bad = a plain message.
const none = K.read({ shape: 'round', w: '', d: '', h: '', useVolume: false, vol: '', cleared: false });
ok(none.error.length === 0 && none.extra.length === 0, 'an untouched section posts nothing (omit preserves the stored value)');
const cleared = K.read({ shape: 'round', w: '', d: '', h: '', useVolume: false, vol: '', cleared: true });
ok(cleared.extra.length === 1 && cleared.extra[0] === 'kiln_volume_l=0' && cleared.cleared, '"I do not know" posts kiln_volume_l=0');
const typed = K.read({ shape: 'rect', w: '100', d: '50', h: '40', useVolume: false, vol: '', cleared: false });
ok(typed.extra[0] === 'kiln_volume_l=200.0' && typed.error.length === 0, 'rectangular 100 x 50 x 40 cm posts kiln_volume_l=200.0');
const vol = K.read({ shape: 'round', w: '', d: '', h: '', useVolume: true, vol: '150', cleared: false });
ok(vol.extra[0] === 'kiln_volume_l=150.0', 'a typed volume posts liters');
const volNone = K.read({ shape: 'round', w: '', d: '', h: '', useVolume: true, vol: '', cleared: false });
ok(volNone.error.length === 0 && volNone.extra.length === 0, 'the volume box ticked but left empty posts nothing (it must never clear the stored size)');
const half = K.read({ shape: 'round', w: '40', d: '', h: '', useVolume: false, vol: '', cleared: false });
ok(half.error.length === 1 && half.extra.length === 0, 'a width without a height is refused with a message, nothing posted');
const huge = K.read({ shape: 'rect', w: '500', d: '500', h: '500', useVolume: false, vol: '', cleared: false });
ok(huge.error.length === 1 && /between 1 and 5000 liters/.test(huge.error[0]) && huge.extra.length === 0, 'a 125000 liter kiln is refused in plain words');
const tiny = K.read({ shape: 'rect', w: '5', d: '5', h: '5', useVolume: false, vol: '', cleared: false });
ok(tiny.error.length === 1, 'a 0.125 liter kiln is refused');

// Both pages use the same shared section and post the same field; nothing is rendered unescaped (numbers only).
ok(/window\.kcKiln\.sectionHtml\(/.test(WIZ) && /window\.kcKiln\.read\(/.test(WIZ) && /submitZonesConfig\(dataCopy, mergedZones, ks\.extra\)/.test(WIZ), 'wizard step 2 renders, reads and posts the section');
ok(/window\.kcKiln\.sectionHtml\(/.test(ZON) && /kilnRead\.extra/.test(ZON) && /kilnSizeBox/.test(ZON), 'the zones page shows and edits the same section');
ok(!/innerHTML\s*=\s*[^;]*data\.kiln_volume_l\s*[^;]*;/.test(WIZ.replace(/typeof data\.kiln_volume_l === 'number' \? data\.kiln_volume_l : 0/g, '')), 'the stored value only reaches the page through the number-checked section call');
ok(/kiln_volume_l=/.test(APP) && !/innerHTML[^;]*\.value\b/.test(APP.slice(APP.indexOf('window.kcKiln'), APP.indexOf('window.addEventListener(\'kcunitchange\''))), 'the section never writes an input value into innerHTML');

// A unit flip converts what is typed (inches <-> cm, cubic feet <-> liters), so the volume does not jump 16x / 28x.
{
  const els = {};
  ['ksW', 'ksD', 'ksH', 'ksVol', 'ksVolChk', 'ksOut', 'ksPower', 'ksClear', 'ksDWrap'].forEach((id) => { els[id] = { value: '', checked: false, style: {}, disabled: false, textContent: '', addEventListener() {} }; });
  const listeners = {};
  const sb2 = Object.assign({}, sb);
  sb2.window = sb2;
  sb2.addEventListener = (t, f) => { (listeners[t] = listeners[t] || []).push(f); };
  sb2.document = {
    getElementById: (id) => els[id] || null,
    querySelector: () => null,
    querySelectorAll: () => [],
    getElementsByClassName: () => [],
  };
  vm.createContext(sb2);
  vm.runInContext(slice('window.kcUnit = (function () {'), sb2);
  vm.runInContext(slice('window.kcKiln = (function () {'), sb2);
  sb2.kcKiln.wireUp([]);
  els.ksW.value = '58.42'; els.ksH.value = '73.66'; els.ksD.value = '30'; els.ksVol.value = '150';
  vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'F' })", sb2);
  (listeners.kcunitchange || []).forEach((f) => f());
  ok(near(Number(els.ksW.value), 23, 0.01) && near(Number(els.ksH.value), 29, 0.01) && near(Number(els.ksD.value), 30 / 2.54, 0.01), 'C to F: typed width/height/depth become inches');
  ok(near(Number(els.ksVol.value), 150 / 28.316846592, 0.001), 'C to F: typed volume becomes cubic feet');
  (listeners.kcunitchange || []).forEach((f) => f());
  ok(near(Number(els.ksW.value), 23, 0.01), 'a repeated unit event with the same unit converts nothing again');
  vm.runInContext("kcUnit.updateFromStatus({ temp_unit: 'C' })", sb2);
  (listeners.kcunitchange || []).forEach((f) => f());
  ok(near(Number(els.ksW.value), 58.42, 0.01) && near(Number(els.ksVol.value), 150, 0.01), 'F back to C restores the typed numbers');
}

if (failed) { console.log(failed + ' FAILED'); process.exit(1); }
console.log('ALL PASSED');

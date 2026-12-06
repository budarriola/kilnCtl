/* Executes zones_page.html's REAL unit code (kg-units block + the real field markup lines) with
 * kcUnit set to Fahrenheit and pins the owner decision of 2026-12-05: every typed/shown temperature
 * uses the selected unit while the POSTed value stays in C. A delta (calibration offset, hysteresis)
 * must NOT get +32, an absolute (max/min temp) must, a rate scales by 9/5 only, an untouched box
 * posts the stored C exactly, and labels show F.
 * Run: node firmware/KilnFW/App/test/test_zones_units.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { makeKcUnit, kgUnitsSrc } = require('./_kcunit_real.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8').replace(/\r/g, '');
const LINES = SRC.split('\n');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

const kc = makeKcUnit('f');
const ctx = { window: { kcUnit: kc }, z: {}, hystC: 2, onOffHystDefault: 2 };
vm.createContext(ctx);
vm.runInContext(kgUnitsSrc(SRC), ctx);

/* the real markup: `n` source lines starting at the line containing `needle` */
function markup(needle, n, z) {
  const i = LINES.findIndex((l) => l.indexOf(needle) !== -1);
  if (i < 0) throw new Error('markup line not found: ' + needle);
  const body = LINES.slice(i, i + n).join('\n').trim();
  ctx.z = z;
  return vm.runInContext('(' + body.replace(/\+\s*$/, '') + ')', ctx);
}
/* a minimal element for the <input class="cls"> in html */
function inputEl(html, cls) {
  const m = new RegExp('<input[^>]*class="' + cls + '"[^>]*>').exec(html) || new RegExp('<input[^>]*' + cls + '[^>]*>').exec(html);
  if (!m) throw new Error('input ' + cls + ' not in markup');
  const attrs = {};
  m[0].replace(/([a-zA-Z-]+)="([^"]*)"/g, (s, k, v) => { attrs[k] = v.replace(/&quot;/g, '"').replace(/&amp;/g, '&'); return s; });
  return {
    value: attrs.value, attrs,
    getAttribute: (k) => (k in attrs ? attrs[k] : null),
    setAttribute: (k, v) => { attrs[k] = String(v); },
    removeAttribute: (k) => { delete attrs[k]; },
  };
}
const post = (el) => vm.runInContext('kgPostC', ctx)(el);

// calibration offset: a delta -- the owner's original complaint
const cal = markup("'<label>Calibration offset (", 1, { cal_offset_c: 2 });
ok(/Calibration offset \(<span class="kgu">°F<\/span>\)/.test(cal), 'cal label shows F, not C');
const calEl = inputEl(cal, 'cal');
ok(calEl.value === '3.6' && calEl.attrs['data-tkind'] === 'delta', 'cal 2 C shows 3.6 F (delta: x9/5, no +32)');
ok(post(calEl) === '2', 'untouched cal posts the stored 2 C exactly');
calEl.value = '5.4';
ok(post(calEl) === '3', 'typing 5.4 F into cal posts 3 C');
calEl.value = '-1.8';
ok(post(calEl) === '-1', 'typing -1.8 F into cal posts -1 C');

// absolute temps
const lim = markup("'<div><label>Max temp ' + kgU()", 4, { max_temp_c: 1000, min_temp_c: -20 });
ok(/Max temp <span class="kgu">°F<\/span>/.test(lim) && !/&deg;C/.test(lim), 'max/min temp labels show F');
const mx = inputEl(lim, 'maxtemp'), mn = inputEl(lim, 'mintemp');
ok(mx.value === '1832' && mx.attrs['data-tkind'] === 'abs', 'max temp 1000 C shows 1832 F (+32 applied)');
ok(mn.value === '-4', 'min temp -20 C shows -4 F');
ok(post(mx) === '1000' && post(mn) === '-20', 'untouched max/min post the stored C');
mx.value = '212';
ok(post(mx) === '100', 'typing 212 F into max temp posts 100 C');

// rate
const ramp = markup("'<label>Max ramp rate (' + kgU()", 2, { max_ramp_c_per_hr: 100 });
const rampEl = inputEl(ramp, 'ramp');
ok(rampEl.value === '180' && rampEl.attrs['data-tkind'] === 'rate' && /<span class="kgu">°F<\/span>\/hr/.test(ramp),
  'ramp 100 C/hr shows 180 F/hr (rate: x9/5, no +32)');
rampEl.value = '90';
ok(post(rampEl) === '50', 'typing 90 F/hr posts 50 C/hr');

// hysteresis: delta with converted min/max/step attributes
const hys = markup("'<label>Temperature hysteresis (' + kgU()", 2, {});
const hEl = inputEl(hys, 'hystc');
ok(hEl.value === '3.6' && hEl.attrs.min === '0.9' && hEl.attrs.max === '45' && hEl.attrs.step === 'any',
  'hysteresis 2 C shows 3.6 F and its 0.5-25 C range becomes 0.9-45 F (not 32.9-77)');
ok(/0\.9-45/.test(hys), 'hysteresis range text is converted');

// refresh on a unit change (labels, ranges)
const kguSpan = { textContent: '°C' }, kgvSpan = { textContent: '', getAttribute: (k) => ({ 'data-c': '5', 'data-dec': '0', 'data-kind': 'delta' }[k]) };
const root = { querySelectorAll: (q) => (q === '.kgu' ? [kguSpan] : q === '.kgv' ? [kgvSpan] : q === 'input[data-tkind]' ? [hEl] : []) };
hEl.attrs.min = '999';
vm.runInContext('kgApply', ctx)(root);
ok(kguSpan.textContent === '\u00b0F' && /^9\s\u00b0F$/.test(kgvSpan.textContent) && hEl.attrs.min === '0.9',
  'kgApply refreshes unit text, delta text (5 C = 9 F) and input ranges');

// aux validation message + peak recommendation input
const AUXV = LINES.slice(LINES.findIndex((l) => l.startsWith('var AUX_HYST_MIN')), LINES.findIndex((l) => l.startsWith('var AUX_HYST_MIN')) + 1).join('\n');
vm.runInContext(AUXV + '\nvar AUX_COUNT = 4, AUX_SECS_MIN = 1, AUX_SECS_MAX = 3600;', ctx);
const i0 = LINES.findIndex((l) => l.startsWith('function auxValidate'));
const i1 = LINES.findIndex((l, k) => k > i0 && l === '}');
vm.runInContext(LINES.slice(i0, i1 + 1).join('\n'), ctx);
const msg = ctx.auxValidate({ relay: 1, enabled: 1, tc_zone: 0, hyst_c: 99, min_on_s: 30, min_off_s: 30 }, 1);
ok(/hysteresis must be 0\.9 to 45\s\u00b0F/.test(msg), 'aux hysteresis refusal names the F range (got "' + msg + '")');

const peakHtml = /<input[^>]*id="tuningRecPeak"[^>]*>/.exec(SRC)[0];
ok(/data-tkind="abs"/.test(peakHtml) && !/&deg;C\)/.test(SRC.slice(SRC.indexOf('Intended peak temp'), SRC.indexOf('Intended peak temp') + 80).replace('<span class="kgu">&deg;C</span>', '')),
  'peak-temp input is an abs bound input with a unit span label');

console.log(failed ? failed + ' FAILED' : 'all passed');
process.exit(failed ? 1 : 0);

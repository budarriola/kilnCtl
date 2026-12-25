/* Low-hold overshoot hint in the profile editor: a heating segment that ends at
 * 120 C or lower with a hold, entered faster than 60 C/h (or ramp 0 = as fast as
 * possible), shows a neutral note after any ceiling message. Never blocks saving.
 * Real checkRamp/lowHoldHint run in a vm against the real kcUnit.
 * Run: node firmware/KilnFW/App/test/test_profiles_lowhold_hint.js */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, makeEl } = require('./_page_vm.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const dir = resolveDriversDir(__dirname);
const rd = (f) => fs.readFileSync(resolveDriverFile(dir, f), 'utf8').replace(/\r\n/g, '\n');
let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
process.on('unhandledRejection', (e) => { console.log('FAIL: unhandled ' + (e && e.stack || e)); process.exit(1); });
const esc = (s) => String(s);
const jsonResp = (b) => ({ ok: true, status: 200, json: () => Promise.resolve(b), text: () => Promise.resolve(JSON.stringify(b)) });
const detailsEl = makeEl('details', {});
const anySel = new Proxy({}, { get: (t, k) => (k === 'details' ? detailsEl : null), getOwnPropertyDescriptor: () => ({ value: null, enumerable: true, configurable: true, writable: true }) });
function inputFrom(html, cls) {
  const m = new RegExp('<input[^>]*class="' + cls + '"[^>]*>').exec(html);
  const attrs = {};
  m[0].replace(/([\w-]+)="([^"]*)"/g, (_, k, v) => { attrs[k] = v; });
  return { value: attrs.value, getAttribute: (k) => (k in attrs ? attrs[k] : null), classList: { add() {}, remove() {} }, title: '' };
}

async function load(unit, ceiling) {
  const kcUnit = loadKcUnit(unit);
  const { sandbox: p, els } = runPageScript(rd('profiles_page.html'), {
    selectors: anySel,
    extra: { setInterval: () => 0, kcEscapeHtml: esc, escapeHtml: esc, kcUnit, kcDurMin: require('./_kcdur_loader.js').loadKcDur({}).kcDurMin,
      kcConfirm: () => Promise.resolve(true), kcIsAuthCancelled: () => false, fetch: () => Promise.resolve(jsonResp({})) },
  });
  await flush(5);
  p.currentCeiling = () => ceiling || 0;
  return { p, els };
}
/* One segment: previous target prevC (or null), target/rate in C (shown in the page unit), hold minutes. */
function run(ctx, prevC, tgtC, rateC, hold, typed) {
  const { p, els } = ctx;
  const html = p.rampFieldsHtml({ target_c: tgtC, ramp_c_per_hr: rateC, dwell_min: hold });
  const tgt = inputFrom(html, 's-target'), ramp = inputFrom(html, 's-ramp'), dw = inputFrom(html, 's-dwell');
  if (typed !== undefined) ramp.value = String(typed);
  const note = { className: '', textContent: '', hidden: true };
  const seg = { querySelector: (q) => (q === '.s-target' ? tgt : q === '.s-dwell' ? dw : q === '.s-lowhint' ? (note.created ? note : null) : null),
    appendChild: (n) => { note.created = true; } };
  p.document.createElement = () => note;
  tgt.closest = ramp.closest = () => seg;
  const tg = [];
  if (prevC !== null) tg.push(inputFrom(p.rampFieldsHtml({ target_c: prevC, ramp_c_per_hr: 0, dwell_min: 0 }), 's-target'));
  tg.push(tgt);
  els.segments.querySelectorAll = () => tg;
  p.checkRamp(ramp);
  return { title: ramp.title, note: note.hidden ? '' : note.textContent };
}
const HINT_C = 'May overshoot this hold. 60 °C/h or slower keeps damp ware below boiling.';
const HINT_F = 'May overshoot this hold. 108 °F/h or slower keeps damp ware below boiling.';

(async () => {
  const C = await load('C', 0), F = await load('F', 0);
  for (const [t, r] of [[90, 61], [90, 150], [120, 61], [120, 150], [90, 0]]) {
    const o = run(C, 20, t, r, 60);
    ok(o.note === HINT_C && o.title === HINT_C, 'C: ' + r + ' C/h into ' + t + ' C with hold shows the hint');
  }
  ok(run(C, 20, 90, 60, 60).note === '', 'C: exactly 60 C/h does not trigger');
  ok(run(C, 20, 90, 30, 60).note === '', 'C: 30 C/h does not trigger');
  ok(run(C, 20, 121, 150, 60).note === '', 'C: target 121 C does not trigger');
  ok(run(C, 20, 90, 150, 0).note === '', 'C: zero hold does not trigger');
  ok(run(C, 200, 90, 150, 60).note === '', 'C: cooling segment does not trigger');
  ok(run(C, null, 90, 150, 60).note === HINT_C, 'C: first segment (no previous) counts as heating');
  ok(run(F, 20, 90, 150, 60).note === HINT_F, 'F: text reads 108 F/h');
  ok(run(F, 20, 90, 60, 60, 108).note === '', 'F: typing 108 F/h (= 60 C/h) does not trigger');
  ok(run(F, 20, 90, 60, 60, 109).note === HINT_F, 'F: typing 109 F/h triggers');
  const cc = await load('C', 100);
  const both = run(cc, 20, 90, 150, 60);
  ok(both.title === 'Over the 100 °C/hr ramp ceiling for the selected zone(s). ' + HINT_C, 'ceiling message first, hint follows (got ' + both.title + ')');
  console.log(failed ? failed + ' FAILED' : 'all passed');
  process.exit(failed ? 1 : 0);
})();

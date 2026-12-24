/* Selected C/F unit on the profile pages (owner decision 2026-12-05): typed
 * temperatures (segment Target/Ramp, on/off rule threshold, live-edit
 * Target/Ramp) are shown in the selected unit and POST back in C; labels and
 * the main page's limit/lag texts follow the unit. Real page functions run
 * in a vm against the real kcUnit from app.js.
 * Run: node firmware/KilnFW/App/test/test_profiles_units.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, makeEl } = require('./_page_vm.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const dir = resolveDriversDir(__dirname);
const rd = (f) => fs.readFileSync(resolveDriverFile(dir, f), 'utf8').replace(/\r\n/g, '\n');
let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
process.on('unhandledRejection', (e) => { console.log('FAIL: unhandled ' + (e && e.stack || e)); process.exit(1); });

/* A fake <input> built from the page's own rendered HTML for class `cls`. */
function inputFrom(html, cls) {
  const m = new RegExp('<input[^>]*class="' + cls + '"[^>]*>').exec(html);
  if (!m) throw new Error('no input .' + cls + ' in html');
  const attrs = {};
  m[0].replace(/([\w-]+)="([^"]*)"/g, (_, k, v) => { attrs[k] = v; });
  return { value: attrs.value, getAttribute: (k) => (k in attrs ? attrs[k] : null), attrs, html: m[0] };
}
const esc = (s) => String(s);
const jsonResp = (b) => ({ ok: true, status: 200, json: () => Promise.resolve(b), text: () => Promise.resolve(JSON.stringify(b)) });
const detailsEl = makeEl('details', {});
const anySel = new Proxy({}, { get: (t, k) => (k === 'details' ? detailsEl : null), getOwnPropertyDescriptor: () => ({ value: null, enumerable: true, configurable: true, writable: true }) });

(async () => {
  const kcUnit = loadKcUnit('F');
  const { sandbox: p, els } = runPageScript(rd('profiles_page.html'), {
    selectors: anySel,
    extra: { setInterval: () => 0, kcEscapeHtml: esc, escapeHtml: esc, kcUnit, kcDurMin: require('./_kcdur_loader.js').loadKcDur({}).kcDurMin, kcConfirm: () => Promise.resolve(true),
      kcIsAuthCancelled: () => false, fetch: () => Promise.resolve(jsonResp({})) },
  });
  await flush(5);
  els.segments.children = [];

  /* --- segment fields: Target abs (+32), Ramp rate (x9/5, no +32) --- */
  const html = p.rampFieldsHtml({ target_c: 1000, ramp_c_per_hr: 100, dwell_min: 5 });
  const tgt = inputFrom(html, 's-target'), ramp = inputFrom(html, 's-ramp');
  ok(tgt.value === '1832', 'target 1000 C shows 1832 F (got ' + tgt.value + ')');
  ok(ramp.value === '180', 'ramp 100 C/hr shows 180 F/hr, no +32 (got ' + ramp.value + ')');
  ok(/Target <span[^>]*>\u00b0F<\/span>/.test(html) && /Ramp <span[^>]*>\u00b0F\/hr<\/span>/.test(html), 'labels show F and F/hr, not C');
  ok(html.indexOf('&deg;C') < 0, 'no hard-coded C left in the segment labels');
  ok(p.cFieldVal(tgt, 'abs') === 1000 && p.cFieldVal(ramp, 'rate') === 100, 'untouched boxes read back the stored C exactly');
  tgt.value = '1832.5'; ramp.value = '90';
  ok(Math.abs(p.cFieldVal(tgt, 'abs') - 1000.278) < 1e-3, 'edited target 1832.5 F posts 1000.278 C (got ' + p.cFieldVal(tgt, 'abs') + ')');
  ok(p.cFieldVal(ramp, 'rate') === 50, 'edited ramp 90 F/hr posts 50 C/hr, no -32 (got ' + p.cFieldVal(ramp, 'rate') + ')');
  tgt.value = '';
  ok(p.cFieldVal(tgt, 'abs') === '', 'an empty box posts empty, not 0 or NaN');

  /* --- on/off rule threshold: abs --- */
  const rh = p.ooRuleFieldsHtml({ zone: 1, temp_source: 1, temp_cmp: 1, temp_c: 600, time_start_s: 0, time_stop_s: 0 });
  const th = inputFrom(rh, 'oo-tempval');
  ok(th.value === '1112', 'threshold 600 C shows 1112 F (got ' + th.value + ')');
  ok(/Threshold <span[^>]*>\u00b0F<\/span>/.test(rh), 'threshold label shows F');
  ok(p.cFieldVal(th, 'abs') === 600, 'untouched threshold posts 600 C');

  /* --- ceiling text and step table header/values --- */
  ok(p.rateTxt(900) === '1620 \u00b0F/hr', 'ceiling 900 C/hr reads 1620 F/hr (got ' + p.rateTxt(900) + ')');
  const tbl = p.segmentTableHtml([{ target_c: 1000, ramp_c_per_hr: 100, dwell_min: 5 }]);
  ok(tbl.indexOf('Ramp \u00b0F/hr') >= 0 && tbl.indexOf('<td>180</td>') >= 0 && tbl.indexOf('<td>1832</td>') >= 0,
    'step table: ramp 180 and target 1832 under F headers');

  const tbl2 = p.segmentTableHtml([{ target_c: 1000, ramp_c_per_hr: 100, dwell_min: 0 }, { target_c: 1000, ramp_c_per_hr: 100, dwell_min: 90 }, { target_c: 1000, ramp_c_per_hr: 100, dwell_min: 45 }]);
  ok(/<th>Hold<\/th>/.test(tbl2) && !/Hold min/.test(tbl2) && tbl2.indexOf('<td>0 min</td>') >= 0 && tbl2.indexOf('<td>1 h 30 min</td>') >= 0 && tbl2.indexOf('<td>45 min</td>') >= 0,
    'step table: the Hold column reads 0 min, 45 min, 1 h 30 min (never bare minutes from an hour)');

  /* --- row data for the preview chart is C (readInput), not the displayed F --- */
  const row = { querySelector: (q) => ({ '.seg-kind': { value: '0' }, '.s-target': inputFrom(html, 's-target'),
    '.s-ramp': inputFrom(html, 's-ramp'), '.s-dwell': { value: '5' } })[q] || null };
  const d = p.segRowToData(row);
  ok(d.target_c === 1000 && d.ramp_c_per_hr === 100, 'segRowToData feeds C into the preview (got ' + d.target_c + '/' + d.ramp_c_per_hr + ')');

  /* --- live profile page --- */
  const L = rd('live_profile_page.html');
  function extract(src, start) {
    const i = src.indexOf(start); let j = src.indexOf('\n}\n', i);
    return src.slice(i, j + 3);
  }
  const lctx = { window: { kcEscapeHtml: esc, kcUnit }, document: {} };
  vm.createContext(lctx);
  vm.runInContext(extract(L, 'function segFieldsHtml(') + extract(L, 'function cInputVal('), lctx);
  const lh = lctx.segFieldsHtml({ target_c: 1000, ramp_c_per_hr: 100, dwell_min: 5 }, true);
  const lt = inputFrom(lh, 's-target'), lr = inputFrom(lh, 's-ramp');
  ok(lt.value === '1832' && lr.value === '180', 'live page: target 1832 F, ramp 180 F/hr');
  ok(/Ramp <span[^>]*>\u00b0F\/hr<\/span>/.test(lh), 'live page: ramp label F/hr');
  ok(lctx.cInputVal(lt, 'abs') === 1000 && lctx.cInputVal(lr, 'rate') === 100, 'live page: untouched boxes post stored C');
  lr.value = '36';
  ok(lctx.cInputVal(lr, 'rate') === 20, 'live page: edited 36 F/hr posts 20 C/hr');

  /* collectSegmentParams posts C: untouched target, edited ramp (F/hr -> C/hr) */
  const lrow = { dataset: { kind: '0' }, querySelector: (q) => ({ '.s-target': lt, '.s-ramp': lr, '.s-dwell': { value: '5' } })[q] || null };
  vm.runInContext(extract(L, 'function collectSegmentParams('), lctx);
  lctx.document = { getElementById: () => ({ querySelectorAll: () => [lrow] }) };
  const lp = lctx.collectSegmentParams([]);
  ok(lp.indexOf('seg0_target=1000') >= 0 && lp.indexOf('seg0_ramp=20') >= 0, 'live page posts C: ' + lp.join('&'));

  /* --- main page: lag banner rate text + limit warning --- */
  const M = rd('main_page.html');
  const mctx = { window: { kcEscapeHtml: esc, kcUnit }, LIMIT_LEVEL_LABEL: { exceeds: 'EXCEEDS', near_limit: 'near' },
    zoneName: (z) => 'Zone ' + z, fmtDuration: (s) => s + 's', Math };
  vm.createContext(mctx);
  vm.runInContext(extract(M, 'function formatRichLagDetail(z) {') + extract(M, 'function limitBodyHtml(summary) {'), mctx);
  const lag = mctx.formatRichLagDetail({ zone: 0, heldS: 10, commandedRate: 100, achievedRate: 50 });
  ok(lag.indexOf('180 \u00b0F/hr commanded vs 90 \u00b0F/hr achieved') >= 0, 'lag banner: rates 180/90 F/hr (got ' + lag + ')');
  const lim = mctx.limitBodyHtml({ level: 'exceeds', items: [
    { kind: 'temp', n: 1, zone: 0, target: 100, limit: 80, margin: -20, level: 'exceeds' },
    { kind: 'temp', n: 2, zone: 0, target: 70, limit: 80, margin: 10, level: 'near_limit' }] });
  ok(lim.indexOf('target 212.0 \u00b0F vs limit 176.0 \u00b0F') >= 0, 'limit panel: absolute 100/80 C -> 212/176 F');
  ok(lim.indexOf('(18.0 \u00b0F headroom)') >= 0, 'limit panel: 10 C headroom is 18 F (delta, no +32)');

  console.log(failed ? failed + ' FAILED' : 'all passed');
  process.exit(failed ? 1 : 0);
})();

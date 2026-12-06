/* Selected C/F unit on the safety pages (owner decision 2026-12-05): safety_config_page.html
 * timing deltas, safety_commissioning_page.html (Advanced boxes, guided abs-max box, offset
 * banner) and diagnostics_page.html's trip-history table. Loads each page's REAL inline script
 * with the real app.js kcUnit set to F. Safety limits still post in C; an untouched box posts
 * its stored C bit-for-bit; a delta gets no +32.
 * Run: node firmware/KilnFW/App/test/test_safety_units.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, makeEl, lastInlineScript } = require('./_page_vm.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const DIR = resolveDriversDir(__dirname);
const read = (n) => fs.readFileSync(resolveDriverFile(DIR, n), 'utf8');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
function near(a, b) { return Math.abs(a - b) < 1e-9; }
const unesc = (s) => String(s).replace(/&quot;/g, '"').replace(/&amp;/g, '&').replace(/&lt;/g, '<').replace(/&gt;/g, '>');

/* Every <input ...> in an HTML string as a stub element carrying its attributes. */
function parseInputs(html) {
  const out = [];
  const re = /<input\b([^>]*)>/g;
  let m;
  while ((m = re.exec(html)) !== null) {
    const el = makeEl('in');
    const are = /([\w-]+)="([^"]*)"/g;
    let a;
    while ((a = are.exec(m[1])) !== null) {
      el.setAttribute(a[1], unesc(a[2]));
      if (a[1] === 'value') el.value = unesc(a[2]);
      if (a[1] === 'class') el.className = a[2];
      if (a[1] === 'data-id') el.dataset.id = a[2];
      if (a[1] === 'data-type') el.dataset.type = a[2];
    }
    el.classList = { contains: (c) => String(el.className || '').split(/\s+/).indexOf(c) !== -1, add() {}, remove() {}, toggle() {} };
    out.push(el);
  }
  return out;
}
function jsonResp(obj) {
  return { ok: true, status: 200, json: () => Promise.resolve(obj), text: () => Promise.resolve(JSON.stringify(obj)) };
}

(async () => {
  /* ---------------- safety_config_page.html ---------------- */
  {
    const html = read('safety_config_page.html');
    const kc = loadKcUnit('f');
    const posts = [];
    const profile = { index: 0, name: 'Fast', guard_progress_duty_min: 0.1, guard_progress_window_s: 60,
      guard_drift_hysteresis_c: 10, guard_frozen_eps_c: 0.5, guard_cross_zone_period_s: 90,
      bangbang_hysteresis_c: 1, cooling_limited_margin_c: 0, cooling_limited_hold_s: 20, ramp_lock_band_c: 25 };
    const cfg = { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: 1, name: 'z' }], timing_profiles: [profile], generation: 3 };
    const groups = { '#profiles .zone': [], '#zones .zone': [] };
    const r = runPageScript(html, {
      elements: ['profiles', 'zones', 'pcLink', 'save', 'msg', 'themeBtn'],
      groups,
      extra: {
        kcUnit: kc, kcEscapeHtml: (s) => String(s),
        fetch(url, init) {
          if (init && init.method === 'POST') { posts.push(init.body); return Promise.resolve(jsonResp({ ok: true })); }
          return Promise.resolve(jsonResp(cfg));
        },
      },
    });
    const created = [];
    r.sandbox.document.createElement = () => {
      const e = makeEl('div');
      e.appendChild = () => {};
      created.push(e);
      return e;
    };
    r.els.profiles.appendChild = (d) => { groups['#profiles .zone'].push(d); };
    await flush();
    const div = groups['#profiles .zone'][0];
    ok(!!div, 'config: profile card rendered');
    const ins = parseInputs(div.innerHTML);
    const byCls = {};
    ins.forEach((e) => { byCls[e.className] = e; });
    ok(div.innerHTML.indexOf('(&deg;') === -1 && /Guard 4: how far off setpoint counts as drifting \(°F\)/.test(div.innerHTML),
      'config: delta label shows F, not C');
    ok(!/°C/.test(div.innerHTML), 'config: no C left in the profile card');
    ok(byCls.drifthyst === undefined && byCls.dhyst && near(Number(byCls.dhyst.value), 18), 'config: 10 C hysteresis shows as 18 F (delta, no +32)');
    ok(near(Number(byCls.rlock.value), 45), 'config: 25 C ramp-lock band shows as 45 F');
    ok(near(Number(byCls.pduty.value), 0.1), 'config: duty fraction left alone');
    ok(/firmware default \(3\.6 °F\)/.test(div.innerHTML), 'config: default hint restated in F delta (2 C = 3.6 F)');
    // wire the card's inputs so querySelector finds them, then save untouched
    div.querySelector = (q) => (q === '.tpname' ? { value: 'Fast' } : byCls[q.slice(1)]);
    r.els.save.fire('click');
    await flush();
    ok(posts.length === 1, 'config: save POSTs');
    const body = posts[0] || '';
    ok(/tp0_drifthyst=10(&|$)/.test(body), 'config: untouched hysteresis posts the stored 10 C exactly');
    ok(/tp0_ramplock=25(&|$)/.test(body), 'config: untouched ramp-lock band posts 25 C');
    ok(/tp0_frozeneps=0\.5(&|$)/.test(body), 'config: untouched 0.5 C stuck-sensor band posts 0.5 exactly');
    // edit: type 3.6 F delta -> 2 C
    groups['#profiles .zone'].length = 0; groups['#profiles .zone'].push(div);
    byCls.bbhyst.value = '3.6';
    r.els.save.fire('click');
    await flush();
    const body2 = posts[1] || '';
    ok(/tp0_bbhyst=2(\.0+)?(&|$)/.test(body2) || /tp0_bbhyst=1\.99999/.test(body2), 'config: typed 3.6 F delta posts 2 C (got ' + (body2.match(/tp0_bbhyst=[^&]*/) || [''])[0] + ')');
    ok(/tp0_progressduty=0\.1(&|$)/.test(body2), 'config: non-temperature duty posts as before');
  }

  /* ---------------- safety_commissioning_page.html ---------------- */
  {
    const html = read('safety_commissioning_page.html');
    const kc = loadKcUnit('f');
    const posts = [];
    const params = [
      { id: 261, name: 'tc_type', value: '3', set: true },
      { id: 260, name: 'abs_max_temp_c', value: '1300', set: true },
      { id: 266, name: 'tc_offset_c', value: '2', set: true },
      { id: 516, name: 'max_rate_c_per_min', value: '10', set: true },
    ];
    const fields = [];
    const document = {
      _byId: {},
      getElementById(id) { return this._byId[id] || (this._byId[id] = makeEl(id)); },
      createElement() { const e = makeEl('d'); e.classList = { add() {}, remove() {}, toggle() {}, contains() { return false; } }; return e; },
      querySelector() { return null; },
      querySelectorAll(sel) { return sel === '#fields input[data-id], #fields select[data-id]' ? fields : []; },
      addEventListener() {},
      body: makeEl('body'), documentElement: makeEl('html'),
    };
    const sb = {
      document, console, Promise, setTimeout, clearTimeout,
      setInterval: (f, m) => { const t = setInterval(f, m); if (t.unref) t.unref(); return t; }, clearInterval,
      matchMedia: () => ({ matches: false }), localStorage: { getItem: () => null, setItem() {} },
      addEventListener() {},
      fetch(url, init) {
        if (init && init.method === 'POST' && url === '/api/safety/commissioning') { posts.push(init.body); return Promise.resolve(jsonResp({ ok: true })); }
        if (url === '/api/safety/commissioning') return Promise.resolve(jsonResp({ params }));
        if (url === '/api/profile_exec' || url === '/api/autotune') return Promise.resolve(jsonResp({ state: 'idle' }));
        return Promise.resolve(jsonResp({}));
      },
    };
    sb.window = sb; sb.globalThis = sb;
    sb.kcEscapeHtml = (s) => String(s);
    sb.kcConfirm = () => Promise.resolve(true);
    sb.confirm = () => { throw new Error('native confirm'); };
    sb.kcUnit = kc;
    vm.createContext(sb);
    new vm.Script(read('commissioning_shared.js')).runInContext(sb);
    const code = html.replace(/<!--[\s\S]*?-->/g, (m) => m.replace(/[^\n]/g, ' '));
    const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/gi;
    let mm, best = '';
    while ((mm = re.exec(code))) if (mm[1].length > best.length) best = mm[1];
    new vm.Script(best).runInContext(sb);
    await flush();
    const byId = {}; params.forEach((p) => { byId[p.id] = p; });
    // render real field markup
    const mk = (id) => {
      const h = sb.fieldInputHtml(sb.FIELD_BY_ID[id], byId);
      const el = parseInputs(h)[0];
      fields.push(el);
      return { el, h };
    };
    const abs = mk(260), off = mk(266), rate = mk(516);
    ok(near(Number(abs.el.value), 2372), 'commissioning: abs_max 1300 C shows as 2372 F (+32)');
    ok(near(Number(off.el.value), 3.6), 'commissioning: tc_offset 2 C shows as 3.6 F (no +32)');
    ok(near(Number(rate.el.value), 18), 'commissioning: 10 C/min shows as 18 F/min (rate, no +32)');
    const grpHtml = sb.fieldBlock(sb.FIELD_BY_ID[266], byId).innerHTML;
    ok(/\(°F\)/.test(grpHtml) && !/°C/.test(grpHtml), 'commissioning: offset label shows F, note has no C');
    ok(/above 90 °F/.test(grpHtml), 'commissioning: "above 50 C" in the offset note restated as 90 F');
    ok(/\(°F\/min\)/.test(sb.fieldBlock(sb.FIELD_BY_ID[516], byId).innerHTML), 'commissioning: rate label is F/min');
    ok(/~2372 °F/.test(sb.fieldBlock(sb.FIELD_BY_ID[260], byId).innerHTML), 'commissioning: "~1300" note restated as 2372 F');
    // save untouched: posts stored C bit-for-bit
    sb.document.getElementById('saveBtn').fire('click');
    await flush(60);
    const b1 = posts[0] || '';
    ok(/id=260&value=1300(&|$)/.test(b1), 'commissioning: untouched abs_max posts stored 1300 C (got ' + b1 + ')');
    ok(/id=266&value=2(&|$)/.test(b1), 'commissioning: untouched offset posts stored 2 C');
    ok(/id=516&value=10(&|$)/.test(b1), 'commissioning: untouched rate posts stored 10 C/min');
    // edit offset to 1.8 F delta -> 1 C; abs to 2192 F -> 1200 C
    off.el.value = '1.8'; abs.el.value = '2192';
    posts.length = 0;
    sb.document.getElementById('saveBtn').fire('click');
    await flush(60);
    const b2 = posts[0] || '';
    ok(/id=266&value=1(&|$)/.test(b2), 'commissioning: typed 1.8 F offset posts 1 C (got ' + b2 + ')');
    ok(/id=260&value=1200(&|$)/.test(b2), 'commissioning: typed 2192 F abs max posts 1200 C');
    // typed above the type-K limit (1372 C = 2501.6 F) is refused with the limit in F
    abs.el.value = '2600';
    sb.document.querySelector = (q) => (q === 'select[data-id="261"]' ? { value: '3' } : (q === '[data-id="260"]' ? abs.el : null));
    const problem = sb.checkTcMaxContradiction();
    ok(/2600 °F/.test(problem || '') && /2501\.6 °F/.test(problem || ''), 'commissioning: limit message quotes F (got ' + problem + ')');
    abs.el.value = '2501.6';
    ok(sb.checkTcMaxContradiction() === null, 'commissioning: exactly the limit typed in F is not refused (float noise)');
    // offset banner shows a delta
    sb.document.getElementById('tcOffsetBanner').hidden = true;
    sb.renderTcOffsetBanner({ unset_reporting_reliable: true, params: [{ id: 266, set: true, value: '2' }] });
    const ban = sb.document.getElementById('tcOffsetBanner').textContent;
    ok(/currently 3\.6 °F/.test(ban), 'commissioning: banner shows 2 C offset as 3.6 F (got ' + ban + ')');
    // guided abs-max box
    const gabs = parseInputs('<input type="number" step="any" id="gAbsMax" data-tkind="abs" data-tunit="c">')[0];
    sb.document._byId.gAbsMax = gabs;
    sb.latest = { params };
    sb.gPrefilled = false;
    sb.gPrefill({ params });
    ok(near(Number(gabs.value), 2372), 'guided: abs max 1300 C prefilled as 2372 F');
    const ans = sb.gBuildAnswers().filter((p) => p.id === sb.G_IDS.ABS_MAX)[0];
    ok(ans && ans.value === '1300', 'guided: untouched box answers the stored 1300 C');
    gabs.value = '2192';
    const ans2 = sb.gBuildAnswers().filter((p) => p.id === sb.G_IDS.ABS_MAX)[0];
    ok(ans2 && ans2.value === '1200', 'guided: typed 2192 F answers 1200 C');
    ok(/°F/.test(gabs.getAttribute('placeholder') || ''), 'guided: placeholder names F');
  }

  /* ---------------- diagnostics_page.html trip history ---------------- */
  {
    const html = read('diagnostics_page.html');
    ok(!/<th>Safety TC \(C\)<\/th>/.test(html), 'diagnostics: trip-history header no longer hard-codes C');
    ok(/kcUnit\.fmt\(t\.safety_tc_c, 1, 'abs'\)/.test(html), 'diagnostics: trip-history safety TC goes through kcUnit.fmt abs');
    ok(/lastTripCr/.test(html) && /renderTripHistory\(lastTripCr\)/.test(html), 'diagnostics: trip history re-renders on kcunitchange');
  }

  if (failed) { console.log(failed + ' FAILED'); process.exit(1); }
  console.log('all passed');
})().catch((e) => { console.log('FAIL: threw ' + (e && e.stack || e)); process.exit(1); });

/* D7 unsaved-edit guard (docs/audits/WEB_JS_COVERAGE_GAPS_2026-10-10.md): runs the
 * real inline script of each editable-form page in a node vm (fake DOM, _page_vm.js)
 * and checks the beforeunload guard: no edit -> no prompt; a real user edit event
 * arms it; a successful save (or re-render from board data) clears it.
 * Run: node firmware/KilnFW/App/test/test_unsaved_guard_pages.js */
'use strict';
const fs = require('fs');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { runPageScript, flush, fakeResponse, makeEl } = require('./_page_vm.js');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

function scriptContaining(html, marker) {
  const re = /<script>([\s\S]*?)<\/script>/g;
  let m;
  while ((m = re.exec(html)) !== null) if (m[1].includes(marker)) return '<script>' + m[1] + '</script>';
  throw new Error('no inline script contains ' + marker);
}

function jsonResp(obj, status) {
  const s = status || 200;
  return { ok: s < 300, status: s, json: () => Promise.resolve(obj), text: () => Promise.resolve(JSON.stringify(obj)) };
}

/* zones_page Save now needs one zone with one thermocouple (owner 2026-11-28): a stub zone block
 * whose every field reads '0' (so .thermosel = TC0) and a selectors Proxy serving it. */
function oneZoneOpts() {
  const mk = (value) => {
    const e = makeEl('stub');
    e.value = value;
    e.dataset = { index: '0', timingProfile: '0', modelK: '0', modelTau: '0', modelDead: '0', bit: '0' };
    e.querySelector = (q) => mk(/src/.test(q) ? '255' : '0');
    e.querySelectorAll = () => [];
    return e;
  };
  const zdiv = mk('0');
  const selectors = new Proxy({}, {
    has: () => true,
    get: (t, q) => (q === 'hasOwnProperty' ? undefined : zdiv),
    getOwnPropertyDescriptor: () => ({ value: zdiv, enumerable: true, configurable: true }),
  });
  return { zdiv, opts: { selectors } };
}
function giveOneZone(r, zdiv) { r.els.zones.querySelectorAll = (q) => (q === '.zone' ? [zdiv] : []); }

/* routes: {urlPrefix: (init) => response-object}; unmatched fetches never settle. */
function boot(file, marker, routes, extraOpts) {
  const html = scriptContaining(
    fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), file), 'utf8'), marker);
  const listeners = {};
  const errors = [];
  const extra = Object.assign({
    addEventListener(ev, fn) { (listeners[ev] = listeners[ev] || []).push(fn); },
    fetch(url, init) {
      for (const k of Object.keys(routes)) {
        if (url.indexOf(k) === 0) return Promise.resolve(routes[k](init || {}, url));
      }
      return new Promise(() => {});
    },
    kcFetchWithSafetyAck(url, init) { return extra.fetch(url, init); },
    setInterval() { return 0; }, clearInterval() {},
    kcIsAuthCancelled: () => false,
    kcConfirm: () => Promise.resolve(true),
    kcEscapeHtml: (s) => String(s),
    kcUnit: require('./_kcunit_loader.js').loadKcUnit(),
    matchMedia: () => ({ matches: false }),
    window: undefined,
    kcUnit: require('./_kcunit_real.js').makeKcUnit('c'),
  }, extraOpts && extraOpts.extra);
  delete extra.window;
  const r = runPageScript(html, Object.assign({}, extraOpts, { extra }));
  r.sandbox.window = r.sandbox;
  r.prompts = () => {
    let prevented = false;
    const e = { preventDefault() { prevented = true; }, returnValue: undefined };
    let ret;
    (listeners.beforeunload || []).forEach((f) => { ret = f(e); });
    return prevented;
  };
  r.hasGuard = () => (listeners.beforeunload || []).length === 1;
  return r;
}

(async () => {
  /* ---- safety_config ---- */
  {
    const zonesJson = { thermo_count: 1, relay_count: 1, zones: [{ thermo_mask: 1, name: 'a' }], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 };
    const r = boot('safety_config_page.html', "getElementById('save')", {
      '/api/zones': (init) => (init.method === 'POST' ? jsonResp({ ok: true }) : jsonResp(zonesJson)),
    });
    await flush();
    ok(r.hasGuard(), 'safety_config: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'safety_config: no edit -> no prompt');
    r.els.pcLink.fire('input');
    ok(r.prompts(), 'safety_config: edit arms the guard');
    r.els.save.fire('click');
    await flush();
    ok(!r.prompts(), 'safety_config: successful save clears the guard');
  }

  /* ---- settings_display ---- */
  {
    const r = boot('settings_display_page.html', 'kcDpBrightness', {
      '/api/settings/display_power': (init) => jsonResp(init.method === 'POST' ? { ok: true } :
        { brightness_percent: 50, timeout_setting: 0, keep_on_while_firing: false, display_on_error: false }),
    });
    await flush();
    ok(r.hasGuard(), 'settings_display: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'settings_display: no edit (and board load) -> no prompt');
    r.els.kcDpTimeout.fire('change');
    ok(r.prompts(), 'settings_display: edit arms the guard');
    r.els.kcDpSave.fire('click');
    await flush();
    ok(!r.prompts(), 'settings_display: successful save clears the guard');
  }

  /* ---- kiln_configs ---- */
  {
    const r = boot('kiln_configs_page.html', 'kcSaveNewName', {
      '/api/kiln_configs/save': () => jsonResp({ ok: true }),
      '/api/kiln_configs': () => jsonResp({ active_id: null, configs: [], max_count: 8 }),
    });
    await flush();
    ok(r.hasGuard(), 'kiln_configs: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'kiln_configs: no edit -> no prompt');
    r.els.kcSaveNewName.value = 'My setup';
    r.els.kcSaveNewName.fire('input');
    ok(r.prompts(), 'kiln_configs: typing a name arms the guard');
    r.els.kcSaveNewBtn.fire('click');
    await flush();
    ok(!r.prompts(), 'kiln_configs: successful save (box emptied) clears the guard');
  }

  /* ---- zones ---- */
  {
    const oz = oneZoneOpts();
    const r = boot('zones_page.html', 'zonesFormDirty', {
      '/api/zones': (init) => jsonResp(init.method === 'POST' ? { ok: true } :
        { thermo_count: 0, relay_count: 0, max_simultaneous_relays: 0, zones: [], timing_profiles: [] }),
    }, oz.opts);
    await flush();
    giveOneZone(r, oz.zdiv);
    ok(r.hasGuard(), 'zones: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'zones: no edit -> no prompt');
    r.els.thermoCount.fire('change');
    ok(r.prompts(), 'zones: edit arms the guard');
    r.els.saveBtn.fire('click');
    await flush();
    ok(!r.prompts(), 'zones: successful save clears the guard');
  }

  /* ---- profiles ---- */
  {
    const r = boot('profiles_page.html', 'function resetEditor', {
      '/api/profile': (init) => jsonResp({ ok: true, id: 3 }),
    }, { groups: { '.pzone-cb': [{ checked: true, value: '0' }] }, selectors: { details: makeEl('details') } });
    await flush();
    const v = (x) => ({ value: x, checked: false, getAttribute: () => null });
    const rowEl = makeEl('row', { '.seg-kind': v('0'), '.s-target': v('100'), '.s-ramp': v('50'), '.s-dwell': v('10') });
    r.els.segments.querySelectorAll = (sel) => (sel === '.seg' ? [rowEl] : []);
    ok(r.hasGuard(), 'profiles: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'profiles: no edit -> no prompt');
    r.els.pname.fire('input');
    ok(r.prompts(), 'profiles: edit arms the guard');
    r.els.saveBtn.fire('click');
    await flush();
    ok(!r.prompts(), 'profiles: successful save clears the guard');
  }

  /* ---- setup_wizard ---- */
  {
    const r = boot('setup_wizard_page.html', 'function postStepState(', {
      '/api/setup/progress': () => jsonResp({ ok: true }),
    });
    await flush();
    ok(r.hasGuard(), 'setup_wizard: exactly one beforeunload guard registered');
    ok(!r.prompts(), 'setup_wizard: no edit -> no prompt');
    r.els.stepBody1.fire('input');
    ok(r.prompts(), 'setup_wizard: edit arms the guard');
    await r.sandbox.postStepState(1, 'done');
    ok(!r.prompts(), 'setup_wizard: successful step save clears the guard');
    r.els.stepBody1.fire('change');
    await r.sandbox.postStepState(1, 'done').catch(() => {});
  }

  /* A5: setup_wizard postStepState must not clear dirty for an edit typed while the save was in flight */
  {
    let release = null;
    const r = boot('setup_wizard_page.html', 'function postStepState(', {
      '/api/setup/progress': () => new Promise((res) => { release = () => res(jsonResp({ ok: true })); }),
    });
    await flush();
    r.els.stepBody1.fire('input');
    const p = r.sandbox.postStepState(1, 'done');
    r.els.stepBody1.fire('input'); // typed during flight
    release();
    await p;
    ok(r.prompts(), 'setup_wizard: edit typed during an in-flight step save keeps the guard armed');
  }

  /* A5: profiles download suppression is one-shot, a later real leave still prompts */
  {
    const r = boot('profiles_page.html', 'function resetEditor', {
      '/api/profile': () => jsonResp({ ok: true, id: 3 }),
    }, { groups: { '.pzone-cb': [{ checked: true, value: '0' }] }, selectors: { details: makeEl('details') } });
    await flush();
    r.els.pname.fire('input');
    r.sandbox.kcSuppressUnload = true;
    ok(!r.prompts(), 'profiles: the download navigation itself does not prompt');
    ok(r.prompts(), 'profiles: a real leave inside the 1500 ms window still prompts');
  }

  /* ---- M4-M7 / L2-L3: a FAILED save keeps the guard; an edit typed during an in-flight save keeps it too ---- */
  const zonesGet = { thermo_count: 0, relay_count: 0, max_simultaneous_relays: 0, zones: [], timing_profiles: [], relay_names: [], pc_link_abort_silence_ms: 0 };
  /* safety_config refuses a save with no zone (owner 2026-11-28), so its fixture carries one valid zone. */
  const safetyZonesGet = Object.assign({}, zonesGet, { thermo_count: 1, relay_count: 1, max_simultaneous_relays: 1, zones: [{ thermo_mask: 1, name: 'a' }] });
  const variants = [
    { name: 'safety_config', file: 'safety_config_page.html', marker: "getElementById('save')", edit: 'pcLink', ev: 'input', btn: 'save',
      route: '/api/zones', get: safetyZonesGet },
    { name: 'settings_display', file: 'settings_display_page.html', marker: 'kcDpBrightness', edit: 'kcDpTimeout', ev: 'change', btn: 'kcDpSave',
      route: '/api/settings/display_power', get: { brightness_percent: 50, timeout_setting: 0, keep_on_while_firing: false, display_on_error: false } },
    { name: 'zones', file: 'zones_page.html', marker: 'zonesFormDirty', edit: 'thermoCount', ev: 'change', btn: 'saveBtn',
      route: '/api/zones', get: zonesGet },
  ];
  for (const v of variants) {
    for (const mode of ['fail', 'inflight']) {
      let release = null;
      const routes = {};
      routes[v.route] = (init) => {
        if (init.method !== 'POST') return jsonResp(v.get);
        if (mode === 'fail') return { ok: false, status: 500, json: () => Promise.resolve({}), text: () => Promise.resolve('boom') };
        return new Promise((res) => { release = () => res(jsonResp({ ok: true })); });
      };
      const oz = oneZoneOpts();
      const r = boot(v.file, v.marker, routes, v.name === 'zones' ? oz.opts : undefined);
      await flush();
      if (v.name === 'zones') giveOneZone(r, oz.zdiv);
      r.els[v.edit].fire(v.ev);
      r.els[v.btn].fire('click');
      if (mode === 'inflight') {
        await flush();
        r.els[v.edit].fire(v.ev);
        release();
      }
      await flush();
      ok(r.prompts(), v.name + ': ' + (mode === 'fail' ? 'failed save keeps the guard armed' : 'edit typed during an in-flight save keeps the guard armed'));
    }
  }

  /* Double-save bug class: an edit typed during an in-flight save skips the re-render, but the
   * save bumped the zones generation. The page must adopt it, or the next Save posts a stale
   * expected_generation and the board refuses it 409 "changed elsewhere". */
  for (const v of variants.filter((x) => x.route === '/api/zones')) {
    let gen = 7;
    let release = null;
    const posted = [];
    const routes = {
      '/api/zones': (init) => {
        if (init.method !== 'POST') return jsonResp(Object.assign({}, v.get, { generation: gen }));
        const m = /(?:^|&)expected_generation=(\d+)/.exec(String(init.body || ''));
        posted.push(m ? Number(m[1]) : null);
        const stale = m && Number(m[1]) !== gen;
        if (!stale) gen++;
        const resp = stale ? jsonResp({ ok: false, error: 'zones_config_stale' }, 409) : jsonResp({ ok: true });
        if (posted.length === 1) return new Promise((res) => { release = () => res(resp); });
        return resp;
      },
    };
    const oz = oneZoneOpts();
    const r = boot(v.file, v.marker, routes, v.name === 'zones' ? oz.opts : undefined);
    await flush();
    if (v.name === 'zones') giveOneZone(r, oz.zdiv);
    r.els[v.edit].fire(v.ev);
    r.els[v.btn].fire('click');
    await flush();
    r.els[v.edit].fire(v.ev); // typed during flight
    release();
    await flush();
    r.els[v.btn].fire('click');
    await flush();
    ok(posted.length === 2 && posted[0] === 7 && posted[1] === 8,
      v.name + ': second save after an in-flight edit posts the bumped expected_generation (posted ' + JSON.stringify(posted) + ')');
  }

  /* profiles: failed save + in-flight edit + resetEditor */
  {
    for (const mode of ['fail', 'inflight']) {
      let release = null;
      const v = (x) => ({ value: x, checked: false, getAttribute: () => null });
      const r = boot('profiles_page.html', 'function resetEditor', {
        '/api/profile': () => (mode === 'fail'
          ? { ok: false, status: 500, json: () => Promise.resolve({}), text: () => Promise.resolve('boom') }
          : new Promise((res) => { release = () => res(jsonResp({ ok: true, id: 3 })); })),
      }, { groups: { '.pzone-cb': [{ checked: true, value: '0' }] }, selectors: { details: makeEl('details') } });
      await flush();
      const rowEl = makeEl('row', { '.seg-kind': v('0'), '.s-target': v('100'), '.s-ramp': v('50'), '.s-dwell': v('10') });
      r.els.segments.querySelectorAll = (sel) => (sel === '.seg' ? [rowEl] : []);
      r.els.pname.fire('input');
      r.els.saveBtn.fire('click');
      if (mode === 'inflight') { await flush(); r.els.pname.fire('input'); release(); }
      await flush();
      ok(r.prompts(), 'profiles: ' + (mode === 'fail' ? 'failed save keeps the guard armed' : 'edit typed during an in-flight save keeps the guard armed'));
    }
    const r = boot('profiles_page.html', 'function resetEditor', {
      '/api/profile': () => jsonResp({ ok: true, id: 3 }),
    }, { groups: { '.pzone-cb': [{ checked: true, value: '0' }] }, selectors: { details: makeEl('details') } });
    await flush();
    r.els.pname.fire('input');
    ok(r.prompts(), 'profiles: edit arms the guard before resetEditor');
    r.sandbox.resetEditor();
    ok(!r.prompts(), 'profiles: resetEditor clears the guard');
  }

  /* setup_wizard: a refused/failed progress save leaves the guard armed (M4) */
  {
    const r = boot('setup_wizard_page.html', 'function postStepState(', {
      '/api/setup/progress': () => ({ ok: false, status: 500, json: () => Promise.resolve({ error: 'x' }), text: () => Promise.resolve('x') }),
    });
    await flush();
    r.els.stepBody1.fire('input');
    await r.sandbox.postStepState(1, 'done');
    ok(r.prompts(), 'setup_wizard: failed progress save keeps the guard armed');
  }

  process.exit(failed ? 1 : 0);
})().catch((e) => { console.log('FAIL: exception ' + (e && e.stack || e)); process.exit(1); });

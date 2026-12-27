/* WEBAT: the dashboard while logged out. Owner decision 2026-12-24: "all dashboard info that could be useful while monitoring the kiln should be
 * shown even while logged out"; reading for monitoring is public, changing anything stays behind login. The page falls back to GET /api/dashboard_public
 * (OPEN) when /api/zones (admin) refuses, fills the zone names, relay chips, currents, kiln config name and a read-only aux card from it, and shows
 * one "You are logged out" line. A logged-in dashboard is unchanged. Also: no /api/profile_plan request for the autotune pseudo-profile (id 255).
 * Runs the real main_page.html functions in a vm. Run: node test_dashboard_public_view.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8').replace(/\r/g, '');
const ROUTES = fs.readFileSync(resolveDriverFile(DIR, 'route_tier_table.h'), 'utf8');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const lines = MAIN.split('\n');
function fn(name) {
  const a = lines.findIndex((l) => l.indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (lines[i] === '}') { b = i; break; }
  return lines.slice(a, b + 1).join('\n');
}
function line(prefix) {
  const a = lines.findIndex((l) => l.indexOf(prefix) === 0);
  if (a === -1) throw new Error('line not found: ' + prefix);
  return lines[a];
}
const SRC = [
  line('var zonesCache ='), line('var publicView ='), line("var auxDash ="),
  line("var AUX_BLOCKED_TEXT"), fn('auxBlockedReason'), fn('auxRelayIsOn'), fn('renderAuxCard'), fn('renderAuxReadOnly'), fn('hideAuxDash'),
  fn('loadPublicView'), fn('loadZones'), fn('renderLoggedOutLines'), fn('showKilnConfigName'), fn('kcHaveWellFormedResponse'), fn('loadKilnConfigIndicator'),
  fn('ctChannelZones'), fn('singleZoneCtTag'), fn('relayNumbersForChannel'), fn('zoneIndexForChannel'), fn('relayStatusHtml'), fn('zoneName'),
  line('var EXEC_AT_PROFILE_ID'), fn('noteExecPlanChange'),
  fn('fmtTick'), fn('drawChartAxis'), fn('fmtElapsed'), fn('dutyY'), fn('dutyAxisTicks'), fn('fmtDutyPct'), fn('drawDutyTicks'), fn('openPidPopupOrLogin'),
  fn('startButtonFlow'), fn('witnessPlanSentence'), fn('witnessEndShift'),
].join('\n');
const APPJS = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
const KCDUR = APPJS.match(/KCDUR_BEGIN([\s\S]*?)KCDUR_END/)[1];
function pageFn(file, name) {
  const L = fs.readFileSync(resolveDriverFile(DIR, file), 'utf8').replace(/\r/g, '').split('\n');
  const a = L.findIndex((l) => l.indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + file + ' ' + name);
  let b = -1; for (let i = a + 1; i < L.length; i++) if (L[i] === '}') { b = i; break; }
  return L.slice(a, b + 1).join('\n');
}

const PUBLIC = {
  thermo_count: 3,
  zones: [
    { zone: 0, name: 'Top', zone_type: 0, thermo_mask: 1, relay_mask: 1, ct_mask: 1 },
    { zone: 1, name: 'Mid', zone_type: 0, thermo_mask: 2, relay_mask: 2, ct_mask: 2 },
    { zone: 2, name: 'Bot <b>', zone_type: 0, thermo_mask: 4, relay_mask: 4, ct_mask: 4 },
  ],
  relay_names: ['Top elem', '', '', 'Vent fan'], aux_relays: [4], kiln_config_name: 'Big kiln', autotune_active: false,
};
const FULL = { generation: 5, thermo_count: 3, relay_names: ['A', 'B', 'C', 'D'], zones: [{ name: 'Full0', thermo_mask: 1, relay_mask: 1, ct_mask: 1, max_temp_c: 1300 }] };

function mk(opts) {
  const els = {};
  const el = (id) => (els[id] = els[id] || { id, hidden: true, textContent: '', innerHTML: '', style: { display: 'none' } });
  const calls = [];
  const planCalls = [];
  const sb = {
    window: { kcEscapeHtml: (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;'), kcSessionRole: opts.role },
    document: { getElementById: el },
    lastChannelsData: { relays: [{ relay: 4, on: true }, { relay: 1, on: true }] },
    isFiringActive: () => false, isAutotuneActive: () => false, lastExecStData: null, lastAutotuneStatus: null,
    setActivePlanFor: (id) => planCalls.push(['plan', id]),
    setPersistedLastProfileId: (id) => planCalls.push(['persist', id]),
    selectProfileInPicker: (id) => planCalls.push(['select', id]),
    lastExecPlanId: undefined,
    fetch: (url) => {
      calls.push(url);
      const a = opts.answers[url];
      if (a === undefined) return Promise.reject(new Error('no stub ' + url));
      if (a.reject) { const e = new Error('sign-in cancelled'); e.name = 'AuthCancelled'; return Promise.reject(e); }
      if (a.netfail) return Promise.reject(new Error('network error'));
      if (a.badjson) return Promise.resolve({ ok: true, status: 200, json: () => Promise.reject(new SyntaxError('bad json')) });
      return Promise.resolve({ ok: a.ok !== false, status: a.status || 200, json: () => Promise.resolve(a.body) });
    },
  };
  sb.window.kcUnit = { fmt: (c) => c + 'C' };
  sb.window.kcIsAuthCancelled = (e) => !!(e && e.name === 'AuthCancelled');
  new Function('window', KCDUR)(sb.window);
  sb.localStorage = { _m: {}, getItem(k) { return k in this._m ? this._m[k] : null; }, setItem(k, v) { this._m[k] = String(v); }, removeItem(k) { delete this._m[k]; } };
  sb.window.localStorage = sb.localStorage;
  vm.createContext(sb);
  vm.runInContext(SRC, sb);
  return { sb, el, els, calls, planCalls };
}
const flush = async () => { for (let i = 0; i < 20; i++) await new Promise((r) => setImmediate(r)); };

(async () => {
  // ---- logged out: /api/zones refused (a quiet auth cancel), the public body fills the page
  {
    const t = mk({ role: 'none', answers: { '/api/zones': { reject: true }, '/api/dashboard_public': { body: PUBLIC }, '/api/kiln_configs': { reject: true } } });
    await t.sb.loadZones(); await flush();
    assert(t.calls[0] === '/api/zones' && t.calls[1] === '/api/dashboard_public', 'WEBAT: the admin read is tried first, then the public body');
    assert(t.sb.zonesCache.zones.length === 3 && t.sb.zoneName(0) === 'Top' && t.sb.zoneName(1) === 'Mid', 'WEBAT: logged out the cards carry the zone names, not "Zone 0 / Zone 1"');
    assert(t.sb.zoneName(2) === 'Bot &lt;b&gt;', 'WEBAT: a zone name is escaped where it is drawn');
    assert(t.sb.relayStatusHtml(0, t.sb.lastChannelsData.relays).indexOf('R0: ON') >= 0 && t.sb.relayStatusHtml(1, t.sb.lastChannelsData.relays).indexOf('R1: n/a') >= 0,
      'WEBAT: logged out the relay chips exist (R0 from the status relays, R1 n/a when the status has no value), from the public mapping');
    const tag = t.sb.singleZoneCtTag({ ct_current_a: [1.95, 0, 0], ct_fitted: [true, true, true] }, t.sb.zonesCache.zones, 0);
    assert(tag.indexOf('CT0: 1.95 A') >= 0, 'WEBAT: logged out the current reading is drawn on the zone card (CT0: 1.95 A), from the public ct_mask');
    assert(t.sb.zonesCache.publicOnly === true && t.sb.zonesCache.relay_names[3] === 'Vent fan' && t.sb.zonesCache.thermo_count === 3, 'WEBAT: thermo_count and the relay names reach zonesCache');
    // kiln config name: the list read is refused, the public name is shown
    await t.sb.loadKilnConfigIndicator(); await flush();
    assert(t.el('kilnConfigIndicator').hidden === false && t.el('kilnConfigActiveName').textContent === 'Big kiln', 'WEBAT: logged out the active kiln config name is shown');
    // aux: read-only rows, no buttons
    t.sb.renderAuxCard();
    const aux = t.el('auxCard');
    assert(aux.style.display === '' && aux.innerHTML.indexOf('Vent fan') >= 0 && aux.innerHTML.indexOf(': ON') >= 0 && aux.innerHTML.indexOf('<button') < 0 && aux.innerHTML.indexOf('aux-toggle') < 0,
      'WEBAT: logged out the aux card shows the relay name and its state with no toggle button');
    // the logged-out line
    t.sb.renderLoggedOutLines();
    assert(t.el('loggedOutLine').hidden === false && t.el('publicAutotuneNote').hidden === true, 'WEBAT: the logged-out line is shown, the autotune note is not (no run)');
    assert(/You are logged out\. Log in to change settings or control the firing\./.test(MAIN) && /<a href="\/login">Log in<\/a>/.test(MAIN), 'WEBAT: the line carries the specified words and a login link');
    t.sb.publicView.autotune_active = true;
    t.sb.renderLoggedOutLines();
    assert(t.el('publicAutotuneNote').hidden === false, 'WEBAT: an autotune run is announced to a logged-out viewer');
  }
  // ---- logged in (admin): the page behaves as before
  {
    const t = mk({ role: 'admin', answers: { '/api/zones': { body: FULL }, '/api/dashboard_public': { body: PUBLIC } } });
    await t.sb.loadZones(); await flush();
    assert(t.calls.length === 1 && t.calls[0] === '/api/zones', 'WEBAT: logged in, only /api/zones is read (no public request)');
    assert(t.sb.zonesCache === t.sb.zonesCache && t.sb.zonesCache.generation === 5 && t.sb.zoneName(0) === 'Full0' && !t.sb.zonesCache.publicOnly, 'WEBAT: logged in, zonesCache is the full admin body');
    t.sb.renderLoggedOutLines();
    assert(t.el('loggedOutLine').hidden === true && t.sb.publicView === null, 'WEBAT: logged in, no logged-out line');
    t.sb.renderAuxCard();
    assert(t.el('auxCard').style.display === 'none', 'WEBAT: logged in without aux outputs the card stays hidden as before');
  }
  // ---- a blip while logged in must not downgrade a real config to the public subset
  {
    const t = mk({ role: 'admin', answers: { '/api/zones': { body: FULL }, '/api/dashboard_public': { body: PUBLIC } } });
    await t.sb.loadZones(); await flush();
    t.sb.window.fetch = null;
    t.sb.fetch = (url) => { t.calls.push(url); return url === '/api/zones' ? Promise.reject(new Error('network')) : Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(PUBLIC) }); };
    await t.sb.loadZones(); await flush();
    assert(t.sb.zonesCache.generation === 5 && t.sb.zoneName(0) === 'Full0', 'WEBAT: a failed admin read never replaces a loaded full config with the public subset');
  }
  // ---- both reads fail: nothing changes, no throw
  {
    const t = mk({ role: 'none', answers: { '/api/zones': { reject: true }, '/api/dashboard_public': { ok: false, status: 500, body: {} } } });
    await t.sb.loadZones(); await flush();
    assert(t.sb.zonesCache.zones.length === 0 && t.sb.zoneName(0) === 'Zone 0', 'WEBAT: with both reads failing the cards fall back to "Zone N" exactly as before');
  }
  // ---- no kiln config name, no aux
  {
    const t = mk({ role: 'none', answers: { '/api/zones': { reject: true }, '/api/dashboard_public': { body: Object.assign({}, PUBLIC, { kiln_config_name: null, aux_relays: [] }) }, '/api/kiln_configs': { reject: true } } });
    await t.sb.loadZones(); await t.sb.loadKilnConfigIndicator(); t.sb.renderAuxCard(); await flush();
    assert(t.el('kilnConfigIndicator').hidden === true && t.el('auxCard').style.display === 'none', 'WEBAT: no active config and no aux relay: both stay hidden');
  }
  // ---- change 3: the autotune pseudo-profile has no plan
  {
    const t = mk({ role: 'admin', answers: {} });
    t.sb.noteExecPlanChange(255, false);
    assert(JSON.stringify(t.planCalls) === JSON.stringify([['plan', undefined]]), 'WEBAT: an autotune run (profile id 255) requests no plan, remembers no profile, and clears the drawn plan');
    t.planCalls.length = 0;
    t.sb.noteExecPlanChange(undefined, true);
    assert(t.planCalls.length === 0, 'WEBAT: the run ending does not persist or select the pseudo-profile');
    t.sb.noteExecPlanChange(3, false);
    assert(JSON.stringify(t.planCalls) === JSON.stringify([['plan', 3], ['persist', 3]]), 'WEBAT: a real profile still requests its plan and is remembered');
    t.planCalls.length = 0;
    t.sb.noteExecPlanChange(undefined, true);
    assert(JSON.stringify(t.planCalls) === JSON.stringify([['persist', 3], ['select', 3]]), 'WEBAT: a real profile ending is still remembered and selected');
  }
  // ---- wiring and route tier
  assert(/ROUTE_TIER\("\/api\/dashboard_public", HTTP_GET, ROUTE_TIER_OPEN\)/.test(ROUTES), 'WEBAT: /api/dashboard_public is an OPEN route (reads only)');
  assert(!/ROUTE_TIER\("\/api\/zones", HTTP_GET, ROUTE_TIER_(OPEN|USER)\)/.test(ROUTES) && /ROUTE_TIER\("\/api\/aux_outputs", HTTP_GET, ROUTE_TIER_ADMIN\)/.test(ROUTES), 'WEBAT: the big admin bodies keep their tier');
  assert(/ROUTE_TIER\("\/api\/profile_exec\/stop", HTTP_POST, ROUTE_TIER_USER\)/.test(ROUTES), 'WEBAT: Stop stays a login-gated write (unchanged)');
  assert(/window\.addEventListener\('kc-logout', loadPublicView\)/.test(MAIN) && /setInterval\(function \(\) \{ if \(window\.kcSessionRole === 'none'\) loadPublicView\(\); \}, 10000\)/.test(MAIN) && /renderLoggedOutLines\(\);\s*renderRelayLife\(data\)/.test(MAIN), 'WEBAT: the public view refreshes on logout, on a 10 s timer while logged out, and the line follows the session role each poll');
  // ---- L1b: the public body stands in only for a refused login (401 / 403 / cancelled prompt); a real failure takes the pre-package path
  for (const c of [{ status: 401, ok: false }, { status: 403, ok: false }, { reject: true }]) {
    const t = mk({ role: 'none', answers: { '/api/zones': c, '/api/dashboard_public': { body: PUBLIC } } });
    await t.sb.loadZones(); await flush();
    assert(t.calls.indexOf('/api/dashboard_public') >= 0 && t.sb.zonesCache.publicOnly === true, 'WEBAT L1b: ' + JSON.stringify(c) + ' on /api/zones falls back to the public body');
  }
  for (const c of [{ netfail: true }, { status: 500, ok: false, body: {} }, { status: 503, ok: false, body: {} }, { badjson: true }]) {
    const t = mk({ role: 'admin', answers: { '/api/zones': c, '/api/dashboard_public': { body: PUBLIC } } });
    await t.sb.loadZones(); await flush();
    assert(t.calls.indexOf('/api/dashboard_public') < 0 && !t.sb.zonesCache.publicOnly && t.sb.zonesCache.zones.length === 0, 'WEBAT L1b: ' + JSON.stringify(c) + ' for a logged-in user never reads or shows the public body (pre-package behaviour)');
  }
  // ---- L1a: the start advice refreshes zonesCache first when only the public subset (or nothing) is loaded
  {
    const run = async (preload, role) => {
      const t = mk({ role, answers: { '/api/zones': { body: FULL }, '/api/dashboard_public': { body: PUBLIC } } });
      if (preload === 'public') { t.sb.zonesCache = { publicOnly: true, zones: PUBLIC.zones, thermo_count: 3, relay_names: [] }; }
      if (preload === 'full') { t.sb.zonesCache = FULL; }
      const order = []; t.sb.order = order;
      vm.runInContext(`document.getElementById('profileSelect').value = '3'; startFlowPending = false; profileTitleById = {}; var order2 = order;
        fetchProfileFeas = function () { order.push('feas:' + (zonesCache.publicOnly ? 'public' : (zonesCache.zones.length ? 'full' : 'empty'))); return Promise.resolve({}); };
        startWithin = function (p) { return p; }; slowKilnZones = function () { return []; }; startAdviceJson = function () { return Promise.resolve(null); };
        feasSummarize = function () { return null; }; noModelBodyHtml = function () { return ''; }; computeNoModelZones = function () { order.push('advice:' + zonesCache.zones.length); return []; };
        computeSlowKilnWarn = function () { return null; }; openFeasStartPopup = function () {}; proceedToStart = function () { order.push('start'); };`, t.sb);
      await vm.runInContext('startButtonFlow()', t.sb); await flush();
      return { order, calls: t.calls };
    };
    let r = await run('public', 'admin');
    assert(r.calls[0] === '/api/zones' && r.order[0] === 'feas:full', 'WEBAT L1a: only the public subset loaded: /api/zones is read before the start advice is computed');
    r = await run('empty', 'admin');
    assert(r.calls[0] === '/api/zones' && r.order[0] === 'feas:full', 'WEBAT L1a: an empty zone list is refreshed before the start advice');
    r = await run('full', 'admin');
    assert(r.calls.length === 0 && r.order[0] === 'feas:full', 'WEBAT L1a: a loaded full config is not re-read');
    // fix round 2: /api/zones is admin tier, so a user-role operator (public-only cache) or a logged-out viewer never triggers it from the Start click
    r = await run('public', 'user');
    assert(r.calls.indexOf('/api/zones') < 0 && r.order.indexOf('start') >= 0 && r.order[0] === 'feas:public', 'WEBAT fix2: a user-role Start click makes no /api/zones request (no administrator prompt) and the start goes ahead');
    r = await run('empty', 'user');
    assert(r.calls.indexOf('/api/zones') < 0, 'WEBAT fix2: a user-role Start click with an empty zone list makes no /api/zones request');
    r = await run('public', 'none');
    assert(r.calls.length === 0 && r.order.indexOf('start') >= 0, 'WEBAT fix2: logged out the Start click does not read /api/zones (the start request itself raises the login prompt)');
  }
  // ---- L4: HTML escaping on the logged-out paths
  {
    const EVIL = '<img src=x onerror=alert(1)>"\'';
    const t = mk({ role: 'none', answers: { '/api/zones': { reject: true }, '/api/dashboard_public': { body: Object.assign({}, PUBLIC, { relay_names: ['', '', '', EVIL], kiln_config_name: EVIL, zones: [{ zone: 0, name: EVIL, zone_type: 0, thermo_mask: 1, relay_mask: 1, ct_mask: 1 }] }) }, '/api/kiln_configs': { reject: true } } });
    await t.sb.loadZones(); await flush();
    t.sb.renderAuxCard();
    const html = t.el('auxCard').innerHTML;
    assert(html.indexOf('<img') < 0 && html.indexOf('&lt;img') >= 0, 'WEBAT L4: renderAuxReadOnly escapes an aux relay name containing <img onerror=...>');
    assert(t.sb.zoneName(0).indexOf('<img') < 0 && t.sb.zoneName(0).indexOf('&lt;img') >= 0, 'WEBAT L4: the logged-out zone name is escaped where it is drawn');
    assert(t.el('kilnConfigActiveName').textContent === EVIL && t.el('kilnConfigActiveName').innerHTML === '', 'WEBAT L4: the config name goes through textContent only, never innerHTML');
    assert(t.sb.relayStatusHtml(0, t.sb.lastChannelsData.relays).indexOf('<img') < 0, 'WEBAT L4: the relay chips carry no raw relay name markup');
  }
  // ---- L6: the PID button on a zone card while only the public body is loaded goes to the login prompt, not the PID popup
  {
    const run = async (pub, role) => {
      const t = mk({ role, answers: { '/api/zones': { body: FULL } } });
      t.sb.zonesCache = pub ? { publicOnly: true, zones: PUBLIC.zones } : FULL;
      t.sb.window.kcSessionRole = role;
      const log = []; t.sb.openPidPopup = (z) => log.push('popup:' + z);
      t.sb.fetch = (url, init) => { log.push('fetch:' + url + (init && init.__kcUserAction ? ':user' : '')); return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(FULL) }); };
      t.sb.openPidPopupOrLogin(1); await flush();
      return log;
    };
    let log = await run(true, 'none');
    assert(log[0] === 'fetch:/api/zones:user' && log.indexOf('popup:1') > 0, 'WEBAT L6: logged out, the user-initiated read (which carries the sign-in prompt) comes first and the popup opens only after it succeeded');
    const t2 = mk({ role: 'none', answers: {} });
    t2.sb.zonesCache = { publicOnly: true, zones: PUBLIC.zones }; t2.sb.window.kcSessionRole = 'none';
    const l2 = []; t2.sb.openPidPopup = (z) => l2.push('popup:' + z);
    t2.sb.fetch = () => { const e = new Error('cancelled'); e.name = 'AuthCancelled'; return Promise.reject(e); };
    t2.sb.openPidPopupOrLogin(1); await flush();
    assert(l2.length === 0, 'WEBAT L6: logged out and the sign-in is cancelled or refused: the PID popup never opens');
    log = await run(false, 'admin');
    assert(log.length === 1 && log[0] === 'popup:1', 'WEBAT L6: logged in the PID button opens the popup directly, as before');
    assert(/closest\('\.pid-btn'\)[\s\S]{0,120}openPidPopupOrLogin\(Number\(/.test(MAIN) && !/attachLongPress/.test(MAIN) && !/openPidPopup\(Number/.test(MAIN), 'WEBAT L6: the zone card PID button is wired to the login-aware opener (no hidden long press)');
  }
  // ---- unchecked item: last_run.profile_id 255 (an autotune breadcrumb) is never selected, planned or persisted
  {
    const x = { window: { localStorage: null }, document: { getElementById: () => null } };
    const store = {}; x.window.localStorage = { getItem: (k) => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = String(v); }, removeItem: (k) => { delete store[k]; } };
    vm.createContext(x);
    vm.runInContext(['var LAST_PROFILE_STORAGE_KEY = "kc_last"', pageFn('main_page.html', 'setPersistedLastProfileId'), pageFn('main_page.html', 'getPersistedLastProfile'), pageFn('main_page.html', 'newestFiredProfile'), pageFn('main_page.html', 'pickInitialProfileId')].join(';\n'), x);
    const t = { sb: x };
    const lr = { last_run: { present: true, profile_id: 255 } };
    assert(t.sb.pickInitialProfileId({ value: '2' }, lr, []) === '2' && t.sb.pickInitialProfileId({ value: '2' }, lr, [{ id: 255 }, { id: 2 }]) === '2', 'WEBAT 255: a last_run of the autotune pseudo-profile is not picked (with or without a profile list)');
    assert(t.sb.pickInitialProfileId({ value: '2' }, { last_run: { present: true, profile_id: 4 } }, []) === '4', 'WEBAT 255: a real last_run profile is still picked');
    t.sb.setPersistedLastProfileId(255);
    assert(t.sb.getPersistedLastProfile() === undefined, 'WEBAT 255: 255 is never persisted');
    store.kc_last = (JSON.stringify({ id: '255', t: 5 }));
    assert(t.sb.pickInitialProfileId({ value: '2' }, null, []) === '2', 'WEBAT 255: a stored 255 from an older page is ignored');
    assert(t.sb.pickInitialProfileId({ value: '2' }, null, [{ id: 255, last_run_started_unix_s: 99 }, { id: 2 }]) === '2', 'WEBAT 255: a fired-profile list entry 255 is ignored');
  }
  // ---- L5: durations of an hour or more are never minutes only
  {
    const t = mk({ role: 'admin', answers: {} });
    const E = t.sb.fmtElapsed;
    assert(E(0) === '0 min' && E(59 * 60) === '59 min' && E(60 * 60) === '1 h' && E(90 * 60) === '1 h 30 min' && E(13 * 3600 + 24 * 60) === '13 h 24 min' && E(780 * 60) === '13 h' && E(900 * 60) === '15 h', 'WEBAT L5: chart note / autotune elapsed text: 0 min, 59 min, 1 h, 1 h 30 min, 13 h 24 min, 13 h, 15 h');
    const T = t.sb.fmtTick;
    assert(T(59 * 60) === '59:00' && T(3600) === '1 h' && T(5400) === '1 h 30' && T(780 * 60) === '13 h' && T(13 * 3600 + 24 * 60) === '13 h 24' && T(3600 + 59.6 * 60 - 3600) !== '' && T(7199) === '2 h', 'WEBAT L5: axis tick labels never read "780:00": 59:00, 1 h, 1 h 30, 13 h, 13 h 24, no "1 h 60"');
    assert(!/fmtTick\((opts\.tMin|opts\.actualMaxT|opts\.totalPlannedS|opts\.planMaxT|st\.elapsed_s)\)/.test(MAIN), 'WEBAT L5: the chart notes and the autotune line use the elapsed formatter, not the tick formatter');
    const pl = (o, n) => t.sb.witnessPlanSentence({ segment: 1, target_c: 1000, dwell_old_min: o }, { dwell_new_min: n, trims_c: [] });
    assert(pl(59, 60).indexOf('59 min -> 1 h') >= 0 && pl(90, 804).indexOf('1 h 30 min -> 13 h 24 min') >= 0, 'WEBAT L5: peak hold change sentence: 59 min -> 1 h, 1 h 30 min -> 13 h 24 min');
    assert(t.sb.witnessEndShift({ dwell_old_min: 0 }, { dwell_new_min: 59 }) === 'The firing ends about 59 min later.' && t.sb.witnessEndShift({ dwell_old_min: 0 }, { dwell_new_min: 60 }) === 'The firing ends about 1 h later.' && t.sb.witnessEndShift({ dwell_old_min: 90 }, { dwell_new_min: 0 }) === 'The firing ends about 1 h 30 min earlier.', 'WEBAT L5: end shift: 59 min, 1 h, 1 h 30 min');
    const mkp = (fnSrc, ctx) => { const x = Object.assign({ window: t.sb.window }, ctx); vm.createContext(x); vm.runInContext(fnSrc, x); return x; };
    const io = mkp(pageFn('profiles_page.html', 'ioSegmentText'), { relayNames: ['R1'] });
    const ioT = (m) => io.ioSegmentText({ io_target: 1, io_state: 1, dwell_min: m, io_blocking: 1 });
    assert(ioT(59).indexOf('for 59 min') >= 0 && ioT(60).indexOf('for 1 h ') >= 0 && ioT(90).indexOf('for 1 h 30 min') >= 0 && ioT(804).indexOf('for 13 h 24 min') >= 0, 'WEBAT L5: profile IO segment "for N": 59 min, 1 h, 1 h 30 min, 13 h 24 min');
    const ep = mkp(pageFn('live_profile_page.html', 'endPromptLine'), { trimsText: () => '', zoneNamesCache: null });
    assert(ep.endPromptLine(59, null).indexOf('peak hold +59 min') >= 0 && ep.endPromptLine(-60, null).indexOf('peak hold -1 h') >= 0 && ep.endPromptLine(90, null).indexOf('peak hold +1 h 30 min') >= 0 && ep.endPromptLine(804, null).indexOf('+13 h 24 min') >= 0, 'WEBAT L5: end-of-firing peak hold: +59 min, -1 h, +1 h 30 min, +13 h 24 min');
    const PRO = fs.readFileSync(resolveDriverFile(DIR, 'profiles_page.html'), 'utf8'), ZON = fs.readFileSync(resolveDriverFile(DIR, 'zones_page.html'), 'utf8');
    assert(/ctx\.fillText\(window\.kcDurMin\(Math\.round\(tMax\)\), cssW - padR - 30/.test(PRO) && !/tMax\.toFixed\(0\) \+ ' min'/.test(PRO), 'WEBAT L5: the profile preview axis end label is hours and minutes from an hour');
    assert(/kgEsc\(window\.kcDurMin\(f\.samples\)\)/.test(ZON) && !/String\(f\.samples\)\) \+ ' min'/.test(ZON) && /window\.kcDur\(s\.relay_tu_s\)/.test(ZON), 'WEBAT L5: firing-stats sample counts (1 per minute) and the relay period use the duration formatter');
    const km = vm.runInContext('window', t.sb);
    assert(km.kcDurMin(59) === '59 min' && km.kcDurMin(60) === '1 h' && km.kcDurMin(90) === '1 h 30 min' && km.kcDurMin(804) === '13 h 24 min' && km.kcDurMin(null) === '' && km.kcDurMin('') === '', 'WEBAT L5: kcDurMin gives minutes below an hour and hours and minutes from it');
  }
  // ---- L7: the duty axis ticks match the temperature axis density, short ticks and labels only
  {
    const t = mk({ role: 'admin', answers: {} });
    assert(JSON.stringify(t.sb.dutyAxisTicks(200)) === '[0,0.2,0.4,0.6,0.8,1]' && JSON.stringify(t.sb.dutyAxisTicks(100)) === '[0,0.2,0.4,0.6,0.8,1]' && JSON.stringify(t.sb.dutyAxisTicks(99)) === '[0,0.5,1]', 'WEBAT L7: duty ticks 0,20,40,60,80,100 % on a normal plot, 0,50,100 % when the plot is under 100 px tall');
    const labels = t.sb.dutyAxisTicks(200).map(t.sb.fmtDutyPct).join(' ');
    assert(labels === '0% 20% 40% 60% 80% 100%', 'WEBAT L7: labels carry a % sign');
    const ops = [];
    const ctx = { beginPath() { ops.push('begin'); }, moveTo() { ops.push('move'); }, lineTo() { ops.push('line'); }, stroke() { ops.push('stroke'); }, fillText(l, x, y) { ops.push('text:' + l + '@' + x + ',' + Math.round(y)); }, set fillStyle(v) {}, set strokeStyle(v) {}, set font(v) { ops.push('font:' + v); }, set textAlign(v) {}, set textBaseline(v) {} };
    t.sb.drawDutyTicks({ ctx, cssW: 360, padR: 46, padT: 10, plotH: 200, muted: '#888', border: '#ccc' });
    const texts = ops.filter((o) => o.indexOf('text:') === 0);
    assert(texts.length === 6 && texts[0] === 'text:0%@318,210' && texts[5] === 'text:100%@318,18' && ops.filter((o) => o === 'stroke').length === 6 && ops.indexOf('font:10px sans-serif') >= 0, 'WEBAT L7: 6 short tick marks and 6 labels right of the plot (x = cssW - padR + 4), same 10px font as the temperature labels, no grid lines');
    assert((MAIN.match(/drawDutyTicks\(g\);/g) || []).length === 3 && !/fillText\(fmtDutyPct\(1\)/.test(MAIN), 'WEBAT L7: the history chart, the autotune chart and the whole-firing chart draw the duty ticks');
  }
  // ---- fix round 2: every duty tick sits at the trace's own y for that duty; 0 % at the plot bottom, 100 % at the top
  {
    const t = mk({ role: 'admin', answers: {} });
    const ys = [], texts = [];
    const ctx = { beginPath() {}, moveTo(x, y) { ys.push(y); }, lineTo() {}, stroke() {}, fillText(l, x, y) { texts.push(l); }, set fillStyle(v) {}, set strokeStyle(v) {}, set font(v) {}, set textAlign(v) {}, set textBaseline(v) {} };
    const g = { ctx, cssW: 360, padR: 46, padT: 10, plotH: 200, muted: '#888', border: '#ccc' };
    t.sb.drawDutyTicks(g);
    const want = [0, 0.2, 0.4, 0.6, 0.8, 1];
    assert(ys.length === 6 && ys[0] === 210 && ys[5] === 10, 'WEBAT fix2: the 0 % tick is at the bottom of the plot (padT + plotH) and the 100 % tick at the top (padT)');
    assert(want.every((d, i) => Math.abs(ys[i] - (g.padT + g.plotH - d * g.plotH)) < 1e-9 && Math.abs(ys[i] - t.sb.dutyY(g.padT, g.plotH, d)) < 1e-9), 'WEBAT fix2: every tick y equals the trace y for that duty (' + ys.join(',') + ')');
    const ys2 = []; ctx.moveTo = (x, y) => ys2.push(y);
    t.sb.drawDutyTicks({ ctx, cssW: 360, padR: 46, padT: 20, plotH: 80, muted: '#888', border: '#ccc' });
    assert(ys2.join(',') === '100,60,20', 'WEBAT fix2: a short plot (padT 20, plotH 80) puts 0/50/100 % at 100/60/20');
    assert((MAIN.match(/dutyY\(/g) || []).length >= 4 && /function yDuty\(d\) \{ return dutyY\(padT, plotH, d\); \}/.test(MAIN) && /function yDuty\(d\) \{ return dutyY\(g\.padT, g\.plotH, d\); \}/.test(MAIN), 'WEBAT fix2: both duty traces and the ticks use the one dutyY function');
  }
  // ---- fix round 2: kcDurMin(0) reads "0 min"
  {
    const t = mk({ role: 'admin', answers: {} });
    const km = vm.runInContext('window', t.sb);
    assert(km.kcDurMin(0) === '0 min' && km.kcDurMin('0') === '0 min' && km.kcDurMin(1) === '1 min' && km.kcDurMin(0.5) === '30 s', 'WEBAT fix2: a zero minute count reads "0 min", not "0 s"');
  }
  // ---- fix round 2: adjacent x-axis tick labels differ (a short window after the first hour)
  {
    const t = mk({ role: 'admin', answers: {} });
    const drawn = [];
    const ctx = { beginPath() {}, moveTo() {}, lineTo() {}, stroke() {}, fillText(l) { drawn.push(l); }, measureText: (l) => ({ width: l.length * 5 }), set fillStyle(v) {}, set strokeStyle(v) {}, set font(v) {} };
    t.sb.drawChartAxis({ ctx, cssW: 360, cssH: 200, padT: 10, plotH: 150, muted: '#888', border: '#ccc' }, (v) => v, (v) => v, 3630, 3750);
    assert(drawn.length === 4 && drawn.every((l, i) => i === 0 || l !== drawn[i - 1]), 'WEBAT fix2: a 2-minute window from 1 h 0 min 30 s has four different tick labels (' + drawn.join(' | ') + ')');
    const drawn2 = [];
    ctx.fillText = (l) => drawn2.push(l);
    t.sb.drawChartAxis({ ctx, cssW: 360, cssH: 200, padT: 10, plotH: 150, muted: '#888', border: '#ccc' }, (v) => v, (v) => v, 0, 7200);
    assert(drawn2.join('|') === '0:00|40:00|1 h 20|2 h', 'WEBAT fix2: a normal 2-hour window still draws four labels');
    assert(t.sb.fmtTick(3630) === '1 h 01' && t.sb.fmtTick(3600) === '1 h' && t.sb.fmtTick(125) === '2:05', 'WEBAT fix2: the ordinary tick format is unchanged');
  }
  console.log(failed ? 'FAILED ' + failed : 'all passed');
  process.exit(failed ? 1 : 0);
})();

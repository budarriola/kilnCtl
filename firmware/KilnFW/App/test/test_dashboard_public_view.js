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
].join('\n');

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
      if (a.reject) return Promise.reject(new Error('sign-in cancelled'));
      return Promise.resolve({ ok: a.ok !== false, status: a.status || 200, json: () => Promise.resolve(a.body) });
    },
  };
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
  console.log(failed ? 'FAILED ' + failed : 'all passed');
  process.exit(failed ? 1 : 0);
})();

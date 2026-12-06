/* Node-only test for the guided CT calibration UI (kcCtGuidedCal in commissioning_shared.js) and its two
 * page hooks (setup wizard CT-cal rows, /settings/zones per-zone block).
 * Run: node firmware/KilnFW/App/test/test_ct_guided_cal_ui.js */
'use strict';
const assert = require('assert');
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');

const dir = resolveDriversDir(__dirname);
const sharedCode = fs.readFileSync(resolveDriverFile(dir, 'commissioning_shared.js'), 'utf8');
const wizardHtml = fs.readFileSync(resolveDriverFile(dir, 'setup_wizard_page.html'), 'utf8');
const zonesHtml = fs.readFileSync(resolveDriverFile(dir, 'zones_page.html'), 'utf8');

let passed = 0;
function check(cond, msg) { assert.ok(cond, msg); passed++; }

const sandbox = { window: {}, console };
sandbox.window = sandbox;
const winListeners = {};
sandbox.addEventListener = (n, f) => { winListeners[n] = f; };
sandbox.removeEventListener = (n) => { delete winListeners[n]; };
sandbox.window.fetch = () => Promise.reject(new Error('no fetch'));
vm.createContext(sandbox);
new vm.Script(sharedCode, { filename: 'commissioning_shared.js' }).runInContext(sandbox);
const G = sandbox.kcCtGuidedCal;
check(G && typeof G.view === 'function' && typeof G.mount === 'function', 'kcCtGuidedCal exported');

function st(over) {
  return Object.assign({ ok: true, state: 'idle', active: false, energized: false, reason: '', dominant_ch: -1,
    live_mv: [10, 11, 12], live_a: [0, 0, 0] }, over);
}

/* flow states */
let v = G.view(st({}), 1);
check(v.canStart && !v.canAmps && !v.canCancel, 'idle: start only');
v = G.view(st({ state: 'sampling_off' }), 1);
check(!v.canStart && v.canCancel && v.canAmps && /heater off/.test(v.text), 'sampling_off: cancel, amps may be entered early');
v = G.view(st({ state: 'energized', energized: true }), 1, { energizedForS: 3 });
check(v.canAmps && v.canCancel && !v.canStart && v.settleLeftS === 7 && /Heater ON for 10 s \(7 s left\)/.test(v.text), 'energized: amps + countdown');
v = G.view(st({ state: 'sampling_on', energized: true }), 1);
check(v.canAmps && /heater on/.test(v.text), 'sampling_on: amps allowed');
v = G.view(st({ state: 'await_amps', energized: false }), 1);
check(v.canAmps && v.canCancel && !v.canStart && /Heater is OFF\. Enter the current/.test(v.text), 'await_amps: relays off, amps + cancel');
v = G.view(st({ state: 'confirm' }), 1);
check(v.canAmps && /still change/.test(v.text), 'confirm: amps can still be changed');
v = G.view(st({ state: 'settling' }), 1);
check(!v.canAmps && v.canCancel && /OFF/.test(v.text), 'settling: relay off, cancel allowed');
v = G.view(st({ state: 'failed', reason: 'trip latched' }), 1);
check(v.canStart && /trip latched/.test(v.text), 'failed shows reason and allows retry');
v = G.view(st({ state: 'cancelled' }), 1);
check(v.canStart && /Cancelled/.test(v.text), 'cancelled');
v = G.view({ ok: false, reason: 'admin login required' }, 1);
check(v.canStart && /admin/.test(v.text), 'error body surfaced');

/* live per-CT rows + expected highlight */
v = G.view(st({ live_a: [0.1, 7.9, 0.0], live_mv: [10, 400, 12], state: 'energized', energized: true }), 1);
check(v.rows.length === 3 && v.rows[1].expected && !v.rows[0].expected, 'expected CT highlighted');
check(v.rows[1].a === 7.9 && v.rows[1].mv === 400, 'live amps and mV carried');
check(!v.wrong, 'no wrong-channel flag when the expected CT carries the current');

/* wrong channel */
v = G.view(st({ live_a: [0, 0.3, 8.0], state: 'energized', energized: true }), 1);
check(v.wrong && v.wrongCh === 2 && v.rows[2].flag, 'live wrong-channel flagged');
v = G.view(st({ live_a: [0, 0, 8.0], state: 'failed', energized: false, dominant_ch: 2,
  reason: 'current appears on CT 2, not CT 1: wrong CT assignment' }), 1);
check(v.wrong && v.wrongCh === 2, 'wrong-channel failure flagged after de-energize');
v = G.view(st({ live_a: [0, 0, 8.0], energized: false }), 1);
check(!v.wrong, 'no live flag when not energized');

/* result: old vs new + error percent */
v = G.view(st({ state: 'done', new_a_fs: 20, new_zero_mv: 11, old_a_fs: 25, old_zero_mv: 11, old_err_pct: 25, i_ref_a: 8 }), 1);
const rt = G.resultText(v.result, 1);
check(/25\.00 -> 20\.00/.test(rt) && /\+25\.0% off/.test(rt), 'result shows old vs new and old error percent');

/* mount: DOM + request flow */
function fakeEl() {
  const kids = {};
  const el = {
    set innerHTML(h) {
      this._h = h;
      for (const c of ['.cgc-text', '.cgc-rows', '.cgc-result', '.cgc-amps', '.cgc-start', '.cgc-cancel', '.cgc-confirm']) {
        kids[c] = { textContent: '', innerHTML: '', disabled: false, value: '' };
      }
    },
    get innerHTML() { return this._h; },
    querySelector(c) { return kids[c]; },
    kids,
  };
  return el;
}
const calls = [];
let serverState = st({});
function fetchFn(url, o) {
  calls.push((o && o.method ? 'POST ' : 'GET ') + url + (o && o.body ? ' ' + o.body : ''));
  if (o && o.method === 'POST') {
    if (/action=start/.test(o.body)) serverState = st({ state: 'energized', energized: true, live_a: [0, 8, 0] });
    if (/action=amps/.test(o.body)) serverState = st({ state: 'energized', energized: true, live_a: [0, 8, 0] });
    if (/action=cancel/.test(o.body)) serverState = st({ state: 'cancelled' });
    return Promise.resolve({ json: () => Promise.resolve({ ok: true }) });
  }
  return Promise.resolve({ json: () => Promise.resolve(serverState) });
}
(async () => {
  const el = fakeEl();
  let tick = null, cleared = false;
  const h = G.mount(el, { ch: 1, zone: 2, fetchFn, setTimer: (f) => { tick = f; return 1; }, clearTimer: () => { cleared = true; } });
  await h.poll();
  check(el.kids['.cgc-start'].disabled === false && el.kids['.cgc-cancel'].disabled === true, 'mount idle buttons');
  check(/CT 1 \(this one\)/.test(el.kids['.cgc-rows'].innerHTML), 'live table lists the expected CT');
  await el.kids['.cgc-start'].onclick();
  check(calls.some((c) => c === 'POST /api/safety/commissioning/ct_guided_cal action=start&ch=1&zone=2'), 'start posts ch and zone');
  check(el.kids['.cgc-amps'].disabled === false && !el.kids['.cgc-send'], 'amps input enabled, no send button element');
  check(!/cgc-send|Use this reading/.test(el.innerHTML), 'no Use this reading button in the markup');
  el.kids['.cgc-amps'].value = '';
  await el.kids['.cgc-amps'].onchange();
  check(!calls.some((c) => /action=amps/.test(c)), 'empty amps never posted');
  el.kids['.cgc-amps'].value = '7.5';
  await el.kids['.cgc-amps'].onchange();
  check(calls.some((c) => /action=amps&amps=7\.5$/.test(c)), 'change event posts amps');
  check(/Reading received: 7\.5 A/.test(el.kids['.cgc-text'].textContent), 'reading-received confirmation shown');
  check(typeof tick === 'function', 'poll timer armed');
  serverState = st({ state: 'energized', energized: true, live_a: [0, 8, 0] });
  await h.poll();
  await el.kids['.cgc-cancel'].onclick();
  check(calls.some((c) => /action=cancel/.test(c)), 'cancel posts');
  serverState = st({ state: 'energized', energized: true });
  await h.poll();
  calls.length = 0;
  h.stop();
  check(cleared && calls.some((c) => /action=cancel/.test(c)), 'stop() cancels a running calibration and clears the timer');

  /* refused start surfaces the reason */
  const el2 = fakeEl();
  const h2 = G.mount(el2, { ch: 0, fetchFn: (u, o) => (o && o.method === 'POST'
    ? Promise.resolve({ json: () => Promise.resolve({ ok: false, reason: 'a firing profile or autotune is running' }) })
    : Promise.resolve({ json: () => Promise.resolve(st({})) })), setTimer: () => 1, clearTimer: () => {} });
  await h2.poll();
  await el2.kids['.cgc-start'].onclick();
  check(/Refused: a firing profile/.test(el2.kids['.cgc-text'].textContent), '409 refusal reason shown');

  /* page hooks */
  check(/<script defer src="\/commissioning_shared\.js"><\/script>/.test(zonesHtml), 'zones page loads commissioning_shared.js');
  check(/class="cgc-open"/.test(zonesHtml) && /kcCtGuidedCal\.mount/.test(zonesHtml) && /zone: parseInt/.test(zonesHtml),
    'zones page mounts the guided cal with a zone');
  check(!/kcCtGuidedCal/.test(wizardHtml) && /kcCtCommission\.mount/.test(wizardHtml), 'wizard uses the CT setup widget, not per-channel guided cal');
  check(/step7Cc\.stop\(\)/.test(wizardHtml), 'wizard stops (cancels) the CT setup when leaving the step');

  /* --- review fixes --- */
  /* countdown is client-side from when energized was first seen */
  v = G.view(st({ state: 'energized', energized: true, live_a: [0, 8, 0] }), 1, { energizedForS: 12 });
  check(v.settleLeftS === 0, 'no countdown after 10 s');
  /* uncalibrated own CT (0 A) cannot be compared: no false wrong-channel flag */
  v = G.view(st({ live_a: [0, 0, 8.0], state: 'energized', energized: true }), 1);
  check(!v.wrong && v.ownUncalibrated, 'own CT at 0 A (uncalibrated) does not raise a wrong-channel flag');
  /* refusal explanations */
  check(/step 8/.test(G.explain('set and commit the per-relay CT channel mapping in setup step 8 first')) &&
        !/sweep/.test(G.explain('set and commit the per-relay CT channel mapping in setup step 8 first')), 'unmapped refusal explained');
  check(/not supported with summed/.test(G.explain('summed CT topology is not supported by guided calibration')), 'summed refusal explained');
  /* leaving the page cancels with keepalive */
  const el3 = fakeEl();
  const reqs = [];
  const h3 = G.mount(el3, { ch: 1, fetchFn: (u, o) => { reqs.push(o || {}); return Promise.resolve({ json: () => Promise.resolve(st({ state: 'energized', energized: true })) }); },
    setTimer: () => 1, clearTimer: () => {} });
  await h3.poll();
  check(typeof winListeners.pagehide === 'function', 'pagehide handler registered');
  reqs.length = 0;
  winListeners.pagehide();
  check(reqs.length === 1 && reqs[0].keepalive === true && /action=cancel/.test(reqs[0].body), 'pagehide sends keepalive cancel');
  check(typeof winListeners.visibilitychange === 'undefined', 'no visibilitychange cancel (screen lock must not kill a run)');
  /* live amps poller */
  let gotA = null;
  const lv = G.liveAmps((a) => { gotA = a; }, { fetchFn: () => Promise.resolve({ json: () => Promise.resolve(st({ live_a: [1, 2.5, 3] })) }), setTimer: () => 1, clearTimer: () => {} });
  await lv.tick();
  check(gotA && gotA[1] === 2.5 && G.liveText(gotA[1]) === 'live 2.50 A' && G.liveText(null) === 'live n/a', 'live amps poller');
  check(/liveAmps/.test(zonesHtml) && /class="cgc-live/.test(zonesHtml), 'zones page shows live amps');

  /* --- finding fixes: confirm, mis-map, token/visibility --- */
  v = G.view(st({ state: 'confirm', new_a_fs: 20, new_zero_mv: 11, old_a_fs: 25, old_zero_mv: 11, old_err_pct: 25, change_pct: -20, i_ref_a: 8 }), 1);
  check(v.canConfirm && v.canCancel && !v.canStart && /Confirm/.test(v.text), 'confirm phase offers confirm and cancel');
  check(/-20\.0%/.test(G.resultText(v.result, 1)) && /25\.00 -> 20\.00/.test(G.resultText(v.result, 1)), 'confirm shows old, new and percent change');
  v = G.view(st({ live_a: [0, 0.2, 8.0], live_mv: [10, 20, 400], state: 'energized', energized: true }), 1);
  check(v.wrong && v.wrongCh === 2, 'neighbour at ~1x I_ref with own CT near zero is flagged');
  v = G.view(st({ live_a: [0, 0, 0], live_mv: [10, 20, 400], state: 'energized', energized: true }), 1);
  check(v.wrong && v.wrongCh === 2, 'uncalibrated own CT: mV rise on a neighbour flagged');
    {
    const urls = [];
    const elT = fakeEl();
    let vis = 'visible';
    sandbox.document = { visibilityState: 'visible' };
    sandbox.document.__defineGetter__('visibilityState', () => vis);
    const hT = G.mount(elT, { ch: 1, fetchFn: (u, o) => { urls.push(u); return Promise.resolve({ json: () => Promise.resolve(o && o.method ? { ok: true, token: 4242 } : st({ state: 'energized', energized: true })) }); },
      setTimer: () => 1, clearTimer: () => {} });
    await elT.kids['.cgc-start'].onclick();
    urls.length = 0;
    await hT.poll();
    check(urls.some((u) => /\?token=4242$/.test(u)), 'poll carries the run token while visible');
    urls.length = 0; vis = 'hidden';
    await hT.poll();
    check(urls.length === 1 && !/token/.test(urls[0]), 'hidden page withholds the token');
    vis = 'visible'; urls.length = 0;
    await hT.poll();
    check(/token=4242/.test(urls[0]), 'token resumes when visible again');
    const lvUrls = [];
    const lv2 = G.liveAmps(() => {}, { fetchFn: (u) => { lvUrls.push(u); return Promise.resolve({ json: () => Promise.resolve(st({})) }); }, setTimer: () => 1, clearTimer: () => {} });
    await lv2.tick();
    check(lvUrls.length >= 1 && lvUrls.every((u) => !/token/.test(u)), 'live-amps poller never sends the token');
    delete sandbox.document;
  }

  /* --- FX-C P5: a CT setup (commission mode) run owns the route: busy-foreign, never cancelled or rendered from here --- */
  {
    const fgn = { mode: 'commission', state: 'await_amps', step: 0, steps: [{ zone: 1, status: 'ok', ch: 1, i_ref_a: 5, a_fs: 30 }], review: [{ ch: 1 }] };
    let fv = G.view(fgn, 1);
    check(fv.foreign && !fv.canStart && !fv.active && !fv.canCancel && !fv.canAmps && !fv.canConfirm && fv.result === null &&
      /setup wizard/.test(fv.text), 'commission-mode run: busy-foreign view, no actions, no result');
    fv = G.view({ mode: 'commission', state: 'done' }, 1);
    check(fv.canStart && !fv.foreign, 'a finished commission run is not busy');
    const elF = fakeEl(); const reqsF = [];
    const hF = G.mount(elF, { ch: 1, fetchFn: (u, o) => { reqsF.push(o || {}); return Promise.resolve({ json: () => Promise.resolve(fgn) }); },
      setTimer: () => 1, clearTimer: () => {} });
    await hF.poll(); reqsF.length = 0;
    winListeners.pagehide(); hF.stop();
    check(!reqsF.some((r) => r.method === 'POST'), 'zones widget never cancels a CT setup run (pagehide or stop)');
    check(elF.kids['.cgc-start'].disabled === true && elF.kids['.cgc-cancel'].disabled === true, 'zones widget buttons disabled while CT setup runs');
  }

  console.log('test_ct_guided_cal_ui: ' + passed + ' checks passed');
})().catch((e) => { console.error('ASSERTION FAILED: ' + (e && e.stack || e)); process.exit(1); });

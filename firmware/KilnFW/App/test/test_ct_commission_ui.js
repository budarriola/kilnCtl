/* Node-only test for the CT setup widget (kcCtCommission in commissioning_shared.js): texts and buttons per
 * state from fake GET JSON, review table, Write disabled while blocked, amps posted on change (also while the zone is
 * on), cs_cancel on pagehide, teardown.
 * Run: node firmware/KilnFW/App/test/test_ct_commission_ui.js */
'use strict';
const assert = require('assert');
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');

const dir = resolveDriversDir(__dirname);
const sharedCode = fs.readFileSync(resolveDriverFile(dir, 'commissioning_shared.js'), 'utf8');

let passed = 0;
function check(cond, msg) { assert.ok(cond, msg); passed++; }

const sandbox = { console };
sandbox.window = sandbox;
const winListeners = {};
sandbox.addEventListener = (n, f) => { winListeners[n] = f; };
sandbox.removeEventListener = (n) => { delete winListeners[n]; };
sandbox.fetch = () => Promise.reject(new Error('no fetch'));
vm.createContext(sandbox);
new vm.Script(sharedCode, { filename: 'commissioning_shared.js' }).runInContext(sandbox);
const C = sandbox.kcCtCommission;
check(C && typeof C.view === 'function' && typeof C.mount === 'function', 'kcCtCommission exported');

const STEP = (over) => Object.assign({ zone: 1, zone_name: 'Top', relay: 0, relay_label: 'Relay0 (K3/J8)', status: 'pending',
  ch: -1, rise_mv: [0, 0, 0], i_ref_a: null, a_fs: null, a_fs_old: null, note: '' }, over);
function st(over) {
  return Object.assign({ mode: 'commission', state: 'idle', reason: '', fail_kind: '', step: 0, step_count: 2, relays_on: false,
    on_left_s: 0, wait_left_s: 0, topology: 'per_zone', fitted_mask: 7, zero_mv: [1650, 1651, 1652], live_mv: [1650, 1700, 1652],
    live_a: [0, 0, 0], steps: [STEP({}), STEP({ zone: 2, zone_name: 'Mid', relay: 1, relay_label: 'Relay1 (K5/J11)' })],
    unheated: [], review: [], zone_ct_new: [0, 1, 2, 3], blocked: false, block_reason: '', warnings: [] }, over);
}

/* ---- pure view per state ---- */
let v = C.view({ ok: true, mode: 'channel', state: 'idle' });
check(v.canStart && !v.active && /clamp meter/.test(v.text), 'no CT setup run: intro with Start');
v = C.view(st({ state: 'zero' }));
check(v.active && v.canCancel && /zero offset/.test(v.text) && v.liveRows && !v.canHeat, 'zero state');
v = C.view(st({ state: 'await_place' }));
check(v.canHeat && v.canSkip && v.canCancel && !v.canStart, 'await_place buttons');
check(/Step 1 of 2/.test(v.text) && /zone 1 \(Top\)/.test(v.text) && /Relay0 \(K3\/J8\)/.test(v.text), 'await_place names step, zone, relay');
check(/ONE wire leaving contactor K3\/J8/.test(v.text) && /HOLD\/MAX/.test(v.text) && /Heat zone 1 now/.test(v.text), 'await_place clamp text');
v = C.view(st({ state: 'sampling_off' }));
check(v.canAmps && v.canStop && !v.canHeat, 'sampling_off: amps optional, stop heat available');
v = C.view(st({ state: 'energized', relays_on: true, on_left_s: 7 }));
check(/Zone 1 is ON: 7s left\. Read the clamp meter now\./.test(v.text) && v.canAmps && v.canStop, 'energized countdown text + stop');
v = C.view(st({ state: 'sampling_on', relays_on: true, on_left_s: 2 }));
check(/2s left/.test(v.text) && v.canAmps && v.canStop, 'sampling_on');
const okStep = STEP({ status: 'ok', ch: 1, rise_mv: [3, 120, 4], i_ref_a: 8.2, a_fs: 31.5, a_fs_old: 30 });
v = C.view(st({ state: 'await_amps', steps: [okStep, STEP({ zone: 2 })] }));
check(/Heat is off\. CT 1 saw the current \(rise 120 mV\)\. What did the clamp meter read while zone 1 was on\?/.test(v.text) &&
  v.canUse && v.canRetry && v.canCancel && v.canAmps && !v.canStop, 'await_amps question');
for (const [status, re] of [['no_ct', /No CT saw enough current/], ['ambiguous', /More than one CT/], ['bad', /not usable/]]) {
  v = C.view(st({ state: 'step_result', steps: [STEP({ status }), STEP({ zone: 2 })] }));
  check(re.test(v.text) && v.canRetry && v.canSkip && v.canNext && !v.canUse, 'variant ' + status);
}
v = C.view(st({ state: 'step_result', steps: [okStep, STEP({ zone: 2 })] }));
check(/Zone 1 is on CT 1\. Clamp 8\.20 A, rise 120 mV, full scale A per V RMS 30\.00 -> 31\.50\./.test(v.text) &&
  v.canRetry && v.canNext && v.nextLabel === 'Next', 'step_result text, Retry/Next');
v = C.view(st({ state: 'step_result', step: 1, steps: [okStep, Object.assign({}, okStep, { zone: 2 })] }));
check(v.nextLabel === 'Review', 'last step offers Review');

const review = [
  { ch: 0, map_old: 0, map_new: 0, a_fs_old: 30, a_fs_new: 31.5, zero_old: 1.5, zero_new: 1.6, change_pct: 5, write: true, zones: 'Top', relays: 'Relay0 (K3/J8)' },
  { ch: 1, map_old: -1, map_new: 1, a_fs_old: null, a_fs_new: 29, zero_old: null, zero_new: 1.2, change_pct: null, write: false, zones: 'Mid', relays: 'Relay1 (K5/J11)' },
];
const reviewSt = st({ state: 'review', review, unheated: [{ zone: 3, why: 'no relay' }],
  steps: [okStep, STEP({ zone: 2, status: 'skipped', relay_label: 'Relay1 (K5/J11)' })] });
v = C.view(reviewSt);
check(v.showTable && v.canConfirm && !v.blocked && v.skipped.length === 1 && v.unheated.length === 1, 'review: write enabled, skipped and unheated lists');
v = C.view(Object.assign({}, reviewSt, { blocked: true, block_reason: 'Zone 3 has no CT.' }));
check(v.blocked && !v.canConfirm && v.blockReason === 'Zone 3 has no CT.', 'review blocked: Write disabled');
for (const s of ['settling', 'commit_ready', 'committing']) {
  v = C.view(st({ state: s }));
  check(/Heat is off\. Writing\.\.\./.test(v.text), s + ' shows writing');
}
v = C.view(st({ state: 'done', warnings: ['Zones 2 moved CT: run step 9 again'] }));
check(/CT setup written\. Next: run step 9 CT mapping verification\./.test(v.text) && !v.active, 'done text');
v = C.view(st({ state: 'failed', reason: 'The safety processor rejected the values (x). Nothing was changed.' }));
check(/rejected the values/.test(v.text) && /Heat is off\./.test(v.text) && v.canStart, 'failed text + restart');
v = C.view(st({ state: 'cancelled', reason: 'cancelled by operator' }));
check(/cancelled/.test(v.text) && /Heat is off\./.test(v.text) && v.canStart, 'cancelled text');

/* ---- mount with a fake DOM ---- */
function fakeEl() {
  const kids = {};
  const sel = ['.cc-text', '.cc-msg', '.cc-live', '.cc-amps', '.cc-start', '.cc-heat', '.cc-use', '.cc-retry', '.cc-next',
    '.cc-skip', '.cc-stop', '.cc-confirm', '.cc-cancel', '.cc-table', '.cc-steps', '.cc-notes'];
  return {
    set innerHTML(h) { this._h = h; for (const c of sel) kids[c] = { textContent: '', innerHTML: '', disabled: false, hidden: false, value: '' }; },
    get innerHTML() { return this._h; },
    querySelector(c) { return kids[c]; },
    kids,
  };
}
const calls = [];
let server = { mode: 'channel', state: 'idle' };
function fetchFn(url, o) {
  calls.push((o && o.method ? 'POST ' : 'GET ') + url + (o && o.body ? ' ' + o.body : '') + (o && o.keepalive ? ' keepalive' : ''));
  if (o && o.method === 'POST' && /cs_start/.test(o.body) && server.state === 'idle') server = st({ state: 'zero' });
  if (o && o.method === 'POST') return Promise.resolve({ json: () => Promise.resolve({ ok: true, token: 77 }) });
  return Promise.resolve({ json: () => Promise.resolve(server) });
}
const POST = '/api/safety/commissioning/ct_guided_cal';
(async () => {
  const el = fakeEl();
  let tick = null, cleared = 0, blocked = 'Stage & commit the CT settings above first.';
  const h = C.mount(el, { fetchFn, startBlocked: () => blocked, confirmFn: () => Promise.resolve(true),
    setTimer: (f) => { tick = f; return 1; }, clearTimer: () => { cleared++; } });
  await h.poll();
  check(el.kids['.cc-start'].disabled && /Stage & commit the CT settings above first\./.test(el.kids['.cc-text'].textContent), 'Start disabled with stage-first text');
  check(/Advanced commissioning \(\/safety\/commissioning\)/.test(el.innerHTML), 'advanced commissioning link present');
  blocked = '';
  h.draw();
  check(!el.kids['.cc-start'].disabled, 'Start enabled once selects match committed values');
  await el.kids['.cc-start'].onclick();
  check(calls.includes('POST ' + POST + ' action=cs_start'), 'start posts cs_start');
  check(typeof tick === 'function', 'poll timer armed');

  server = st({ state: 'await_place' });
  await h.poll();
  check(/token=77$/.test(calls[calls.length - 1]), 'poll carries the run token');
  check(!el.kids['.cc-heat'].hidden && /Heat zone 1 now/.test(el.kids['.cc-heat'].textContent) && el.kids['.cc-start'].hidden, 'await_place buttons shown');
  await el.kids['.cc-heat'].onclick();
  check(calls.some((c) => /action=cs_heat$/.test(c)), 'heat posts cs_heat');
  await el.kids['.cc-skip'].onclick();
  check(calls.some((c) => /action=cs_skip$/.test(c)), 'skip posts cs_skip');

  /* amps posted on change, also while the zone is on */
  server = st({ state: 'energized', relays_on: true, on_left_s: 5 });
  await h.poll();
  check(el.kids['.cc-amps'].disabled === false && !el.kids['.cc-stop'].hidden, 'amps input and Stop enabled while on');
  el.kids['.cc-amps'].value = '';
  await el.kids['.cc-amps'].onchange();
  check(!calls.some((c) => /action=cs_amps/.test(c)), 'empty amps never posted');
  el.kids['.cc-amps'].value = '7.5';
  await el.kids['.cc-amps'].onchange();
  check(calls.some((c) => /action=cs_amps&amps=7\.5$/.test(c)), 'amps posted on change during energized');
  check(/Reading received: 7\.5 A/.test(el.kids['.cc-text'].textContent), 'reading-received confirmation shown');
  await el.kids['.cc-stop'].onclick();
  check(calls.filter((c) => /action=cs_cancel$/.test(c)).length === 1, 'Stop heat now posts cs_cancel');

  server = st({ state: 'await_amps', steps: [okStep, STEP({ zone: 2 })] });
  await h.poll();
  calls.length = 0;
  el.kids['.cc-amps'].value = '8.1';
  await el.kids['.cc-use'].onclick();
  check(calls.some((c) => /action=cs_amps&amps=8\.1$/.test(c)), 'Use this reading posts cs_amps');
  await el.kids['.cc-retry'].onclick();
  check(calls.some((c) => /action=cs_retry&step=0$/.test(c)), 'Retry posts cs_retry with step index');

  server = st({ state: 'step_result', steps: [okStep, STEP({ zone: 2 })] });
  await h.poll();
  await el.kids['.cc-next'].onclick();
  check(calls.some((c) => /action=cs_next$/.test(c)), 'Next posts cs_next');

  /* review table and Write */
  server = reviewSt;
  await h.poll();
  const tbl = el.kids['.cc-table'].innerHTML;
  check(/30\.00 -> 31\.50/.test(tbl) && /\+5\.0%/.test(tbl) && /1\.5 -> 1\.6/.test(tbl) && /Top/.test(tbl) && /Relay0 \(K3\/J8\)/.test(tbl), 'review table old -> new');
  check(/Not heated: zone 3 \(no relay\)/.test(el.kids['.cc-notes'].textContent) && /Skipped: zone 2/.test(el.kids['.cc-notes'].textContent), 'unheated and skipped lists');
  check(!el.kids['.cc-confirm'].hidden && el.kids['.cc-confirm'].disabled === false, 'Write enabled when not blocked');
  calls.length = 0;
  await el.kids['.cc-steps'].onclick({ target: { getAttribute: (n) => (n === 'data-redo' ? '1' : null) } });
  check(calls.some((c) => /action=cs_retry&step=1$/.test(c)), 'Redo per step posts cs_retry');
  calls.length = 0;
  await el.kids['.cc-confirm'].onclick();
  check(calls.some((c) => /action=cs_confirm$/.test(c)), 'Write posts cs_confirm after the confirm prompt');
  /* declined prompt writes nothing */
  const savedPh = winListeners.pagehide;
  const el4 = fakeEl();
  const h4 = C.mount(el4, { fetchFn, confirmFn: () => Promise.resolve(false), setTimer: () => 1, clearTimer: () => {} });
  server = reviewSt; await h4.poll(); calls.length = 0;
  await el4.kids['.cc-confirm'].onclick();
  check(!calls.some((c) => /cs_confirm/.test(c)), 'declined confirm does not post cs_confirm');
  h4.stop();
  winListeners.pagehide = savedPh;
  /* blocked review */
  server = Object.assign({}, reviewSt, { blocked: true, block_reason: 'Zone 3 has no CT.' });
  await h.poll();
  check(el.kids['.cc-confirm'].disabled === true && /Zone 3 has no CT\./.test(el.kids['.cc-text'].textContent), 'Write disabled while blocked, reason shown');

  /* terminal states */
  server = st({ state: 'done', warnings: ['Zones 2 moved CT: run step 9 again'] });
  await h.poll();
  check(/Next: run step 9/.test(el.kids['.cc-text'].textContent) && /moved CT/.test(el.kids['.cc-notes'].textContent), 'done shows text and warnings');

  /* pagehide keepalive cancel while active */
  server = st({ state: 'energized', relays_on: true });
  await h.poll();
  check(typeof winListeners.pagehide === 'function', 'pagehide handler registered');
  calls.length = 0;
  winListeners.pagehide();
  check(calls.length === 1 && /action=cs_cancel keepalive$/.test(calls[0]), 'pagehide sends keepalive cs_cancel');
  check(typeof winListeners.visibilitychange === 'undefined', 'no visibilitychange cancel');

  /* teardown: timer cleared, pagehide removed, active run cancelled */
  calls.length = 0;
  const before = cleared;
  h.stop();
  check(cleared === before + 1 && winListeners.pagehide === undefined, 'stop clears the poll timer and the pagehide listener');
  check(calls.some((c) => /action=cs_cancel$/.test(c)), 'stop cancels a running setup');

  /* hidden page withholds the token */
  let vis = 'visible';
  sandbox.document = {}; sandbox.document.__defineGetter__('visibilityState', () => vis);
  const el5 = fakeEl(); const urls = [];
  server = st({ state: 'await_place' });
  const h5 = C.mount(el5, { fetchFn: (u, o) => { urls.push(u); return fetchFn(u, o); }, setTimer: () => 1, clearTimer: () => {} });
  await el5.kids['.cc-start'].onclick();
  urls.length = 0; vis = 'hidden';
  await h5.poll();
  check(urls.length === 1 && !/token/.test(urls[0]), 'hidden page withholds the token');
  vis = 'visible'; urls.length = 0;
  await h5.poll();
  check(/token=77/.test(urls[0]), 'token resumes when visible');
  h5.stop();

  /* refusal text surfaced */
  const el6 = fakeEl();
  const h6 = C.mount(el6, { fetchFn: (u, o) => (o && o.method === 'POST'
    ? Promise.resolve({ json: () => Promise.resolve({ ok: false, error: 'a firing profile is running' }) })
    : Promise.resolve({ json: () => Promise.resolve({ mode: 'channel', state: 'idle' }) })), setTimer: () => 1, clearTimer: () => {} });
  await el6.kids['.cc-start'].onclick();
  check(/Refused: a firing profile is running/.test(el6.kids['.cc-msg'].textContent), 'refusal error text shown');
  h6.stop();

  console.log('test_ct_commission_ui: ' + passed + ' checks passed');
})().catch((e) => { console.error('ASSERTION FAILED: ' + (e && e.stack || e)); process.exit(1); });

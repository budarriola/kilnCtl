/* Node-only test for the CT setup widget (kcCtCommission in commissioning_shared.js): texts and buttons per
 * state from fake GET JSON, review table, Save and continue (one button: save reading, next step, write on the
 * last step), Repeat, Cancel, Save and continue disabled while blocked, amps posted on change (also while the zone is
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

const STEP = (over) => Object.assign({ zone: 1, zone_name: 'Top', relay: 0, relay_label: 'Relay 1 (K3/J8)', status: 'pending',
  ch: -1, rise_mv: [0, 0, 0], i_ref_a: null, a_fs: null, a_fs_old: null, note: '' }, over);
function st(over) {
  return Object.assign({ mode: 'commission', state: 'idle', reason: '', fail_kind: '', step: 0, step_count: 2, relays_on: false,
    on_left_s: 0, wait_left_s: 0, topology: 'per_zone', fitted_mask: 7, zero_mv: [1650, 1651, 1652], live_mv: [1650, 1700, 1652],
    live_a: [0, 0, 0], steps: [STEP({}), STEP({ zone: 2, zone_name: 'Mid', relay: 1, relay_label: 'Relay 2 (K5/J11)' })],
    unheated: [], review: [], zone_ct_new: [0, 1, 2, 3], blocked: false, block_reason: '', warnings: [] }, over);
}

/* ---- pure view per state ---- */
let v = C.view({ ok: true, mode: 'channel', state: 'idle' });
check(v.canStart && !v.active && /clamp meter/.test(v.text) && /ONE single wire/.test(v.text) && /about 12 seconds/.test(v.text) && /Do not open the electrical box/.test(v.text) && /ask an electrician/.test(v.text), 'no sensor setup run: plain intro with Start, the one-wire rule and the danger note');
v = C.view(st({ state: 'zero' }));
check(v.active && v.canCancel && /do not put your clamp meter on a wire yet/.test(v.text) && /all heaters are off/.test(v.text) && v.liveRows && !v.canHeat, 'zero state');
v = C.view(st({ state: 'await_place' }));
check(v.canHeat && v.canSkip && v.canCancel && !v.canStart, 'await_place buttons');
check(/Step 1 of 2/.test(v.text) && /zone 1 \(Top\)/.test(v.text) && /Relay 1 \(K3\/J8\)/.test(v.text), 'await_place names step, zone, relay');
check(/ONE single wire leaving contactor K3\/J8/.test(v.text) && /HOLD\/MAX/.test(v.text) && /Heat zone 1 \(Top\) now/.test(v.text) && /not the whole cable/.test(v.text) && /about 12 seconds and then switches off by itself/.test(v.text) && /Skip this heater/.test(v.text), 'await_place clamp text');
v = C.view(st({ state: 'sampling_off' }));
check(v.canAmps && v.canStop && !v.canHeat, 'sampling_off: amps optional, stop heat available');
v = C.view(st({ state: 'energized', relays_on: true, on_left_s: 7 }));
check(/Zone 1 \(Top\) is ON: 7 s left, then it switches off by itself\./.test(v.text) && /read the number \(amps\) on your clamp meter now/.test(v.text) && v.canAmps && v.canStop, 'energized countdown text + stop');
v = C.view(st({ state: 'sampling_on', relays_on: true, on_left_s: 2 }));
check(/2 s left/.test(v.text) && v.canAmps && v.canStop, 'sampling_on');
const okStep = STEP({ status: 'ok', ch: 1, rise_mv: [3, 120, 4], i_ref_a: 8.2, a_fs: 31.5, a_fs_old: 30 });
v = C.view(st({ state: 'await_amps', steps: [okStep, STEP({ zone: 2 })] }));
check(/The heater is off\. The kiln's current sensor noticed the current\./.test(v.text) && /the number your clamp meter showed while zone 1 \(Top\) was on \(in amps\), then press Save and continue/.test(v.text) &&
  /Save and continue then moves on to the next heater\./.test(v.text) && !/\bCT\b|mV|A_fs|zero offset|rise/.test(v.text) && /CT 1/.test(v.tech.join(' ')) && /rise 120 mV/.test(v.tech.join(' ')) &&
  v.canSave && v.saveKind === 'amps' && v.canRetry && v.canCancel && v.canAmps && !v.canStop, 'await_amps question, not the last step');
for (const [status, re] of [['no_ct', /did not notice any current/], ['ambiguous', /More than one of the kiln's current sensors/], ['bad', /could not use the measurement/]]) {
  v = C.view(st({ state: 'step_result', steps: [STEP({ status }), STEP({ zone: 2 })] }));
  check(re.test(v.text) && /Repeat/.test(v.text) && !/\bCT\b/.test(v.text) && v.canRetry && v.canSkip &&
    v.canSave === (status === 'no_ct') && v.saveKind === (status === 'no_ct' ? 'next' : ''), 'variant ' + status + ': continue only for no_ct');
  v = C.view(st({ state: 'await_amps', steps: [STEP({ status }), STEP({ zone: 2 })] }));
  check(v.canRetry && !v.canSkip && !v.canSave, 'await_amps variant ' + status + ': Repeat only (no Skip, no Save and continue)');
}
v = C.view(st({ state: 'step_result', steps: [okStep, STEP({ zone: 2 })] }));
check(/from the 8\.20 A you typed/.test(v.text) && !/\bCT\b|mV|A_fs|full scale/.test(v.text) && /A_fs 30\.00 -> 31\.50/.test(v.tech.join(' ')) &&
  /type the right one\. Then press Save and continue/.test(v.text) && v.canRetry && v.canSave && v.saveKind === 'amps' && !v.lastStep, 'step_result text, Repeat / Save and continue');
v = C.view(st({ state: 'step_result', step: 1, steps: [okStep, Object.assign({}, okStep, { zone: 2 })] }));
check(v.lastStep && /This is the last heater: Save and continue then shows what will be saved and asks you to confirm before anything is written\./.test(v.text), 'last step says Save and continue confirms then writes');
v = C.view(st({ state: 'await_amps', step: 1, steps: [okStep, Object.assign({}, okStep, { zone: 2 })] }));
check(v.lastStep && /last heater: Save and continue then shows/.test(v.text), 'last step await_amps says it writes');

const review = [
  { ch: 0, map_old: 0, map_new: 0, a_fs_old: 30, a_fs_new: 31.5, zero_old: 1.5, zero_new: 1.6, change_pct: 5, write: true, zones: 'Top', relays: 'Relay 1 (K3/J8)' },
  { ch: 1, map_old: -1, map_new: 1, a_fs_old: null, a_fs_new: 29, zero_old: null, zero_new: 1.2, change_pct: null, write: false, zones: 'Mid', relays: 'Relay 2 (K5/J11)' },
];
const reviewSt = st({ state: 'review', review, unheated: [{ zone: 3, zone_name: 'Bottom', why: 'no relay' }],
  steps: [okStep, STEP({ zone: 2, status: 'skipped', relay_label: 'Relay 2 (K5/J11)' })] });
v = C.view(reviewSt);
check(v.showTable && v.canSave && v.saveKind === 'write' && !v.blocked && v.skipped.length === 1 && v.unheated.length === 1 &&
  /only then are the values saved in the safety processor/.test(v.text), 'review: write enabled, skipped and unheated lists');
v = C.view(Object.assign({}, reviewSt, { blocked: true, block_reason: 'Zone 3 has no CT.' }));
check(v.blocked && !v.canSave && v.blockReason === 'Zone 3 has no CT.', 'review blocked: Save and continue disabled');
for (const s of ['settling', 'commit_ready', 'committing']) {
  v = C.view(st({ state: s }));
  check(/Saving\. All heaters are off\./.test(v.text), s + ' shows saving');
}
v = C.view(st({ state: 'done', warnings: ['Zones 2 moved CT: Verify CT mapping again'] }));
check(/The sensor setup is saved\. Next: use the section below, "Check which sensor reads which zone"\./.test(v.text) && !v.active, 'done text');
v = C.view(st({ state: 'failed', fail_kind: 'rejected', reason: 'The safety processor rejected the values (x). Nothing was changed.' }));
check(/were not accepted, so they were not saved/.test(v.text) && /All heaters are off\./.test(v.text) && !/RP2040/.test(v.text) && /Reason from the kiln: The safety processor rejected/.test(v.text) && /rejected the values/.test(v.tech.join(' ')) && v.canStart, 'failed text + restart, the reason is shown');
v = C.view(st({ state: 'failed', fail_kind: 'unconfirmed', reason: 'x' }));
check(/could not confirm that the values were saved/.test(v.text) && v.canStart, 'failed unconfirmed text');
v = C.view(st({ state: 'failed', reason: 'no valid CT readings' }));
check(/stopped and nothing was saved/.test(v.text) && /Reason from the kiln: no valid CT readings/.test(v.text) && /no valid CT readings/.test(v.tech.join(' ')), 'failed: plain sentence, then why');
v = C.view(st({ state: 'made_up' }));
check(!/All heaters are off/.test(v.text) && /switch the kiln off at the breaker/.test(v.text), 'an unknown state never claims that the heaters are off');
v = C.view(st({ state: 'cancelled', reason: 'no answer in time; nothing was saved' }));
check(/Reason from the kiln: no answer in time/.test(v.text), 'cancelled by the kiln: why is shown');
v = C.view(st({ state: 'cancelled', reason: 'cancelled; nothing was saved' }));
check(/was cancelled and nothing was saved/.test(v.text) && /All heaters are off\./.test(v.text) && !/Reason from/.test(v.text) && v.canStart, 'cancelled text');

/* ---- mount with a fake DOM ---- */
function fakeEl() {
  const kids = {};
  const sel = ['.cc-text', '.cc-msg', '.cc-live', '.cc-amps', '.cc-amps-wrap', '.cc-start', '.cc-heat', '.cc-save', '.cc-retry',
    '.cc-skip', '.cc-keep', '.cc-cancel', '.cc-table', '.cc-steps', '.cc-notes', '.cc-techbody'];
  return {
    set innerHTML(h) { this._h = h; for (const c of sel) kids[c] = { textContent: '', innerHTML: '', disabled: false, hidden: false, value: '', style: {} }; },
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
  const h = C.mount(el, { fetchFn, startBlocked: () => blocked, confirmFn: () => Promise.resolve(true), sleepFn: () => Promise.resolve(), applyWaitMs: 50,
    setTimer: (f) => { tick = f; return 1; }, clearTimer: () => { cleared++; } });
  await h.poll();
  check(el.kids['.cc-start'].disabled && /Stage & commit the CT settings above first\./.test(el.kids['.cc-text'].textContent), 'Start disabled with stage-first text');
  check(/Advanced commissioning \(\/safety\/commissioning\)/.test(el.innerHTML), 'advanced commissioning link present');
  check(/<details class="cc-tech"><summary[^>]*>Technical details<\/summary>/.test(el.innerHTML) && !/<details[^>]* open/.test(el.innerHTML), 'Technical details part is there and closed');
  check(/>Save and continue</.test(el.innerHTML) && />Repeat</.test(el.innerHTML) && />Cancel</.test(el.innerHTML) &&
    !/cc-use|cc-next|cc-confirm|cc-stop|>Write<|>Next<|Save reading/.test(el.innerHTML), 'CT steps offer Save and continue, Repeat, Cancel; no separate Write/Next/Save reading');
  blocked = '';
  h.draw();
  check(!el.kids['.cc-start'].disabled, 'Start enabled once selects match committed values');
  await el.kids['.cc-start'].onclick();
  check(calls.includes('POST ' + POST + ' action=cs_start'), 'start posts cs_start');
  check(typeof tick === 'function', 'poll timer armed');

  server = st({ state: 'await_place' });
  await h.poll();
  check(/token=77$/.test(calls[calls.length - 1]), 'poll carries the run token');
  check(!el.kids['.cc-heat'].hidden && /Heat zone 1 \(Top\) now/.test(el.kids['.cc-heat'].textContent) && el.kids['.cc-start'].hidden, 'await_place buttons shown');
  await el.kids['.cc-heat'].onclick();
  check(calls.some((c) => /action=cs_heat&token=77$/.test(c)), 'heat posts cs_heat');
  await el.kids['.cc-skip'].onclick();
  check(calls.some((c) => /action=cs_skip&token=77$/.test(c)), 'skip posts cs_skip');

  /* amps posted on change, also while the zone is on */
  server = st({ state: 'energized', relays_on: true, on_left_s: 5 });
  await h.poll();
  check(el.kids['.cc-amps'].disabled === false && el.kids['.cc-amps-wrap'].style.display === '' && !el.kids['.cc-cancel'].hidden && !el.kids['.cc-cancel'].disabled &&
    el.kids['.cc-cancel'].textContent === 'Cancel and switch heater off', 'amps input and Cancel (heater off) enabled while on');
  el.kids['.cc-amps'].value = '';
  await el.kids['.cc-amps'].onchange();
  check(!calls.some((c) => /action=cs_amps/.test(c)), 'empty amps never posted');
  el.kids['.cc-amps'].value = '7.5';
  await el.kids['.cc-amps'].onchange();
  check(calls.some((c) => /action=cs_amps&amps=7\.5&token=77$/.test(c)), 'amps posted on change during energized');
  check(/Your number was received: 7\.5 A/.test(el.kids['.cc-text'].textContent), 'reading-received confirmation shown');
  /* WIZ2-R2 L7: Enter comes before the change event that judges a typed comma: "12,345" typed (12.345 or 12345) is never sent */
  calls.length = 0;
  el.kids['.cc-amps'].getAttribute = (k) => (k === 'data-kc-comma' ? '1' : null);
  el.kids['.cc-amps'].value = '12.345';
  await el.kids['.cc-amps'].onkeydown({ key: 'Enter', preventDefault() {} });
  check(!calls.some((c) => /action=cs_amps/.test(c)) && /read two ways/.test(el.kids['.cc-text'].textContent + el.kids['.cc-msg'].textContent), 'Enter on an ambiguous typed comma sends nothing and says why');
  el.kids['.cc-amps'].value = '12,5'.replace(',', '.');
  await el.kids['.cc-amps'].onkeydown({ key: 'Enter', preventDefault() {} });
  check(calls.some((c) => /action=cs_amps&amps=12\.5&token=77$/.test(c)), 'Enter on a clear typed comma (12,5 = 12.5) is sent');
  el.kids['.cc-amps'].getAttribute = null;
  await el.kids['.cc-cancel'].onclick();
  check(calls.filter((c) => /action=cs_cancel&token=77$/.test(c)).length === 1, 'Cancel (heater off) posts cs_cancel');

  server = st({ state: 'await_amps', steps: [okStep, STEP({ zone: 2 })] });
  await h.poll();
  calls.length = 0;
  el.kids['.cc-amps'].value = '8.1';
  check(el.kids['.cc-cancel'].textContent === 'Cancel', 'Cancel label without heat');
  await el.kids['.cc-save'].onclick();
  check(calls.some((c) => /action=cs_amps&amps=8\.1&token=77$/.test(c)), 'Save and continue posts the reading (cs_amps)');
  check(!calls.some((c) => /cs_next/.test(c)), 'no cs_next while the firmware has not computed a usable result');
  await el.kids['.cc-retry'].onclick();
  check(calls.some((c) => /action=cs_retry&step=0&token=77$/.test(c)), 'Repeat posts cs_retry with step index');

  server = st({ state: 'step_result', steps: [okStep, STEP({ zone: 2 })] });
  await h.poll();
  calls.length = 0;
  await el.kids['.cc-save'].onclick();
  check(calls.some((c) => /action=cs_next&token=77$/.test(c)) && !calls.some((c) => /cs_amps/.test(c)),
    'Save and continue on an unchanged result posts only cs_next');
  server = st({ state: 'step_result', steps: [STEP({ status: 'no_ct' }), STEP({ zone: 2 })] });
  await h.poll();
  calls.length = 0;
  await el.kids['.cc-save'].onclick();
  check(calls.some((c) => /action=cs_next&token=77$/.test(c)) && !calls.some((c) => /cs_amps/.test(c)), 'no_ct: Save and continue moves on');

  /* review table and Write */
  server = reviewSt;
  await h.poll();
  const tbl = el.kids['.cc-table'].innerHTML;
  check(/\+5\.0 %/.test(tbl) && /Top/.test(tbl) && /Relay 1 \(K3\/J8\)/.test(tbl) && !/mV|A_fs|30\.00/.test(tbl), 'review table is plain');
  const tech = el.kids['.cc-techbody'].innerHTML;
  check(/30\.00 -> 31\.50/.test(tech) && /\+5\.0%/.test(tech) && /1\.5 -> 1\.6/.test(tech), 'review old -> new values are in the details');
  check(/Not heated, because no relay is set for them: zone 3 \(Bottom\)/.test(el.kids['.cc-notes'].textContent) && /Skipped: zone 2/.test(el.kids['.cc-notes'].textContent), 'unheated and skipped lists');
  check(!el.kids['.cc-save'].hidden && el.kids['.cc-save'].disabled === false, 'Save and continue enabled in review when not blocked');
  calls.length = 0;
  await el.kids['.cc-steps'].onclick({ target: { getAttribute: (n) => (n === 'data-redo' ? '1' : null) } });
  check(calls.some((c) => /action=cs_retry&step=1&token=77$/.test(c)), 'Redo per step posts cs_retry');
  calls.length = 0;
  await el.kids['.cc-save'].onclick();
  check(calls.some((c) => /action=cs_confirm&token=77$/.test(c)), 'Save and continue in review posts cs_confirm after the confirm prompt');
  /* declined prompt writes nothing */
  const savedPh = winListeners.pagehide;
  const el4 = fakeEl();
  const h4 = C.mount(el4, { fetchFn, confirmFn: () => Promise.resolve(false), setTimer: () => 1, clearTimer: () => {} });
  server = reviewSt; await h4.poll(); calls.length = 0;
  await el4.kids['.cc-save'].onclick();
  check(!calls.some((c) => /cs_confirm/.test(c)), 'declined confirm does not post cs_confirm');
  h4.stop();
  winListeners.pagehide = savedPh;
  /* blocked review */
  server = Object.assign({}, reviewSt, { blocked: true, block_reason: 'Zone 3 has no CT.' });
  await h.poll();
  check(!el.kids['.cc-save'].hidden && el.kids['.cc-save'].disabled === true && /Saving is blocked/.test(el.kids['.cc-text'].textContent) && /Zone 3 has no CT\./.test(el.kids['.cc-techbody'].innerHTML),
    'Save and continue shown but disabled while blocked, plain reason, board text in the details');

  /* terminal states */
  server = st({ state: 'done', warnings: ['Zones 2 moved CT: Verify CT mapping again'] });
  await h.poll();
  check(/Check which sensor reads which zone/.test(el.kids['.cc-text'].textContent) && /left a note/.test(el.kids['.cc-notes'].textContent) && /moved CT/.test(el.kids['.cc-techbody'].innerHTML), 'done shows text, plain note line, board warnings in the details');

  /* pagehide keepalive cancel while the heat is on (token held by this page) */
  server = { mode: 'channel', state: 'idle' };
  await h.poll();
  await el.kids['.cc-start'].onclick();
  server = st({ state: 'energized', relays_on: true });
  await h.poll();
  check(typeof winListeners.pagehide === 'function', 'pagehide handler registered');
  calls.length = 0;
  winListeners.pagehide();
  check(calls.length === 1 && /action=cs_cancel&token=77 keepalive$/.test(calls[0]), 'pagehide sends keepalive cs_cancel');
  check(typeof winListeners.visibilitychange === 'undefined', 'no visibilitychange cancel');

  /* teardown: timer cleared, pagehide removed; detaching never cancels (Refresh/re-render adopts the run) */
  calls.length = 0;
  const before = cleared;
  h.stop();
  check(cleared === before + 1 && winListeners.pagehide === undefined, 'stop clears the poll timer and the pagehide listener');
  check(!calls.some((c) => /cs_cancel/.test(c)), 'stop does not cancel a running setup');

  /* hidden page withholds the token */
  let vis = 'visible';
  sandbox.document = {}; sandbox.document.__defineGetter__('visibilityState', () => vis);
  const el5 = fakeEl(); const urls = [];
  server = st({ state: 'await_place' });
  const h5 = C.mount(el5, { fetchFn: (u, o) => { urls.push(u); return fetchFn(u, o); }, setTimer: () => 1, clearTimer: () => {} });
  await el5.kids['.cc-start'].onclick();
  urls.length = 0; vis = 'hidden';
  await h5.poll();
  check(urls.length === 1 && /token=77/.test(urls[0]), 'hidden page with the relays off keeps sending the token');
  server = st({ state: 'energized', relays_on: true });
  vis = 'visible'; await h5.poll(); urls.length = 0; vis = 'hidden';
  await h5.poll();
  check(urls.length === 1 && !/token/.test(urls[0]), 'hidden page with the relays on withholds the token');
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
  check(/The kiln did not accept that: a firing profile is running/.test(el6.kids['.cc-msg'].textContent) && /Refused: a firing profile is running/.test(el6.kids['.cc-techbody'].innerHTML), 'refusal: plain sentence with the reason, board text in the details');
  h6.stop();


  /* ---- firmware-shaped fake: token check, state gates, provisional amps, own flag (FX-C) ---- */
  function makeFw() {
    const fw = { run: false, state: 'idle', token: 5, step: 0, pending: null, relays: false, waitLeft: 0, posts: [], gets: [], log: [], steps: [
      STEP({}), STEP({ zone: 2, zone_name: 'Mid', relay: 1, relay_label: 'Relay 2 (K5/J11)' })] };
    fw.snapshot = (tok) => {
      const s = st({ state: fw.state, step: fw.step, relays_on: fw.relays, steps: fw.steps, wait_left_s: fw.waitLeft,
        amps_pending: fw.pending, on_left_s: fw.relays ? 6 : 0 });
      s.own = fw.run && tok === fw.token;
      if (fw.state === 'review') s.review = review;
      return s;
    };
    fw.fetch = (url, o) => {
      if (o && o.method === 'POST') {
        const f = {}; String(o.body).split('&').forEach((kv) => { const i = kv.indexOf('='); f[kv.slice(0, i)] = decodeURIComponent(kv.slice(i + 1)); });
        fw.posts.push(f); fw.log.push('POST ' + f.action);
        const refuse = (e) => Promise.resolve({ json: () => Promise.resolve({ ok: false, error: e }) });
        const ok = (x) => Promise.resolve({ json: () => Promise.resolve(Object.assign({ ok: true }, x)) });
        if (f.action === 'cs_start') {
          if (fw.run) return refuse('A CT setup is already running');
          fw.run = true; fw.state = 'await_place'; fw.step = 0; fw.pending = null; return ok({ token: fw.token });
        }
        if (!fw.run || Number(f.token) !== fw.token) return refuse('This CT setup belongs to another page');
        const a = f.action;
        if (a !== 'cs_cancel' && fw.queued) return refuse('the previous action is still being applied; try again');
        /* like ct_commission_http.c: the gate is checked now, the effect lands on the task's next tick */
        const okq = (x, fn) => { fw.queued = fn; return ok(x); };
        if (a === 'cs_heat' && fw.state === 'await_place') return okq({}, () => { fw.state = 'energized'; fw.relays = true; });
        if (a === 'cs_amps' && (fw.state === 'energized' || fw.state === 'sampling_on' || fw.state === 'sampling_off')) return okq({}, () => { fw.pending = Number(f.amps); });
        if (a === 'cs_amps' && (fw.state === 'await_amps' || fw.state === 'step_result')) {
          return okq({}, () => {
            fw.steps[fw.step] = STEP(Object.assign({}, fw.steps[fw.step], { status: fw.bad ? 'bad' : 'ok', ch: 1, rise_mv: [0, 100, 0], i_ref_a: Number(f.amps), a_fs: 30 + Number(f.amps) }));
            fw.state = 'step_result';
          });
        }
        if (a === 'cs_next' && fw.state === 'step_result') return okq({}, () => { if (fw.step + 1 < fw.steps.length) { fw.step++; fw.pending = null; fw.state = 'await_place'; } else fw.state = 'review'; });
        if (a === 'cs_confirm' && fw.state === 'review') return okq({}, () => { fw.state = 'done'; fw.run = false; });
        if (a === 'cs_cancel') { fw.state = 'cancelled'; fw.run = false; fw.relays = false; return ok({}); }
        return refuse('Not allowed in state ' + fw.state);
      }
      fw.gets.push(url); fw.log.push('GET');
      if (fw.queued && fw.holdGets > 0) fw.holdGets--;
      else if (fw.queued) { const q = fw.queued; fw.queued = null; q(); }
      const m = /token=(\d+)/.exec(url);
      return Promise.resolve({ json: () => Promise.resolve(fw.snapshot(m ? Number(m[1]) : null)) });
    };
    fw.heatDone = () => { fw.relays = false; fw.state = 'await_amps'; };
    return fw;
  }
  function memStore() { const d = {}; return { getItem: (k) => (k in d ? d[k] : null), setItem: (k, v) => { d[k] = String(v); }, removeItem: (k) => { delete d[k]; }, d }; }
  const noTimer = { setTimer: () => 1, clearTimer: () => {}, sleepFn: () => Promise.resolve(), applyWaitMs: 300 };

  /* P1/P2: amps box lifecycle, Save and continue chains reading -> next step -> write on the last step, Enter, correction */
  {
    const fw = makeFw(); const store = memStore(); const e = fakeEl(); const prompts = [];
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: store, confirmFn: (t) => { prompts.push(t); return Promise.resolve(true); } }, noTimer));
    await m.poll();
    await e.kids['.cc-start'].onclick();
    check(e.kids['.cc-amps'].value === '' && e.kids['.cc-amps'].disabled && e.kids['.cc-amps-wrap'].style.display === 'none', 'amps box empty and not shown at await_place');
    await e.kids['.cc-heat'].onclick();
    check(/you will be asked to confirm it when the heater is off\./.test(e.kids['.cc-text'].textContent), 'heat text tells the operator to type now');
    e.kids['.cc-amps'].value = '7.5';
    await e.kids['.cc-amps'].onchange();
    check(fw.pending === 7.5 && fw.state === 'energized', 'amps typed during heat are only provisional (firmware kept it as pending)');
    fw.heatDone(); await m.poll();
    check(e.kids['.cc-amps'].value === '7.5' && !e.kids['.cc-save'].hidden && !e.kids['.cc-retry'].hidden, 'await_amps pre-fills the box from amps_pending, Save and continue shown');
    check(e.kids['.cc-skip'].hidden, 'no Skip in await_amps');
    await e.kids['.cc-save'].onclick();
    check(fw.steps[0].i_ref_a === 7.5 && fw.step === 1 && fw.state === 'await_place', 'Save and continue saves the reading (even unchanged) and moves to the next step');
    check(e.kids['.cc-amps'].value === '', 'a new step starts with an empty amps box');
    await e.kids['.cc-heat'].onclick(); fw.heatDone(); await m.poll();
    check(e.kids['.cc-amps'].value === '', 'await_amps without a provisional reading stays empty (no stale value)');
    await e.kids['.cc-save'].onclick();
    check(!fw.posts.some((p) => p.action === 'cs_amps' && p.amps === '') && fw.state === 'await_amps' &&
      /Type the number your clamp meter showed, in amps/.test(e.kids['.cc-msg'].textContent), 'empty box is never posted, nothing advances');
    e.kids['.cc-amps'].value = '8';
    await e.kids['.cc-amps'].onkeydown({ key: 'Enter', preventDefault() {} });
    check(fw.steps[1].i_ref_a === 8 && fw.state === 'step_result', 'Enter only saves the reading; it does not advance or write');
    e.kids['.cc-amps'].value = '9';
    fw.posts.length = 0;
    await e.kids['.cc-save'].onclick();
    const acts = fw.posts.map((p) => p.action).join(',');
    check(fw.steps[1].i_ref_a === 9 && acts === 'cs_amps,cs_next,cs_confirm' && fw.state === 'done',
      'last step: a corrected reading is saved, then the review is written in one press (got ' + acts + ')');
    check(prompts.length === 1 && /RP2040\) FLASH -- CT gain and zero calibration/.test(prompts[0]) && /permanent memory/.test(prompts[0]), 'the write still asks the RP2040 flash confirm first');
    m.stop();
  }
  /* declining the write prompt leaves the run in review with Save and continue to try again */
  {
    const fw = makeFw(); const e = fakeEl();
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: memStore(), confirmFn: () => Promise.resolve(false) }, noTimer));
    await m.poll(); await e.kids['.cc-start'].onclick();
    fw.step = 1; fw.state = 'step_result';
    fw.steps[1] = STEP(Object.assign({}, fw.steps[1], { status: 'ok', ch: 1, i_ref_a: 5, a_fs: 35 }));
    await m.poll();
    check(e.kids['.cc-amps'].value === '5', 'step_result box shows the saved reading');
    fw.posts.length = 0; fw.holdGets = 2; /* the task takes a few polls to apply cs_next */
    await e.kids['.cc-save'].onclick();
    check(fw.posts.map((p) => p.action).join(',') === 'cs_next' && fw.state === 'review', 'unchanged reading: only cs_next, then the prompt');
    check(/Nothing was written\./.test(e.kids['.cc-msg'].textContent) && !e.kids['.cc-save'].hidden && !e.kids['.cc-save'].disabled,
      'declined: nothing written, Save and continue offered again');
    m.stop();
  }
  /* an unusable reading stops at the result with Repeat and Skip; nothing advances */
  {
    const fw = makeFw(); const e = fakeEl();
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: memStore() }, noTimer));
    await m.poll(); await e.kids['.cc-start'].onclick(); await e.kids['.cc-heat'].onclick(); fw.heatDone(); await m.poll();
    fw.bad = true; e.kids['.cc-amps'].value = '3';
    fw.posts.length = 0;
    await e.kids['.cc-save'].onclick();
    check(fw.posts.map((p) => p.action).join(',') === 'cs_amps' && fw.state === 'step_result' && fw.step === 0,
      'bad result: no cs_next after the reading');
    check(!e.kids['.cc-retry'].hidden && !e.kids['.cc-skip'].hidden && e.kids['.cc-save'].hidden, 'bad result: Repeat and Skip, no Save and continue');
    m.stop();
  }
  /* kiln 2026-12-13: typing the reading and clicking Save and continue fires the box's change event and then the click;
   * the firmware queues one action at a time. One reading is posted, nothing is refused, and the flow moves on. */
  {
    const fw = makeFw(); const e = fakeEl();
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: memStore(), confirmFn: () => Promise.resolve(true) }, noTimer));
    await m.poll(); await e.kids['.cc-start'].onclick(); await e.kids['.cc-heat'].onclick(); fw.heatDone(); await m.poll();
    fw.posts.length = 0;
    e.kids['.cc-amps'].value = '6.4';
    const pc = e.kids['.cc-amps'].onchange();   /* not awaited: the click follows at once */
    const pk = e.kids['.cc-save'].onclick();
    await Promise.all([pc, pk]);
    const acts = fw.posts.map((p) => p.action).join(',');
    check(acts === 'cs_amps,cs_next' && fw.step === 1 && fw.state === 'await_place' && fw.steps[0].i_ref_a === 6.4,
      'change + click: one cs_amps, then cs_next once applied (got ' + acts + ')');
    check(!/did not accept/.test(e.kids['.cc-msg'].textContent), 'no "still being applied" refusal shown');
    /* the box's change posted 7 and the task has not applied it yet; the operator corrects to 7.2 and clicks: the
     * firmware refuses "still being applied", the page retries once the 7 has landed, and 7.2 wins */
    await e.kids['.cc-heat'].onclick(); fw.heatDone(); await m.poll();
    fw.posts.length = 0; fw.holdGets = 2;
    e.kids['.cc-amps'].value = '7';
    await e.kids['.cc-amps'].onchange();
    e.kids['.cc-amps'].value = '7.2';
    await e.kids['.cc-save'].onclick();
    const acts2 = fw.posts.map((p) => p.action + (p.amps ? '=' + p.amps : '')).join(',');
    check(/^cs_amps=7,(cs_amps=7\.2,){2,}cs_next,cs_confirm$/.test(acts2) && fw.steps[1].i_ref_a === 7.2 && fw.state === 'done',
      'busy refusal retried after the earlier reading landed; the corrected reading is kept (got ' + acts2 + ')');
    m.stop();
  }
  /* stale text never survives a step change, even outside await_place; pending pre-fills an untouched box */
  {
    const fw = makeFw(); const e = fakeEl();
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: memStore() }, noTimer));
    await m.poll(); await e.kids['.cc-start'].onclick(); await e.kids['.cc-heat'].onclick();
    fw.pending = 6; fw.heatDone(); await m.poll();
    check(e.kids['.cc-amps'].value === '6', 'untouched box is pre-filled from amps_pending');
    e.kids['.cc-amps'].value = '9';
    fw.step = 1; fw.pending = null; await m.poll();
    check(e.kids['.cc-amps'].value === '', 'step index change clears the box even in await_amps');
    m.stop();
  }

  /* P3/P4/P5: Refresh adopts the run, a foreign page is read-only and never cancels */
  {
    const fw = makeFw(); const store = memStore(); const e1 = fakeEl();
    const m1 = C.mount(e1, Object.assign({ fetchFn: fw.fetch, storage: store }, noTimer));
    await m1.poll(); await e1.kids['.cc-start'].onclick();
    check(m1.isActive() && store.d.kcCtSetupToken === '5', 'token kept in sessionStorage storage');
    fw.posts.length = 0;
    winListeners.pagehide(); m1.stop();
    check(!fw.posts.some((p) => p.action === 'cs_cancel') && fw.run, 'Refresh (stop + pagehide with the heat off) does not cancel the run');
    const e2 = fakeEl();
    const m2 = C.mount(e2, Object.assign({ fetchFn: fw.fetch, storage: store }, noTimer));
    await m2.poll();
    check(m2.isActive() && !e2.kids['.cc-heat'].hidden && e2.kids['.cc-start'].hidden, 'the re-mounted page adopts the run');
    await e2.kids['.cc-heat'].onclick();
    check(fw.state === 'energized', 'adopted page can act (token accepted)');
    m2.stop();
    /* heat ON and the page goes away: keepalive cancel carries the token */
    const e2b = fakeEl();
    const m2b = C.mount(e2b, Object.assign({ fetchFn: fw.fetch, storage: store }, noTimer));
    await m2b.poll(); fw.posts.length = 0;
    winListeners.pagehide();
    check(fw.posts.length === 1 && fw.posts[0].action === 'cs_cancel' && fw.posts[0].token === '5', 'pagehide with the heat on cancels, with the token');
    m2b.stop();
    /* a different tab (no stored token) while the run is active */
    fw.run = true; fw.state = 'await_place'; fw.relays = false;
    const e3 = fakeEl();
    const m3 = C.mount(e3, Object.assign({ fetchFn: fw.fetch, storage: memStore() }, noTimer));
    await m3.poll(); fw.posts.length = 0;
    check(/running in another tab or page\. Finish or cancel it there\./.test(e3.kids['.cc-text'].textContent), 'foreign page: read-only message');
    check(e3.kids['.cc-start'].hidden && e3.kids['.cc-heat'].hidden && e3.kids['.cc-skip'].hidden && e3.kids['.cc-cancel'].hidden &&
      e3.kids['.cc-save'].hidden && e3.kids['.cc-retry'].hidden && e3.kids['.cc-amps'].disabled, 'foreign page: no action buttons');
    winListeners.pagehide && winListeners.pagehide(); m3.stop();
    check(fw.posts.length === 0 && fw.run, 'foreign page never cancels (pagehide or stop)');
    check(fw.fetch('x', { method: 'POST', body: 'action=cs_cancel' }) && fw.run, 'firmware fake refuses a tokenless cancel');
  }

  /* P6: waits and the pre-confirm re-GET */
  {
    const fw = makeFw(); const e = fakeEl(); const prompts = [];
    const m = C.mount(e, Object.assign({ fetchFn: fw.fetch, storage: memStore(), confirmFn: (t) => { prompts.push(t); return Promise.resolve(true); } }, noTimer));
    await m.poll(); await e.kids['.cc-start'].onclick();
    fw.waitLeft = 41; await m.poll();
    check(/41 s left to answer; after that this setup cancels itself and nothing is saved\./.test(e.kids['.cc-text'].textContent) && /Keep this page open while the sensor setup runs/.test(e.kids['.cc-keep'].textContent), 'wait countdown and keep-open text');
    fw.state = 'review'; fw.run = true; await m.poll();
    fw.log.length = 0;
    await e.kids['.cc-save'].onclick();
    check(fw.log.indexOf('GET') >= 0 && fw.log.indexOf('GET') < fw.log.indexOf('POST cs_confirm'), 're-GETs before cs_confirm');
    /* the write above ended the run and the page dropped its token: start a fresh run this page owns */
    fw.run = false; fw.state = 'idle'; await m.poll(); await e.kids['.cc-start'].onclick();
    fw.state = 'review'; fw.posts.length = 0;
    await m.poll();
    const origGet = fw.snapshot;
    fw.snapshot = (t) => Object.assign(origGet(t), { state: 'step_result' });
    await e.kids['.cc-save'].onclick();
    check(!fw.posts.some((p) => p.action === 'cs_confirm') && /list changed/.test(e.kids['.cc-msg'].textContent), 'no cs_confirm when the fresh GET is no longer review');
    m.stop();
  }

  /* P9: review shows mapping changes, confirm lines include them */
  {
    const rv = [Object.assign({}, review[0], { map_old: -1, map_new: 0 })];
    const sv = C.view(st({ state: 'review', review: rv, zone_ct_old: [-1, 1, 2, -1], zone_ct_new: [0, 1, 2, -1] }));
    check(sv.zoneCtChanges.length === 1 && /zone 1: unset -> CT 0/.test(sv.zoneCtChanges[0]), 'zone CT old -> new change listed');
    const e = fakeEl(); const asked = [];
    const m = C.mount(e, Object.assign({ fetchFn: () => Promise.resolve({ json: () => Promise.resolve(st({ state: 'review', review: rv, zone_ct_old: [-1, 1, 2, -1], zone_ct_new: [0, 1, 2, -1] })) }),
      storage: memStore(), confirmFn: (t) => { asked.push(t); return Promise.resolve(false); } }, noTimer));
    await m.poll();
    check(!/unset|CT 0/.test(e.kids['.cc-table'].innerHTML) && /different current sensor than before/.test(e.kids['.cc-table'].innerHTML) &&
      /Zone CT channel changes: zone 1: unset -&gt; CT 0/.test(e.kids['.cc-techbody'].innerHTML), 'review table says it plainly, mapping old -> new is in the details');
    await e.kids['.cc-save'].onclick();
    check(asked.length === 1 && /mapping unset -> CT 0/.test(asked[0]) && /Zone CT channel, zone 1: unset -> CT 0/.test(asked[0]), 'confirm prompt lists the mapping changes');
    m.stop();
  }

  /* P11: Cancel disabled while writing */
  for (const s of ['settling', 'commit_ready']) {
    check(!C.view(st({ state: s })).canCancel && C.view(st({ state: s })).active, 'Cancel disabled in ' + s);
  }
  check(C.view(st({ state: 'review' })).canCancel, 'Cancel enabled in review');
  check(C.view(st({ state: 'energized' })).canStop && !C.view(st({ state: 'review' })).canStop, 'cancel-heat button only while the heat is on');

  console.log('test_ct_commission_ui: ' + passed + ' checks passed');
})().catch((e) => { console.error('ASSERTION FAILED: ' + (e && e.stack || e)); process.exit(1); });

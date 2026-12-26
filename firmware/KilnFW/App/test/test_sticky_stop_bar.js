/* The sticky STOP FIRING bar: the REAL app.js buildStopBar, setStopOrAckState, pollHeartbeat, kcExecPost and fetch wrapper (401 -> login -> retry)
 * against a fake board. A stop the operator confirmed is always sent (POST /api/profile_exec/stop, in every phase and for every role); it is held
 * back only on positive evidence in the last good status that a DIFFERENT run is active. An unknown state (failed reads, nothing read yet,
 * older firmware) means send. The bar shows for a running/paused executor or autotune_active (the relay phase has an idle executor).
 * Run: node firmware/KilnFW/App/test/test_sticky_stop_bar.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const APP = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
const lines = APP.split('\n'); const raw = (l) => l.replace(/\r$/, '');
function block(startRe, endRe) {
  const a = lines.findIndex((l) => startRe.test(raw(l))); if (a < 0) throw new Error('start ' + startRe);
  const b = lines.findIndex((l, i) => i > a && endRe.test(raw(l))); if (b < 0) throw new Error('end ' + endRe);
  return lines.slice(a, b).join('\n');
}
const range = (a, b) => block(new RegExp('^' + a.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '$'), new RegExp('^' + b.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '$'));
const WRAPPER = range('  var nativeFetch = window.fetch.bind(window);', '  var loginModalEl = null, loginTitleEl = null, loginUserEl = null, loginPassEl = null,') + '\n' +
  range('  var pendingLogin = null;', '  // ---- kcFetchWithSafetyAck ------------------------------------------');
const EXECPOST = APP.slice(APP.indexOf('var KC_EXEC_POST_MS'), APP.indexOf('var stopBarEl = null;'));
const SRC = block(/^  function buildStopBar\(\) \{/, /^  \/\/ Shown only for running\/paused/) + '\n' +
  block(/^  function setStopOrAckState\(state\) \{/, /^  \/\/ Independent of setStopOrAckState/) + '\n' +
  block(/^  function pollHeartbeat\(\) \{/, /^  \/\/ 2026-09-01, owner report/);
const AT_TEXT = 'Stop this autotune now? The heaters turn off, and everything measured so far is lost. It cannot be resumed.';
const FIRE_TEXT = 'Stop this firing now? This aborts the run in progress and cannot be resumed.';

const flush = async () => { for (let i = 0; i < 14; i++) await new Promise((r) => setImmediate(r)); };
const ST = (state, id, at) => JSON.stringify({ state, profile_id: id, autotune_active: at });

// board: { status: JSON text | null (a failed read) , stopStatus: 200 | 401 first } ; posts are recorded at the network
function world(role) {
  const w = { confirms: [], alerts: [], deferred: [], nets: [], logins: [], status: ST('idle', 0, false), failStatus: false, stop401Once: false, visible: [] };
  const els = {};
  const mk = (tag) => ({ tag, className: '', attrs: {}, children: [], handlers: {}, style: {}, dataset: {}, textContent: '', disabled: false,
    setAttribute(k, v) { this.attrs[k] = v; }, removeAttribute(k) { delete this.attrs[k]; }, hasAttribute(k) { return k in this.attrs; },
    addEventListener(ev, f) { this.handlers[ev] = f; }, appendChild(c) { this.children.push(c); },
    querySelector(sel) { return this.children.find((c) => '.' + c.className === sel) || null; } });
  const nativeFetch = (url, init) => {
    init = init || {}; const method = init.method || 'GET';
    w.nets.push({ url, method, retried: !!init.__kcAuthRetried });
    if (method === 'GET') {
      if (w.failStatus) return Promise.reject(new Error('net'));
      return Promise.resolve({ ok: true, status: 200, headers: { get: () => null }, json: () => Promise.resolve(JSON.parse(w.status)), text: () => Promise.resolve(w.status) });
    }
    const first = w.stop401Once && !init.__kcAuthRetried;
    return Promise.resolve({ ok: !first, status: first ? 401 : 200, headers: { get: () => null }, text: () => Promise.resolve('ok'), json: () => Promise.resolve({}) });
  };
  const win = { fetch: nativeFetch, kcSessionRole: role || 'admin', kcAlert: (m) => { w.alerts.push(m); return Promise.resolve(); },
    kcIsAuthCancelled: (e) => !!(e && e.name === 'AuthCancelled'), sessionStorage: { getItem: () => null, setItem() {}, removeItem() {} } };
  const ctx = { window: win, console, JSON, Number, Math, Promise, Date, String, isNaN, Array, Object, AbortController, Error,
    setTimeout, clearTimeout, kcRequestIsUserInitiated: () => true, kcPageIsDashboard: () => false, Request: undefined,
    openLoginModal: () => { return new Promise((res) => { w.logins.push(res); }); },
    document: { createElement: mk, body: { appendChild() {} }, visibilityState: 'visible', getElementById: (id) => els[id] },
    kcConfirm: (text, opts) => { w.confirms.push({ text, opts }); return new Promise((res) => { w.deferred.push(res); }); },
    fetch: (u, i) => win.fetch(u, i) };
  vm.createContext(ctx);
  vm.runInContext(WRAPPER, ctx);
  vm.runInContext('var stopBarEl = null, pauseResumeBtnEl = null, ackBtnEl = null, editFiringBtnEl = null, lastExecIsAutotune = false, lastExecState = null, lastAutotuneActive = false, lastExecProfileId = null;\n' +
    'var consecutiveFailures = 0, FAILURES_BEFORE_BANNER = 2, lastGoodMs = null, heartbeatTimer = null, HEARTBEAT_MIN_MS = 5000;\n' +
    'var STOPPABLE_STATES = { running: true, paused: true }, ACK_STATES = { faulted: true, done: true };\n' +
    'function hideBanner() {} function showBanner() {} function scheduleNext() {} function currentDelay() { return 1; }\n' +
    'function setPauseResumeState() {} function setEditFiringVisible() {} function setStopBarVisible(v) { visibleLog.push(!!v); } var visibleLog = [];\n' +
    EXECPOST + '\n' + SRC + '\nstopBarEl = buildStopBar();', ctx);
  w.ctx = ctx; w.run = (c) => vm.runInContext(c, ctx);
  w.btn = w.run('stopBarEl').children.find((c) => c.className === 'kc-stop-btn');
  w.poll = async () => { w.run('pollHeartbeat()'); await flush(); };
  w.click = async () => { w.btn.handlers.click(); await flush(); };
  w.ok = async () => { w.deferred.shift()(true); await flush(); };
  w.stops = () => w.nets.filter((n) => n.method === 'POST' && n.url === '/api/profile_exec/stop');
  w.posts = () => w.nets.filter((n) => n.method === 'POST');
  return w;
}

let finished = false;
process.on('exit', () => { if (!finished) { console.log('FAIL: the test did not finish: a request or dialog never settled'); process.exitCode = 1; } });

(async () => {
  // dialog text and the one route, in every phase
  const phases = [
    ['firing (user profile running)', ST('running', 3, false), FIRE_TEXT],
    ['autotune firing phase (profile 255)', ST('running', 255, true), AT_TEXT],
    ['autotune relay phase (executor idle)', ST('idle', 0, true), AT_TEXT],
    ['autotune bring-up/hand-over gap (executor idle)', ST('idle', 255, true), AT_TEXT],
  ];
  for (const [label, status, text] of phases) {
    let w = world(); w.status = status; await w.poll();
    assert(w.btn.attrs.hidden === undefined, label + ': the bar offers Stop');
    await w.click(); assert(w.confirms.length === 1 && w.confirms[0].text === text, label + ': the dialog names what is stopped');
    await w.ok(); assert(w.stops().length === 1 && w.posts().length === 1, label + ': OK sends exactly one POST /api/profile_exec/stop and nothing else');
    w = world(); w.status = status; await w.poll(); await w.click(); w.deferred.shift()(false); await flush();
    assert(w.posts().length === 0 && w.alerts.length === 0, label + ': Cancel sends nothing');
  }
  { const w = world(); w.status = ST('idle', 0, true); await w.poll(); const v = w.run('visibleLog');
    assert(v[v.length - 1] === true, 'the heartbeat shows the bar for an idle executor with autotune_active (relay phase)');
    w.status = ST('idle', 0, false); await w.poll(); const v2 = w.run('visibleLog'); assert(v2[v2.length - 1] === false, 'the heartbeat hides the bar again when nothing runs'); }
  { const w = world(); await w.poll(); assert(w.btn.attrs.hidden !== undefined, 'idle executor, no autotune: no Stop');
    w.status = ST('done', 3, true); await w.poll(); assert(w.btn.attrs.hidden !== undefined, 'a finished run to acknowledge: Stop not shown even if autotune_active'); }
  { const w = world(); w.status = JSON.stringify({ state: 'idle', profile_id: 0 }); await w.poll(); assert(w.btn.attrs.hidden !== undefined && w.run('lastAutotuneActive') === false, 'older firmware without autotune_active reads as no autotune'); }

  // A: a status read fails while the dialog is open in the relay phase
  { const w = world(); w.status = ST('idle', 0, true); await w.poll(); await w.click();
    w.failStatus = true; await w.poll(); await w.poll(); await w.ok();
    assert(w.stops().length === 1 && w.posts().length === 1 && w.alerts.length === 0, 'A: failed status reads while the dialog is open (relay phase): the stop is sent once, no message'); }
  // B: the session expires while the dialog is open (the stop gets 401, the operator signs in again)
  { const w = world(); w.status = ST('idle', 0, true); await w.poll(); await w.click(); w.ctx.window.kcSessionRole = 'none'; w.stop401Once = true;
    await w.poll(); w.deferred.shift()(true); await flush();
    assert(w.logins.length === 1, 'B: the stop got 401 and the sign-in dialog opened');
    w.logins.shift()(true); await flush();
    const s = w.stops();
    assert(s.length === 2 && !s[0].retried && s[1].retried && w.posts().length === 2 && w.alerts.length === 0, 'B: after the sign-in the same stop is sent again, nothing else, no message'); }
  // C: signed-out visitor / user role, the executor hands over to the relay phase while the dialog is open
  for (const role of ['none', 'user']) {
    const w = world(role); w.status = ST('running', 255, true); await w.poll(); await w.click();
    w.status = ST('idle', 0, true); await w.poll(); await w.ok();
    assert(w.stops().length === 1 && w.posts().length === 1 && w.alerts.length === 0, 'C (' + role + '): hand-over to the relay phase during the dialog: one stop on the same route, no message');
    const x = world(role); x.status = ST('idle', 0, true); await x.poll(); await x.click(); x.status = ST('running', 255, true); await x.poll(); await x.ok();
    assert(x.stops().length === 1 && x.posts().length === 1, 'C (' + role + '): relay phase to firing phase during the dialog: one stop');
  }
  // D: OK exactly at the hand-over (the status answer and the OK land together)
  { const w = world(); w.status = ST('running', 255, true); await w.poll(); await w.click();
    w.status = ST('idle', 0, true); w.run('pollHeartbeat()'); w.deferred.shift()(true); await flush();
    assert(w.stops().length === 1 && w.posts().length === 1 && w.alerts.length === 0, 'D: OK in the same moment as the hand-over read: exactly one stop');
    const x = world(); x.status = ST('idle', 0, true); await x.poll(); await x.click();
    x.status = ST('running', 255, true); x.deferred.shift()(true); x.run('pollHeartbeat()'); await flush();
    assert(x.stops().length === 1 && x.posts().length === 1, 'D: OK just before the read that shows the firing phase: exactly one stop'); }
  // nothing read yet: unknown means send
  { const w = world(); await w.click(); await w.ok(); assert(w.stops().length === 1, 'no status was ever read: the confirmed stop is sent'); }

  // a DIFFERENT run: positive evidence in the last good status
  { const w = world(); w.status = ST('running', 255, true); await w.poll(); await w.click();
    w.status = ST('running', 4, false); await w.poll(); await w.ok();
    assert(w.posts().length === 0 && w.alerts.length === 1 && /Nothing was stopped/.test(w.alerts[0]), 'autotune dialog, a user firing is running when OK is pressed: nothing is sent, the operator is told');
    const f = world(); f.status = ST('running', 4, false); await f.poll(); await f.click();
    f.status = ST('running', 255, true); await f.poll(); await f.ok();
    assert(f.posts().length === 0 && f.alerts.length === 1 && /Nothing was stopped/.test(f.alerts[0]), 'firing dialog, an autotune started meanwhile: nothing is sent, the operator is told');
    const g = world(); g.status = ST('running', 4, false); await g.poll(); await g.click();
    g.status = ST('idle', 0, true); await g.poll(); await g.ok();
    assert(g.posts().length === 0 && g.alerts.length === 1, 'firing dialog, an autotune in its relay phase started meanwhile: nothing is sent');
    const h = world(); h.status = ST('running', 255, true); await h.poll(); await h.click();
    h.status = ST('idle', 0, false); await h.poll(); await h.ok();
    assert(h.stops().length === 1, 'autotune dialog, the run ended meanwhile: the stop is still sent (nothing positive says another run is active)'); }

  // MEDIUM-1: a live executor decides first. A user firing that started while the engine still reports ALLZONES is named as a firing and stopped.
  { const w = world(); w.status = ST('running', 3, true); await w.poll(); await w.click();
    assert(w.confirms.length === 1 && w.confirms[0].text === FIRE_TEXT, 'M1: a live user firing with autotune_active still true: the dialog names a firing');
    await w.ok(); assert(w.stops().length === 1 && w.posts().length === 1 && w.alerts.length === 0, 'M1: ... and the stop is sent as a firing stop');
    const x = world(); x.status = ST('running', 3, false); await x.poll(); await x.click();
    x.status = ST('running', 3, true); await x.poll(); await x.ok();
    assert(x.stops().length === 1 && x.alerts.length === 0, 'M1: firing dialog, the flag turns on over the same live firing: still that firing, sent');
    const y = world(); y.status = ST('running', 3, false); await y.poll(); await y.click();
    y.status = ST('running', 255, false); await y.poll(); await y.ok();
    assert(y.posts().length === 0 && y.alerts.length === 1 && /Nothing was stopped/.test(y.alerts[0]), 'M1: firing dialog, {running, 255, false} when OK is pressed: an autotune run is live now, nothing sent');
    const z = world(); z.status = ST('idle', 0, true); await z.poll(); await z.click();
    z.status = ST('paused', 4, false); await z.poll(); await z.ok();
    assert(z.posts().length === 0 && z.alerts.length === 1 && /Nothing was stopped/.test(z.alerts[0]), 'M1: autotune dialog (relay phase), a user firing is paused when OK is pressed: nothing sent');
    const v = world(); v.status = ST('paused', 4, true); await v.poll(); await v.click();
    assert(v.confirms[0].text === FIRE_TEXT, 'M1: a paused user firing with autotune_active true is named a firing'); }
  // LOW-2: a fault is never acknowledged unnamed through the Stop
  { for (const endState of ['faulted', 'done']) {
      const w = world(); w.status = ST('running', 3, false); await w.poll(); await w.click();
      w.status = ST(endState, 3, false); await w.poll(); await w.ok();
      assert(w.posts().length === 0 && w.alerts.length === 1 && /The run has ended/.test(w.alerts[0]), 'L2: the run is ' + endState + ' when OK is pressed: "The run has ended", nothing sent');
    }
    const w = world(); w.status = ST('running', 255, true); await w.poll(); await w.click();
    w.status = ST('faulted', 255, true); await w.poll(); await w.ok();
    assert(w.stops().length === 1 && w.alerts.length === 0, 'L2: executor faulted but the engine still active (its relays may heat): the stop is sent'); }

  // L4: the fault-acknowledge button sends the explicit flag; the Stop button never does (the server keeps a fault while the engine is live)
  { const w = world(); w.status = ST('faulted', 3, false); await w.poll();
    const ack = w.run('ackBtnEl'); ack.dataset.acking = 'faulted'; ack.handlers.click(); await flush(); await w.ok();
    const ps = w.posts();
    assert(ps.length === 1 && ps[0].url === '/api/profile_exec/stop?ack=1', 'L4: the fault-acknowledge button posts /api/profile_exec/stop?ack=1');
    const x = world(); x.status = ST('running', 255, true); await x.poll(); await x.click(); await x.ok();
    assert(x.posts().length === 1 && x.posts()[0].url === '/api/profile_exec/stop', 'L4: the Stop button posts the bare route (no acknowledge flag)');
    const y = world(); y.status = ST('running', 255, true); await y.poll(); await y.click();
    y.status = ST('faulted', 255, true); await y.poll(); await y.ok();
    assert(y.posts().length === 1 && y.posts()[0].url === '/api/profile_exec/stop', 'L4: faulted executor with the engine still active: the bare Stop is sent, the server keeps the fault'); }

  // L-2: no claim "not sent" when the outcome is unknown
  { const w = world(); w.status = ST('running', 3, false); await w.poll(); await w.click();
    w.ctx.window.fetch = () => Promise.reject(new Error('net')); await w.ok();
    assert(w.alerts.length === 1 && w.alerts[0] === 'No answer from the board. Check the run state.' && !/NOT sent/.test(w.alerts[0]), 'a network error on the stop: "No answer from the board", no claim that it was not sent'); }
  assert(!/azRelayProbe|lastAzRelayActive|\/api\/autotune'/.test(APP.slice(APP.indexOf('function pollHeartbeat'), APP.indexOf('function pollHeartbeat') + 1500)), 'the heartbeat reads only /api/profile_exec');
  finished = true;
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

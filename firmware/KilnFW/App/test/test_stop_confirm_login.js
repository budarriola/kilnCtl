/* A stop (or Accept / Discard) the operator already confirmed must not be dropped by the page's own time limit while the sign-in dialog that
 * the request triggered (401) is open. Runs app.js's REAL fetch wrapper (its 401 -> login -> retry path, __kcOnAuthPrompt / __kcAuthSignal
 * hooks) under a virtual clock, with main_page.html's real rcFetchTimeout/rcPost/Abort/Accept/Discard and app.js's real kcExecPost (STOP
 * FIRING / Pause bar). The board is a fake that honours the request's AbortSignal.
 * Run: node firmware/KilnFW/App/test/test_stop_confirm_login.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const APP = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
const MAIN = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
const LINES = APP.split('\n');
function range(a, b) {
  const raw = (l) => l.replace(/\r$/, '');
  const i = LINES.findIndex((l) => raw(l) === a); if (i < 0) throw new Error('marker ' + a);
  const j = LINES.findIndex((l, k) => k > i && raw(l) === b); if (j < 0) throw new Error('marker ' + b);
  return LINES.slice(i, j).join('\n');
}
const WRAPPER = range('  var nativeFetch = window.fetch.bind(window);', '  var loginModalEl = null, loginTitleEl = null, loginUserEl = null, loginPassEl = null,') + '\n' +
  range('  var pendingLogin = null;', '  // ---- kcFetchWithSafetyAck ------------------------------------------');
const EXECPOST = APP.slice(APP.indexOf('var KC_EXEC_POST_MS'), APP.indexOf('var stopBarEl = null;'));
const RC = MAIN.slice(MAIN.indexOf('// Run card: an autotune'), MAIN.indexOf('// Client-side multi-zone trace (2026-08-31'));

// ---- virtual clock
function makeWorld(boardImpl) {
  let now = 0, seq = 0; const timers = [];
  const w = { alerts: [], posts: [], logins: 0, loginResolvers: [], aborted: [] };
  const clock = {
    setTimeout(f, ms) { const id = ++seq; timers.push({ id, at: now + ms, f }); return id; },
    clearTimeout(id) { const i = timers.findIndex((t) => t.id === id); if (i >= 0) timers.splice(i, 1); },
  };
  w.advance = async (ms) => {
    const end = now + ms;
    for (;;) {
      timers.sort((a, b) => a.at - b.at);
      if (!timers.length || timers[0].at > end) break;
      const t = timers.shift(); now = t.at; t.f(); await flush();
    }
    now = end; await flush();
  };
  const els = {};
  ['runCard', 'runCardNotice', 'runCardCtDrift', 'runCardCtNone', 'runCardText', 'runCardMsg', 'runAbortBtn', 'runAcceptBtn', 'runDiscardBtn', 'runDismissBtn', 'runZonesLink'].forEach((id) => {
    els[id] = { hidden: true, textContent: '', disabled: false, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }, getAttribute(k) { return this.attrs[k]; } };
  });
  w.els = els;
  // the fake board: GET status answers 200; the first POST of a run answers 401 (login needed) unless boardImpl says otherwise
  let postNo = 0;
  const nativeFetch = (url, init) => {
    init = init || {};
    return new Promise((resolve, reject) => {
      const sig = init.signal;
      if (sig) {
        if (sig.aborted) { const e = new Error('aborted'); e.name = 'AbortError'; return reject(e); }
        sig.addEventListener('abort', () => { const e = new Error('aborted'); e.name = 'AbortError'; w.aborted.push(url); reject(e); });
      }
      const method = init.method || 'GET';
      let spec;
      if (method === 'POST') { postNo++; w.posts.push({ url, body: init.body, retried: !!init.__kcAuthRetried }); spec = boardImpl(url, postNo, !!init.__kcAuthRetried); }
      else { spec = { status: 200, text: w.sweepRunningOnce ? '{"state":"running"}' : '{"state":"idle"}' }; w.sweepRunningOnce = false; } // the sweep Abort re-check sees one running sweep
      if (spec.hang) return;
      resolve({ ok: spec.status >= 200 && spec.status < 300, status: spec.status, headers: { get: () => null },
        text: spec.hangBody ? () => new Promise(() => {}) : () => Promise.resolve(spec.text || ''), json: () => Promise.resolve(JSON.parse(spec.text || '{}')) });
    });
  };
  const win = { fetch: nativeFetch, kcSessionRole: 'admin', kcAlert: (m) => { w.alerts.push(m); return Promise.resolve(); },
    kcConfirm: () => Promise.resolve(true), kcIsAuthCancelled: (e) => !!(e && e.name === 'AuthCancelled'), sessionStorage: { getItem: () => null, setItem() {}, removeItem() {} } };
  const ctx = { window: win, console, JSON, Number, Math, Promise, Date, String, isNaN, Array, Object, AbortController, Error,
    setTimeout: clock.setTimeout, clearTimeout: clock.clearTimeout,
    kcRequestIsUserInitiated: () => true, kcPageIsDashboard: () => false, Request: undefined,
    openLoginModal: () => { w.logins++; return new Promise((res) => { w.loginResolvers.push(res); }); },
    document: { getElementById: (id) => els[id] },
    pollAutotune() {}, loadZones() {},
    fetch: (u, i) => win.fetch(u, i) };
  vm.createContext(ctx);
  vm.runInContext(WRAPPER, ctx); // installs the real wrapper as window.fetch
  vm.runInContext(RC, ctx);
  vm.runInContext(EXECPOST + '\nthis.kcExecPost = kcExecPost;', ctx);
  w.ctx = ctx; w.run = (c) => vm.runInContext(c, ctx);
  w.login = async (ok) => { w.loginResolvers.shift()(ok); await flush(); };
  return w;
}
const flush = async () => { for (let i = 0; i < 12; i++) await new Promise((r) => setImmediate(r)); };
const board401ThenOk = (okText) => (url, n, retried) => (retried ? { status: 200, text: okText } : { status: 401 });

async function loginScenario(label, loginAfterMs, start, okText, expectMsg) {
  const w = makeWorld(board401ThenOk(okText));
  w.run('rcAtSeen = false; rcBusy = false; rcMsg = ""; rcSeq = 0; rcAsking = false; rcFastTimer = null; rcLastAt = {state:"idle"};'); /* atcard: Accept re-reads the board first; the fake board answers {"state":"idle"} */
  w.els.runAbortBtn.attrs['data-url'] = start.url || '/api/autotune/abort';
  w.sweepRunningOnce = /current_sweep/.test(start.url || '');
  const p = start.go(w);
  await flush();
  assert(w.logins === 1 && w.posts.length === 1 && !w.posts[0].retried, label + ': the POST got 401 and the sign-in dialog is open');
  await w.advance(loginAfterMs);
  assert(w.logins === 1 && w.aborted.filter((u) => /abort|accept/.test(u)).length === 0, label + ': the dialog being open for ' + loginAfterMs / 1000 + ' s did not abort the confirmed request');
  await w.login(true); await p; await flush();
  assert(w.posts.length === 2 && w.posts[1].retried && w.posts[1].url === w.posts[0].url, label + ': after login the same request is sent again');
  assert(expectMsg.test(w.run('rcMsg')), label + ': the result is reported (' + w.run('rcMsg') + ')');
  assert(w.run('rcBusy') === false, label + ': the card is usable again');
  return w;
}

let finished = false;
process.on('exit', () => { if (!finished) { console.log('FAIL: the test did not finish: a request never settled (a limit is missing)'); process.exitCode = 1; } });
(async () => {
  const starts = [
    ['autotune Abort', { go: (w) => w.run('runCardAbort()') }, 'ok', /^Abort sent\.$/],
    ['sweep Abort', { url: '/api/zones/current_sweep/abort', go: (w) => w.run('runCardAbort()') }, 'ok', /^Abort sent\.$/],
    ['Accept', { url: '/api/autotune/accept', go: (w) => w.run('runCardAccept()') }, '{"ok":true,"zones_written":1}', /^Accepted: 1 zone/],
    ['Discard', { url: '/api/autotune/abort', go: (w) => w.run('runCardDiscard()') }, 'ok', /^Result discarded\.$/],
  ];
  for (const [name, st, okText, re] of starts) {
    for (const ms of [20000, 70000]) await loginScenario(name + ' (login after ' + ms / 1000 + ' s)', ms, st, okText, re);
  }
  // after the login the retry gets a fresh limit of its own: a retry that never answers is still bounded
  {
    const w = makeWorld((url, n, retried) => (retried ? { hang: true } : { status: 401 }));
    w.run('rcBusy = false; rcMsg = ""; rcSeq = 0; rcAsking = false; rcFastTimer = null;');
    w.els.runAbortBtn.attrs['data-url'] = '/api/autotune/abort';
    const p = w.run('runCardAbort()'); await flush(); await w.advance(70000); await w.login(true);
    await w.advance(59000); assert(w.run('rcBusy') === true, 'retry that never answers: still waiting at 59 s');
    await w.advance(2000); await p;
    assert(w.run('rcBusy') === false && w.run('rcMsg') === 'No answer from the board. Check the run state.', 'retry that never answers: ends at its own 60 s with the unknown-result message');
  }
  // L4: the limit runs until the reply body has been read
  {
    const w = makeWorld(() => ({ status: 200, hangBody: true }));
    w.run('rcBusy = false; rcMsg = ""; rcSeq = 0; rcAsking = false; rcFastTimer = null;');
    w.els.runAbortBtn.attrs['data-url'] = '/api/autotune/abort';
    const p = w.run('runCardAbort()'); await flush(); await w.advance(59000);
    assert(w.run('rcBusy') === true, 'L4: headers answered but the body never arrives: still waiting at 59 s');
    await w.advance(2000); await p;
    assert(w.run('rcBusy') === false && w.run('rcMsg') === 'No answer from the board. Check the run state.', 'L4: the stalled body is bounded by the same 60 s (L5 wording)');
  }
  // Cancel at the dialog: nothing is sent again, honest message
  {
    const w = makeWorld(board401ThenOk('ok'));
    w.run('rcBusy = false; rcMsg = ""; rcSeq = 0; rcAsking = false; rcFastTimer = null;');
    w.els.runAbortBtn.attrs['data-url'] = '/api/autotune/abort';
    const p = w.run('runCardAbort()'); await flush(); await w.advance(30000); await w.login(false); await p;
    assert(w.posts.length === 1 && w.run('rcMsg') === 'Sign-in cancelled. Nothing was changed.', 'sign-in cancelled: no second POST, "Nothing was changed"');
  }
  // P2: STOP FIRING (kcExecPost) through the same wrapper
  async function execCase(label, board, drive, check) {
    const w = makeWorld(board); const btn = { disabled: true };
    const p = w.ctx.kcExecPost('/api/profile_exec/stop', btn, 'Stop'); await flush();
    await drive(w); await p; await flush(); check(w, btn, label);
  }
  await execCase('P2 no answer', () => ({ hang: true }), (w) => w.advance(61000), (w, btn, l) =>
    assert(btn.disabled === false && w.alerts.length === 1 && w.alerts[0] === 'No answer from the board. Check the run state.', l + ': after 60 s the button is usable again and the message says the result is unknown'));
  await execCase('P2 login after 20 s', board401ThenOk('ok'), async (w) => { await w.advance(20000); await w.login(true); }, (w, btn, l) =>
    assert(btn.disabled === false && w.alerts.length === 0 && w.posts.length === 2, l + ': the stop is sent after the login, no alert'));
  await execCase('P2 login after 70 s', board401ThenOk('ok'), async (w) => { await w.advance(70000); await w.login(true); }, (w, btn, l) =>
    assert(btn.disabled === false && w.alerts.length === 0 && w.posts.length === 2, l + ': the stop is still sent after a 70 s login'));
  await execCase('P2 retry never answers', (u, n, r) => (r ? { hang: true } : { status: 401 }), async (w) => { await w.advance(70000); await w.login(true); await w.advance(61000); }, (w, btn, l) =>
    assert(btn.disabled === false && w.alerts[0] === 'No answer from the board. Check the run state.', l + ': a retry that never answers is bounded too'));
  await execCase('P2 answered in time', () => ({ status: 200, text: 'ok' }), () => Promise.resolve(), (w, btn, l) =>
    assert(btn.disabled === false && w.alerts.length === 0, l + ': quiet'));
  // P3: setup wizard sweep abort shows a failure
  {
    const WIZ = fs.readFileSync(resolveDriverFile(DIR, 'setup_wizard_page.html'), 'utf8');
    const a = WIZ.indexOf("document.getElementById('s7VerifyAbort').addEventListener('click', function () {");
    const src = WIZ.slice(a, WIZ.indexOf('\n  });', a) + 5).replace(/\r/g, '');
    for (const [label, ans, re] of [['HTTP 409', { ok: false, status: 409 }, /NOT accepted \(HTTP 409\)/], ['no answer', { reject: new Error('net') }, /^No answer from the board\. Check the run state\.$/], ['ok', { ok: true, status: 200 }, null], ['sign-in cancelled', { reject: Object.assign(new Error('c'), { name: 'AuthCancelled' }) }, null]]) {
      const alerts = []; let click = null; let statusReads = 0;
      const c = { document: { getElementById: () => ({ addEventListener: (ev, f) => { click = f; } }) }, window: { kcAlert: (m) => alerts.push(m), kcIsAuthCancelled: (e) => !!e && e.name === 'AuthCancelled' },
        fetch: () => (ans.reject ? Promise.reject(ans.reject) : Promise.resolve({ ok: ans.ok, status: ans.status })), fetchJsonOr: () => { statusReads++; return Promise.resolve(null); }, renderSweepStatus() {}, Promise };
      vm.createContext(c); vm.runInContext(src, c); click(); await flush();
      assert(re ? (alerts.length === 1 && re.test(alerts[0])) : alerts.length === 0, 'P3: wizard sweep abort, ' + label + (re ? ': the failure is shown' : ': no alert'));
      assert(statusReads === 1, 'P3: the status is still re-read after ' + label);
    }
  }
  finished = true;
  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

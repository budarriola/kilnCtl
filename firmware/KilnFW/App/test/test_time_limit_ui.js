/* TIMELIMIT (owner 2026-12-31): the longest-firing line, its warnings, the end notice and the start check on main_page.html. Extracts the real TIMELIMIT_UI block
 * (between its two marker lines) and runs it in a vm with app.js's real kcDur / kcDoneAround, so a mutation of the page logic fails here.
 * Run: node test_time_limit_ui.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcDur } = require('./_kcdur_loader.js');

const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r\n/g, '\n');
const m = SRC.match(/\/\/ TIMELIMIT_UI_BEGIN\n([\s\S]*?)\n\/\/ TIMELIMIT_UI_END/);
if (!m) throw new Error('TIMELIMIT_UI block not found');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }
const eq = (a, b, l) => assert(a === b, l + ' (got ' + JSON.stringify(a) + ')');

function load(role, fetchImpl) {
  const els = {};
  const mk = (id) => (els[id] = els[id] || { id, hidden: false, textContent: '', innerHTML: '', value: '', dataset: {}, style: {}, addEventListener() {} });
  const win = { kcSessionRole: role };
  loadKcDur(win);
  win.kcEscapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;');
  const posts = [], timers = [];
  const ctx = { window: win, document: { getElementById: mk, activeElement: null }, Date, Math, isFinite, Number, String, Promise, Error, RegExp, setTimeout: (f, ms) => { timers.push({ f, ms }); return timers.length; }, clearTimeout: (n) => { if (timers[n - 1]) timers[n - 1].f = null; },
    fetch: fetchImpl || ((url, o) => { posts.push({ url, body: o && o.body }); return Promise.resolve({ ok: true, text: () => Promise.resolve('{"ok":true}') }); }) };
  vm.createContext(ctx);
  vm.runInContext(m[1] + '\nthis.api = { limitModel, limitWarnText, limitLineText, limitEndText, limitEndNoticeHtml, limitStartWarnText, limitFitHours, limitInputError, limitRaiseTo, limitHours, renderLimitRow, limitSet };', ctx);
  ctx.els = els; ctx.posts = posts; ctx.timers = timers;
  return ctx;
}
const at = (h, mi) => new Date(2026, 11, 31, h, mi, 0).getTime();
const run = (o) => Object.assign({ state: 'running', profile_id: 3, limit_h: 36, elapsed_s: 10 * 3600, remaining_s: 5 * 3600 }, o || {});

(async () => {
  const A = load('none').api;
  // ---- the line and the model
  eq(A.limitLineText(run()), 'Longest firing: 36 h (26 h of running time left)', 'line: the limit and the running time left, hours with minutes spelled "13 h 24 min"');
  eq(A.limitLineText(run({ elapsed_s: 12 * 3600 + 36 * 60 })), 'Longest firing: 36 h (23 h 24 min of running time left)', 'line: a time of 60 minutes or more is never minutes only');
  eq(A.limitLineText(run({ state: 'idle' })), 'Longest firing: 36 h', 'idle: the limit alone, so it can be set before a start');
  eq(A.limitLineText(run({ state: 'idle', autotune_active: true })), '', 'the relay phase of an autotune (executor idle): no line');
  eq(A.limitLineText(run({ state: 'done' })) + A.limitLineText(run({ state: 'faulted' })), '', 'no line after the end');
  eq(A.limitLineText(run({ profile_id: 255 })), '', 'an autotune keeps its own cap: no line');
  eq(A.limitLineText(run({ limit_h: undefined })), '', 'an older board without the field: no line');
  eq(A.limitLineText(run({ limit_h: 0 })) + A.limitLineText(run({ limit_h: 169 })), '', 'a value outside 1 to 168 is not shown');
  // ---- the warnings
  eq(A.limitWarnText(run(), at(10, 0)), '', 'no warning with 26 h left and a finish estimate inside the limit');
  eq(A.limitWarnText(run({ elapsed_s: 36 * 3600 - 3601, remaining_s: 100 }), at(10, 0)), '', 'no warning with 1 h 1 s left');
  eq(A.limitWarnText(run({ elapsed_s: 36 * 3600 - 3600, remaining_s: 600 }), at(10, 0)), 'This firing should finish before the 36 h limit. If it is still running at 11:00 AM, it will stop then.', 'last hour, but the estimate ends before the limit: no false alarm');
  eq(A.limitWarnText(run({ elapsed_s: 36 * 3600 - 3600, remaining_s: null }), at(10, 0)), 'This firing will stop at 11:00 AM, at the 36 h limit. Raise the limit to let it go on.', 'last hour: the stop clock time in 12-hour format and the way out');
  eq(A.limitWarnText(run({ elapsed_s: 36 * 3600 - 1500, remaining_s: 6000 }), at(23, 50)), 'This firing will stop at Fri 12:15 AM, at the 36 h limit. Raise the limit to let it go on.', 'last hour: another day carries the weekday');
  eq(A.limitWarnText(run({ elapsed_s: 10 * 3600, remaining_s: 30 * 3600 }), at(10, 0)), 'At the current estimate this firing will not finish before the 36 h limit. It will stop at Fri 12:00 PM if it is still running then.', 'estimate past the limit: said as soon as it is known');
  eq(A.limitWarnText(run({ elapsed_s: 10 * 3600, remaining_s: null }), at(10, 0)), '', 'estimate unknown: no warning');
  eq(A.limitWarnText(run({ elapsed_s: 10 * 3600, remaining_s: 26 * 3600 }), at(10, 0)), '', 'estimate exactly at the limit: no warning');
  eq(A.limitWarnText(run({ state: 'paused', elapsed_s: 36 * 3600 - 600 }), at(10, 0)), 'The 36 h limit counts only while the firing runs. It has 10 min of running time left.', 'paused: no clock promise, the pause costs nothing');
  eq(A.limitWarnText(run({ state: 'paused' }), at(10, 0)), '', 'paused far from the limit: nothing');
  eq(A.limitWarnText(run({ limit_h: 60, elapsed_s: 36 * 3600 }), at(10, 0)), '', 'raised: the warning is gone at once');
  // ---- raise steps
  eq(A.limitRaiseTo(36), 48, 'raise: 12 h more');
  eq(A.limitRaiseTo(160), 168, 'raise: at most 168 h');
  eq(A.limitRaiseTo(168), null, 'raise: nothing above 168 h');
  // ---- the end notice
  const done = { state: 'done', profile_id: 3, limit_h: 36, weak_release: { reason: 'limit_end', zone: -1 } };
  eq(A.limitEndNoticeHtml(done), '<div class="row kc-live-value">Stopped at the 36 h limit. The firing ended as finished short, this was not a fault. Heat is off. The ware may be under-fired: check the witness cones.</div>', 'end notice: plain words');
  eq(A.limitEndNoticeHtml(Object.assign({}, done, { elapsed_s: 36 * 3600 + 1, limit_h: 60 })), A.limitEndNoticeHtml(done), 'end notice: names the hours the firing really had, not a limit set since');
  const cool = A.limitEndNoticeHtml(Object.assign({}, done, { weak_release: { reason: 'limit_cool_end', zone: -1 } }));
  assert(/Stopped at the 36 h limit during the cooling after the peak/.test(cool) && /cooling was cut short/.test(cool) && /not a fault/.test(cool) && /probably at its cone/.test(cool) && !/under-fired/.test(cool), 'end notice: in the cooling after the peak it says the cooling was cut short, not "under-fired"');
  eq(A.limitEndNoticeHtml(Object.assign({}, done, { weak_release: { reason: 'slow_end' } })), '', 'end notice: only for the limit reason');
  eq(A.limitEndNoticeHtml(Object.assign({}, done, { state: 'running' })), '', 'end notice: only after the end');
  // ---- the start check
  eq(A.limitStartWarnText(30 * 3600, 36), '', 'start: a program inside the limit gets no warning');
  eq(A.limitStartWarnText(36 * 3600, 36), '', 'start: exactly the limit is not over');
  eq(A.limitStartWarnText(40 * 3600 + 24 * 60, 36), 'This program is planned for 40 h 24 min, which is longer than the 36 h limit for a firing. It would be stopped at the limit.', 'start: warning, not a refusal');
  eq(A.limitStartWarnText(null, 36), '', 'start: unknown planned time: no warning');
  eq(A.limitFitHours(40 * 3600 + 24 * 60), 42, 'start: the one-tap value is the planned hours rounded up, plus one');
  eq(A.limitFitHours(167.5 * 3600), 168, 'start: capped at 168 h');
  eq(A.limitFitHours(200 * 3600), null, 'start: a program longer than 168 h cannot be fitted');
  // ---- typed values
  eq(A.limitInputError('36', 10 * 3600), '', 'input: a good value');
  eq(A.limitInputError('0', 0), 'Enter a whole number of hours from 1 to 168.', 'input: 0 refused');
  eq(A.limitInputError('169', 0), 'Enter a whole number of hours from 1 to 168.', 'input: 169 refused');
  eq(A.limitInputError('12.5', 0), 'Enter a whole number of hours from 1 to 168.', 'input: a fraction refused');
  eq(A.limitInputError('', 0), 'Enter a whole number of hours from 1 to 168.', 'input: empty refused');
  eq(A.limitInputError('10', 10 * 3600), 'The firing has already run 10 h. Choose a longer time.', 'input: below the elapsed time refused with a clear text, the firing goes on');
  eq(A.limitInputError('11', 10 * 3600), '', 'input: more than the elapsed time is fine');
  // ---- the page row: everyone sees the line, only an admin the controls
  for (const role of ['none', 'admin']) {
    const c = load(role);
    c.api.renderLimitRow(run({ elapsed_s: 36 * 3600 - 1800, remaining_s: 600 }));
    assert(c.els.limitRow.hidden === false && /Longest firing: 36 h/.test(c.els.limitText.textContent) && c.els.limitWarn.hidden === false, role + ': the line and the warning are visible');
    assert(c.els.limitCtl.hidden === (role !== 'admin'), role + ': the change control is ' + (role === 'admin' ? 'shown' : 'hidden (changes need a login)'));
    assert(c.els.limitRaiseBtn.hidden === (role !== 'admin') && (role !== 'admin' || c.els.limitRaiseBtn.textContent === 'Raise to 48 h'), role + ': the raise button in the last hour is for an admin only');
    assert(c.els.limitInput.value === '36', role + ': the input shows the limit');
    c.api.renderLimitRow(run({ state: 'idle', elapsed_s: 0, remaining_s: null }));
    assert(c.els.limitRow.hidden === false && c.els.limitText.textContent === 'Longest firing: 36 h' && c.els.limitWarn.hidden === true && c.els.limitRaiseBtn.hidden === true && c.els.limitCtl.hidden === (role !== 'admin'), role + ': idle: the limit is shown, an admin can set it before a start');
    c.api.renderLimitRow(run({ state: 'done' }));
    assert(c.els.limitRow.hidden === true, role + ': hidden after the end');
  }
  {
    const c = load('admin');
    c.api.renderLimitRow(run());
    assert(c.els.limitRaiseBtn.hidden === true, 'no raise button far from the limit');
    c.api.renderLimitRow(run({ elapsed_s: 10 * 3600, remaining_s: 30 * 3600 }));
    assert(c.els.limitRaiseBtn.hidden === false, 'raise button as soon as the estimate is past the limit');
    // set: refused text without a request; a good value posts one field
    const bad = await c.api.limitSet('5');
    assert(bad === false && c.posts.length === 0 && /already run 10 h/.test(c.els.limitMsg.textContent), 'set below the elapsed time: no request, a clear text, the status is untouched');
    const ok = await c.api.limitSet('48');
    assert(ok === true && c.posts.length === 1 && c.posts[0].url === '/api/settings/display_power' && c.posts[0].body === 'firing_limit_h=48' && c.els.limitText.textContent.indexOf('Longest firing: 48 h') === 0, 'set: one POST with the one field, the line follows at once');
    assert(c.timers.length === 1 && c.timers[0].f && /now 48 h/.test(c.els.limitMsg.textContent), 'set: the confirmation is a passing one');
    c.timers[0].f();
    assert(c.els.limitMsg.textContent === '', 'set: the confirmation goes, so it cannot contradict a later change from another browser');
    const c2 = load('admin', () => Promise.resolve({ ok: false, text: () => Promise.resolve('The firing has already run that long. Choose a longer time.') }));
    c2.api.renderLimitRow(run());
    const refused = await c2.api.limitSet('12');
    assert(refused === false && c2.els.limitMsg.textContent === 'The firing has already run that long. Choose a longer time.', 'set: the board\'s refusal text is shown');
  }
  // ---- the start flow: the real limitStartCheck / limitRaiseForStart / proceedToStart over scripted answers
  {
    const flow = SRC.slice(SRC.indexOf('// The start check (never a refusal)'), SRC.indexOf('function renderExec(st) {')) + SRC.slice(SRC.indexOf('var startConfirmPending = false;'), SRC.indexOf('// The Start button. The slow-kiln advice'));
    assert(/function limitStartCheck/.test(flow) && /function proceedToStart/.test(flow), 'the start flow code is found');
    const start = async (role, planned, answers, o) => {
      o = o || {};
      const c = load(role);
      const log = [];
      Object.assign(c, { zonesCache: {}, lastWatchdogPanicDisabled: false, WATCHDOG_CFG_FIRING_WARNING_JS: '', lastExecStatus: { limit_h: 36 }, offZoneStartLine: () => '', pollExec() {}, redirectToReadinessIfBlocked() {},
        startAdviceJson: () => Promise.resolve(planned === null ? null : { start_planned_s: planned }),
        fetch: (url, q) => {
          if (!q || q.body === undefined) { log.push('GET ' + url); return o.status === null ? Promise.reject(new Error('down')) : Promise.resolve({ ok: true, json: () => Promise.resolve({ state: o.status }) }); }
          log.push('POST ' + url + ' ' + q.body);
          if (o.lost && /profile_exec\/start/.test(url)) return Promise.reject(new Error('no answer'));
          return Promise.resolve(/display_power/.test(url) && o.refuse ? { ok: false, text: () => Promise.resolve('no') } : { ok: true, text: () => Promise.resolve('{}'), json: () => Promise.resolve(o.startRefused && /profile_exec\/start/.test(url) ? { ok: false, error: 'not ready' } : { ok: true }) }); } });
      c.window.kcConfirm = (t, q) => { log.push('ASK ' + t); return Promise.resolve(answers.shift()); };
      const alerts = []; c.window.kcAlert = (t) => { alerts.push(t); return Promise.resolve(); };
      vm.runInContext(flow, c);
      c.proceedToStart(4, 'Glaze');
      if (o.twice) c.proceedToStart(4, 'Glaze');
      await new Promise((r) => setTimeout(r, 20));
      return { alerts, log, posts: log.filter((x) => /^POST/.test(x)), asks: log.filter((x) => /^ASK/.test(x)), c };
    };
    const SETL = 'POST /api/settings/display_power firing_limit_h=42', GO = 'POST /api/profile_exec/start id=4';
    let r = await start('admin', 40 * 3600 + 1440, [true, true]);
    assert(r.asks.length === 2 && /Raise the limit to 42 h/.test(r.asks[0]) && /will be raised from 36 h to 42 h/.test(r.asks[1]) && r.posts.join('|') === SETL + '|' + GO, 'start: raise and start: the limit is saved first, then the firing starts');
    r = await start('admin', 40 * 3600 + 1440, [true, false]);
    assert(r.posts.length === 0, 'start: raise pressed, then the start cancelled: nothing is saved');
    r = await start('admin', 40 * 3600 + 1440, [false, true]);
    assert(r.posts.join('|') === GO && /would be stopped at the limit/.test(r.asks[1]), 'start: the limit kept: the warning is in the start question');
    r = await start('admin', 40 * 3600 + 1440, [true, true, false], { refuse: true });
    assert(r.posts.join('|') === SETL && r.asks.length === 3 && /could not be raised/.test(r.asks[2]), 'start: the raise failed: asked again, not started behind the back of the user');
    r = await start('admin', 40 * 3600 + 1440, [true, true], { startRefused: true });
    assert(r.posts.join('|') === SETL + '|' + GO + '|POST /api/settings/display_power firing_limit_h=36', 'start: raised, then the board refused the start: the old limit goes back (LEFTOVERS-1)');
    r = await start('admin', 40 * 3600 + 1440, [false, true], { startRefused: true });
    assert(r.posts.join('|') === GO, 'start: nothing was raised, the start refused: no limit write (LEFTOVERS-1)');
    const BACK = 'POST /api/settings/display_power firing_limit_h=36';
    r = await start('admin', 40 * 3600 + 1440, [true, true], { lost: true, status: 'idle' });
    assert(r.posts.join('|') === SETL + '|' + GO + '|' + BACK && r.log.includes('GET /api/profile_exec'), 'start: no answer, the board says idle: the old limit goes back (LEFTOVERS-1)');
    r = await start('admin', 40 * 3600 + 1440, [true, true], { lost: true, status: 'running' });
    assert(r.posts.join('|') === SETL + '|' + GO && !r.alerts.some((t) => /stays raised/.test(t)), 'start: no answer, but the firing runs: the raised limit stays (LEFTOVERS-1)');
    r = await start('admin', 40 * 3600 + 1440, [true, true], { lost: true, status: null });
    assert(r.posts.join('|') === SETL + '|' + GO && r.alerts.some((t) => /stays raised to 42 h/.test(t)), 'start: no answer and no status: the limit stays raised and the alert says so (LEFTOVERS-1)');
    r = await start('none', 40 * 3600 + 1440, [true]);
    assert(r.asks.length === 1 && /longer than the 36 h limit/.test(r.asks[0]) && r.posts.join('|') === GO, 'start: logged out: one question, with the warning');
    r = await start('admin', null, [true]);
    assert(r.asks.length === 1 && !/limit/.test(r.asks[0]) && r.posts.join('|') === GO, 'start: planned time unknown or too slow to load: the question as before');
    r = await start('admin', 3600, [true], { twice: true });
    assert(r.asks.length === 1 && r.posts.join('|') === GO, 'start: a second tap while the plan is read asks nothing twice');
    r.c.window.kcConfirm = () => { r.asks.push('again'); return Promise.resolve(false); };
    r.c.proceedToStart(4, 'Glaze');
    await new Promise((q) => setTimeout(q, 20));
    assert(r.asks.length === 2, 'start: a later tap asks again');
  }
  console.log(failed ? failed + ' FAILED' : 'all passed');
  process.exit(failed ? 1 : 0);
})();

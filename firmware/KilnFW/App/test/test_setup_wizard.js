/* Node-only test harness for setup_wizard_page.html's stepper state machine
 * (SETUP_WIZARD.md, implementation step 3): computeStepState(),
 * mergeAllSteps(), computeCompleteness(), pickResumeStep().
 *
 * Same extraction technique test_guided_flow.js uses for
 * safety_commissioning_page.html: pull the page's real inline <script> out
 * of the HTML and run it in a Node vm context, so the functions under test
 * are the actual page functions, not a reimplementation of what they are
 * supposed to do.
 *
 * Run: node firmware/KilnFW/App/test/test_setup_wizard.js
 * Exit code 0 on all-pass, 1 otherwise.
 */
'use strict';
const fs = require('fs');
const vm = require('vm');

const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const PAGE_PATH = resolveDriverFile(resolveDriversDir(__dirname), 'setup_wizard_page.html');

function extractInlineScript(html) {
  const noComments = html.replace(/<!--[\s\S]*?-->/g, (m) => m.replace(/[^\n]/g, ' '));
  const re = /<script(?![^>]*\bsrc=)[^>]*>([\s\S]*?)<\/script>/gi;
  let m;
  let best = null;
  while ((m = re.exec(noComments))) {
    // Same "take the longest script-without-src block" rule test_guided_flow.js
    // uses -- this page also has a tiny early-theme IIFE ahead of the real one.
    if (!best || m[1].length > best.length) best = m[1];
  }
  if (!best) throw new Error('could not find the inline <script> block in ' + PAGE_PATH);
  return best;
}

function makeElement(id) {
  const listeners = {};
  return {
    id: id || '', value: '', textContent: '', innerHTML: '', className: '', hidden: false,
    style: {}, dataset: {},
    classList: { add() {}, remove() {}, toggle() {}, contains() { return false; } },
    children: [],
    addEventListener(type, fn) { (listeners[type] = listeners[type] || []).push(fn); },
    appendChild(child) { this.children.push(child); return child; },
    setAttribute() {}, getAttribute() { return null; }, removeAttribute() {},
    querySelectorAll() { return []; }, querySelector() { return null; },
  };
}

function makeDocument() {
  const byId = new Map();
  return {
    getElementById(id) {
      if (!byId.has(id)) byId.set(id, makeElement(id));
      return byId.get(id);
    },
    createElement() { return makeElement(); },
    addEventListener() {},
    querySelector() { return null; },
    querySelectorAll() { return []; },
    body: makeElement('body'),
    documentElement: makeElement('documentElement'),
  };
}

function makeFetch(responder) {
  return function fetch(url, opts) {
    const r = responder(url, opts);
    return Promise.resolve({ ok: r.ok, status: r.status, json: () => Promise.resolve(r.body), text: () => Promise.resolve(typeof r.body === 'string' ? r.body : JSON.stringify(r.body === undefined ? {} : r.body)) });
  };
}

function buildContext(fetchImpl, hash, documentOverride) {
  const document = documentOverride || makeDocument();
  const localStorageData = {};
  // hashListeners is captured on the sandbox so a test can simulate the
  // browser actually dispatching 'hashchange' (real gGoto() no longer
  // renders synchronously when the hash changes -- see gRenderNavCount
  // below -- it relies on this event to trigger the one real render).
  const hashListeners = [];
  const sandbox = {
    document,
    window: { kcEscapeHtml: (s) => String(s), location: { hash: hash || '', pathname: '/' } },
    location: { hash: hash || '', pathname: '/' },
    fetch: fetchImpl,
    localStorage: {
      getItem: (k) => (k in localStorageData ? localStorageData[k] : null),
      setItem: (k, v) => { localStorageData[k] = v; },
    },
    console,
    setInterval: (fn, ms) => { const t = setInterval(fn, ms); if (t.unref) t.unref(); return t; },
    clearInterval,
    setTimeout: (fn, ms) => { const t = setTimeout(fn, ms); if (t.unref) t.unref(); return t; },
    clearTimeout,
  };
  sandbox.window.document = document;
  // Real app.js kcUnit (unit 'c' until a test switches it) so the page's temperature fields work.
  const appSrc = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'app.js'), 'utf8');
  const ks = appSrc.indexOf('window.kcUnit = (function () {');
  const ke = appSrc.indexOf('\n  })();', ks) + '\n  })();'.length;
  sandbox.Event = function (t) { this.type = t; };
  sandbox.window.dispatchEvent = function () {};
  vm.createContext(sandbox);
  vm.runInContext(appSrc.slice(ks, ke), sandbox);
  { const kk = appSrc.indexOf('window.kcKiln = (function () {'); const ke2 = appSrc.indexOf('\n  })();', kk) + '\n  })();'.length; vm.runInContext(appSrc.slice(kk, ke2), sandbox); }
  { // the page gets the range table from commissioning_shared.js (a separate script in the browser)
    const cs = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'commissioning_shared.js'), 'utf8');
    const m = /global\.kcTcMaxC = \{[^}]*\};/.exec(cs);
    if (m) vm.runInContext('(function (global) { ' + m[0] + ' })(window);', sandbox);
  }
  sandbox.window.addEventListener = (type, fn) => { if (type === 'hashchange') hashListeners.push(fn); };
  sandbox.globalThis = sandbox;
  sandbox.__hashListeners = hashListeners;
  vm.createContext(sandbox);
  return sandbox;
}

function loadPageScript(fetchImpl, hash, documentOverride) {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  const code = extractInlineScript(html);
  const ctx = buildContext(fetchImpl, hash, documentOverride);
  if (ctx.document && !ctx.document.addEventListener) ctx.document.addEventListener = function () {};
  new vm.Script(code, { filename: 'setup_wizard_page.html (inline script)' }).runInContext(ctx);
  return ctx;
}

// Simulates the browser actually firing 'hashchange' after window.location.hash
// was assigned a NEW value -- gGoto() (setup_wizard_page.html) intentionally
// does not render synchronously in that case any more (§1 fix), it defers to
// this event, so a test driving real navigation must fire it by hand exactly
// once per hash assignment, same as a real browser would.
function fireHashChange(ctx) {
  ctx.__hashListeners.forEach((fn) => fn());
}

// Minimal scoped-selector fake DOM for testStep2SelectorScoped* below: models
// just enough of document.querySelector('#containerId .zonecard[data-zone="N"]')
// vs the unscoped '.zonecard[data-zone="N"]' to prove a scoped selector picks
// the right container's card even when another container has a same-indexed
// decoy earlier in document order (the exact §3 defect: an unscoped selector
// only worked by DOM ordering).
function makeScopedZoneDocument(cards) {
  function matches(card, sel) {
    const scoped = /^#(\S+)\s+(.*)$/.exec(sel);
    let containerReq = null, rest = sel;
    if (scoped) { containerReq = scoped[1]; rest = scoped[2]; }
    const zm = /\.zonecard\[data-zone="(\d+)"\]/.exec(rest);
    if (!zm) return false;
    if (containerReq && card.container !== containerReq) return false;
    return card.zone === parseInt(zm[1], 10);
  }
  function makeCardEl(card) {
    return {
      dataset: { zone: String(card.zone) },
      querySelectorAll(sel) {
        return [];
      },
      querySelector(sel) {
        if (sel === '.s2name') return { value: card.name || '' };
        if (sel === '.s2tc') return { value: card.tcValue == null ? '' : String(card.tcValue) };
        if (sel === '.s2kind') return card.kind ? { value: card.kind } : null;
        return null;
      },
    };
  }
  return {
    getElementById: () => makeElement(), addEventListener() {},
    querySelector(sel) {
      const found = cards.filter((c) => matches(c, sel));
      return found.length ? makeCardEl(found[0]) : null;
    },
    querySelectorAll: () => [],
    body: makeElement('body'), documentElement: makeElement('documentElement'),
  };
}

function runMicrotasks() {
  return new Promise((resolve) => setTimeout(resolve, 0));
}

// ---- Test scaffolding -------------------------------------------------
let passed = 0, failed = 0;
const failures = [];
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); }
  else { failed++; failures.push(label); console.log('FAIL: ' + label); }
}

function readinessOf(items) { return { items }; }
function item(key, status, detail) { return { key: key, label: key, status: status, detail: detail || '' }; }

// A fetch stub that never actually gets called by these tests -- all pure-
// function tests below call computeStepState/mergeAllSteps/computeCompleteness/
// pickResumeStep directly off the loaded context, not through loadAll()'s
// fetch chain.
const noopFetch = makeFetch(() => ({ ok: true, status: 200, body: { items: [] } }));

(function testPureFunctionsReachable() {
  const ctx = loadPageScript(noopFetch);
  ['computeStepState', 'mergeAllSteps', 'computeCompleteness', 'pickResumeStep', 'WIZARD_STEPS']
    .forEach((name) => {
      assert(ctx[name] !== undefined, name + '() is reachable from the extracted script');
    });
})();

// ---- done/pending/skipped/regressed rendering --------------------------
(function testStepStates() {
  const ctx = loadPageScript(noopFetch);
  const step = { id: 6, title: 'Zone limits', readinessKeys: ['guard_max_temp'], safety: true };

  const pendingByKey = { guard_max_temp: item('guard_max_temp', 'not_done', 'zone 1 has no ceiling') };
  const pending = ctx.computeStepState(step, undefined, pendingByKey);
  assert(pending.state === 'pending', 'no stored state + not_done readiness -> pending');

  const doneByKey = { guard_max_temp: item('guard_max_temp', 'ok') };
  const done = ctx.computeStepState(step, { state: 'done' }, doneByKey);
  assert(done.state === 'done', 'stored done + readiness ok -> done');

  const skipped = ctx.computeStepState(step, { state: 'skipped', note: 'deferred' }, doneByKey);
  assert(skipped.state === 'skipped', 'stored skipped stays skipped when readiness is ok');
  assert(skipped.detail === 'deferred', 'skipped detail carries the stored note');

  // ---- THE core anti-drift property: stored done + readiness now not_done
  // must render REGRESSED, never done.
  const regressed = ctx.computeStepState(step, { state: 'done' }, pendingByKey);
  assert(regressed.state === 'regressed', 'stored done + readiness not_done -> REGRESSED, not done');
  assert(/maximum temperature/.test(regressed.detail), 'regressed detail names the offending readiness item');
})();

// ---- readiness overriding stored state (both directions) --------------
(function testReadinessOverridesStored() {
  const ctx = loadPageScript(noopFetch);
  const step = { id: 1, title: 'Network', readinessKeys: ['network'], safety: false };

  // Never visited in the wizard (no stored entry at all), but the board
  // already reports it configured -- readiness alone should be enough.
  const neverVisitedButOk = ctx.computeStepState(step, undefined, { network: item('network', 'ok') });
  assert(neverVisitedButOk.state === 'check' && neverVisitedButOk.detail === '', 'ruling 5: unvisited step with ok readiness is state check (not done); the word is said once, by the pill');

  // A step with no mapped readiness key at all (e.g. step 0) must never be
  // forced to "done" by the (vacuous) allOkOrOff check.
  const noKeysStep = { id: 0, title: 'Welcome', readinessKeys: [], safety: false };
  const noKeys = ctx.computeStepState(noKeysStep, undefined, {});
  assert(noKeys.state === 'pending', 'a step with no readiness keys and no stored state stays pending');
})();

// ---- resume-after-reload -------------------------------------------------
(function testResumeAfterReload() {
  const ctx = loadPageScript(noopFetch);
  const progress = { version: 1, steps: { '0': { state: 'done' }, '1': { state: 'done' } } };
  const readiness = readinessOf([item('network', 'ok'), item('thermo_count', 'not_done', 'no zones yet')]);
  const merged = ctx.mergeAllSteps(progress, readiness);
  const resumeTarget = ctx.pickResumeStep(merged);
  assert(resumeTarget === 2, 'resume picks the first pending/regressed step (2: thermocouples), got ' + resumeTarget);

  // Simulate "across browser sessions and reboots": a second, independent
  // load with the SAME board state (a fresh progress fetch, no in-memory
  // carryover) must resume at the same place.
  const ctx2 = loadPageScript(noopFetch);
  const merged2 = ctx2.mergeAllSteps(progress, readiness);
  assert(ctx2.pickResumeStep(merged2) === resumeTarget, 'resume target is stable across independent loads');
})();

// ---- completeness gate: refuses while items are outstanding ------------
(function testCompletenessGate() {
  const ctx = loadPageScript(noopFetch);
  const allOkReadiness = readinessOf(
    ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), [])
  );
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.map((s) => [String(s.id), { state: 'done' }])),
  };
  const mergedAllDone = ctx.mergeAllSteps(allDoneProgress, allOkReadiness);
  const gateOk = ctx.computeCompleteness(mergedAllDone, allOkReadiness);
  assert(gateOk.complete === true, 'gate reports complete when every readiness item is ok');

  // One outstanding item -> must refuse.
  const oneOutstanding = readinessOf(
    ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), [])
  );
  oneOutstanding.items[0] = item(oneOutstanding.items[0].key, 'not_done', 'still outstanding');
  const mergedOutstanding = ctx.mergeAllSteps(allDoneProgress, oneOutstanding);
  const gateBlocked = ctx.computeCompleteness(mergedOutstanding, oneOutstanding);
  assert(gateBlocked.complete === false, 'gate refuses complete with one outstanding not_done item');
  assert(gateBlocked.reasons.length > 0, 'gate names at least one reason when refusing');

  // A skipped SAFETY-relevant step must also block, even with readiness
  // otherwise all-ok.
  const safetySkippedProgress = JSON.parse(JSON.stringify(allDoneProgress));
  safetySkippedProgress.steps['7'] = { state: 'skipped', note: 'deferred' };
  const mergedSafetySkipped = ctx.mergeAllSteps(safetySkippedProgress, allOkReadiness);
  const gateSafetyBlocked = ctx.computeCompleteness(mergedSafetySkipped, allOkReadiness);
  assert(gateSafetyBlocked.complete === false, 'gate refuses complete when a safety-relevant step is skipped');

  // A skipped NON-safety step (deliberately_off-equivalent choice, e.g.
  // authentication) must NOT block completion by itself. (Former step 11,
  // "Coupling matrix (optional)", was this test's original example, but was
  // removed from WIZARD_STEPS 2026-09-19 -- its info is now folded into step
  // 10's own render -- so it can no longer stand in here: mergeAllSteps()
  // only iterates the live WIZARD_STEPS table, and a stray progress.steps['11']
  // is simply never read, which would make this assertion vacuous. Step id 10
  // (authentication, renumbered 13 -> 12 -> 11 -> 10 across three changes)
  // is the same shape -- safety:false, no readinessKeys.)
  const nonSafetySkippedProgress = JSON.parse(JSON.stringify(allDoneProgress));
  nonSafetySkippedProgress.steps['10'] = { state: 'skipped', note: 'not needed' };
  const mergedNonSafetySkipped = ctx.mergeAllSteps(nonSafetySkippedProgress, allOkReadiness);
  const gateNonSafetyOk = ctx.computeCompleteness(mergedNonSafetySkipped, allOkReadiness);
  assert(gateNonSafetyOk.complete === true, 'skipping a non-safety step (id 10: authentication) does not block completion');
})();

// ---- Owner decision 2026-09-09: /api/readiness is now a REAL firing gate
// (readiness_gate.c/.h), blocking on safety_trip, recovery_mode, crash_report
// and estop_verified with NO override. The wizard must consume that SAME
// predicate -- computeCompleteness() already iterates every item in the raw
// /api/readiness response, not just the keys any WIZARD_STEPS entry declares,
// so a whole-board item none of the 13 steps track (crash_report,
// recovery_mode, safety_trip, estop_verified, safety_context, cfg_fs) still
// blocks "Setup complete" the instant readiness_http.c reports it not_done --
// there is no second, wizard-owned copy of "is this board allowed to fire" to
// drift from readiness_gate's. This is not hypothetical: the bench board's
// live /api/readiness right now reports crash_report=not_done (an
// unacknowledged panic from today's profile_executor task) and
// estop_verified=not_done, neither of which any wizard step maps to.
(function testGateBlocksOnUnmappedFiringGateItem() {
  const ctx = loadPageScript(noopFetch);
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.map((s) => [String(s.id), { state: 'done' }])),
  };
  // Every step-tracked key is 'ok', but readiness ALSO reports the four real
  // firing-gate items (readiness_gate.h's READINESS_GATE_KEY_* strings) plus
  // two other whole-board items no step maps to -- exactly the bench shape.
  const stepKeyItems = ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), []);
  const readinessWithCrash = readinessOf(stepKeyItems.concat([
    item('recovery_mode', 'ok'),
    item('safety_trip', 'ok'),
    Object.assign(item('crash_report', 'not_done', 'unacknowledged crash on record (IllegalInstruction, task profile_executo)'),
      { class: 'runtime', fix_url: '/diagnostics' }),
    item('estop_verified', 'not_done', 'never confirmed'),
  ]));
  const merged = ctx.mergeAllSteps(allDoneProgress, readinessWithCrash);
  const gate = ctx.computeCompleteness(merged, readinessWithCrash);
  assert(gate.complete === false,
    'an unmapped not_done firing-gate item (crash_report) blocks "Setup complete" even with all 13 steps done');
  assert(!gate.reasons.some((r) => /crash_report/.test(r.text)) && gate.runtime.some((r) => r.key === 'crash_report'),
    'crash_report is runtime state (owner 2026-12-18): a runtime notice, not a setup reason');
  assert(/href="\/diagnostics"/.test(ctx.runtimeNoticeHtml(gate.runtime)), 'crash_report notice links /diagnostics');
  assert(gate.reasons.some((r) => /emergency stop has not been tested yet\. Setup, step 9\./.test(r.text) && r.step_id === 11),
    'the refusal also names estop_verified independently -- both real gate blockers surface, not just the first');

  // And the inverse: once every item (step-tracked AND whole-board) reads
  // ok/deliberately_off, completion is granted -- proves the block above was
  // this test's fixture, not some unrelated always-false path.
  const readinessAllClear = readinessOf(stepKeyItems.concat([
    item('recovery_mode', 'ok'), item('safety_trip', 'ok'),
    item('crash_report', 'ok'), item('estop_verified', 'ok'),
  ]));
  const mergedClear = ctx.mergeAllSteps(allDoneProgress, readinessAllClear);
  const gateClear = ctx.computeCompleteness(mergedClear, readinessAllClear);
  assert(gateClear.complete === true, 'once the firing-gate items also clear, completion is granted');
})();

// ---- Review 2026-09-08 (docs/audits/setup_wizard_review_2026-09-08.md) §2a/
// §2c: an unreachable or truncated /api/readiness must render UNKNOWN and
// must never be able to read as "Setup complete". Before this fix,
// loadAll()'s { items: [] } fallback iterated to zero reasons in
// computeCompleteness() and the gate painted green on a kiln that could not
// even be asked. See the standalone negative-test proof further down for
// the "make it fail on purpose" half of this requirement.
(function testUnreachableReadinessNeverReadsComplete() {
  const ctx = loadPageScript(noopFetch);
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.map((s) => [String(s.id), { state: 'done' }])),
  };
  const unreachable = readinessOf([]); // exactly loadAll()'s fetchJsonOr fallback shape
  const merged = ctx.mergeAllSteps(allDoneProgress, unreachable);
  const gate = ctx.computeCompleteness(merged, unreachable);
  assert(gate.complete === false, 'unreachable readiness (empty item list) never reads as complete, ' +
    'even with every step stored done');
  assert(gate.reasons.some((r) => /not known whether setup is complete/.test(r.text)),
    'unreachable readiness: the gate names the checklist as unreadable, not as "nothing outstanding"');
})();

(function testTruncatedChecklistRendersUnknownNotStoredState() {
  const ctx = loadPageScript(noopFetch);
  // A step that declares a readiness key, but that key never made it into
  // this readiness response (readiness_http.c's append_item() dropped it) --
  // simulates a truncated checklist rather than a total fetch failure.
  const step = { id: 6, title: 'Zone limits', readinessKeys: ['guard_max_temp'], safety: true };
  const truncated = ctx.computeStepState(step, { state: 'done' }, {}); // key absent from byKey entirely
  assert(truncated.state === 'unknown',
    'a step whose readiness key never resolved renders unknown, not the stored "done"');

  // Same fixture through the full merge/gate path: an unknown step must
  // also block "setup complete", not just render an odd pill.
  const merged = ctx.mergeAllSteps(
    { version: 1, steps: { '6': { state: 'done' } } },
    readinessOf([]) // guard_max_temp and guard_cross_zone both missing
  );
  const gate = ctx.computeCompleteness(merged, readinessOf([]));
  assert(gate.complete === false, 'a merged step in the unknown state blocks completion');
})();

// §2b: an item that has gone cannot_yet (a prerequisite this step depended
// on was lost) is a regression exactly like not_done -- computeStepState()
// previously tested only anyNotDone, so a stored "done" survived a
// cannot_yet readiness answer and rendered DONE.
(function testCannotYetRegressesStoredDone() {
  const ctx = loadPageScript(noopFetch);
  const step = { id: 6, title: 'Zone limits', readinessKeys: ['guard_max_temp'], safety: true };
  const cannotYetByKey = { guard_max_temp: item('guard_max_temp', 'cannot_yet', 'thermo_count now 0') };
  const result = ctx.computeStepState(step, { state: 'done' }, cannotYetByKey);
  assert(result.state === 'regressed',
    'stored done + readiness now cannot_yet -> REGRESSED, matching the not_done case');
  assert(/maximum temperature/.test(result.detail), 'cannot_yet regression detail names the offending item');
})();

// ---- Steps 0-3 content: pure validators (implementation steps 4-5) ------
(function testStep1Validation() {
  const ctx = loadPageScript(noopFetch);
  const ok = ctx.validateStep1({ tz: 'EST5EDT,M3.2.0,M11.1.0', unit: 'C' });
  assert(ok.valid === true, 'step1: a real POSIX TZ rule + a unit validates');

  const empty = ctx.validateStep1({ tz: '', unit: 'C' });
  assert(empty.valid === false, 'step1: empty tz is refused');

  const iana = ctx.validateStep1({ tz: 'America/Chicago', unit: 'C' });
  assert(iana.valid === false, 'step1: an IANA zone name (not POSIX TZ) is refused');

  const noUnit = ctx.validateStep1({ tz: 'EST5EDT,M3.2.0,M11.1.0', unit: '' });
  assert(noUnit.valid === false, 'step1: missing unit choice is refused');
})();

(function testStep2Validation() {
  const ctx = loadPageScript(noopFetch);
  const ok = ctx.validateStep2(2, [{ thermo_mask: 1 }, { thermo_mask: 2 }]);
  assert(ok.valid === true, 'step2: every zone within thermoCount has a channel assigned -> valid');

  const unassigned = ctx.validateStep2(2, [{ thermo_mask: 1 }, { thermo_mask: 0 }]);
  assert(unassigned.valid === false, 'step2: a zone with thermo_mask 0 is refused');
  assert(/Zone 2/.test(unassigned.errors[0]), 'step2: error names the offending zone');

  const badCount = ctx.validateStep2(0, []);
  assert(badCount.valid === false, 'step2: thermoCount 0 is refused (must be >=1 to proceed)');

  const tooMany = ctx.validateStep2(ctx.THERMO_COUNT_MAX + 1, []);
  assert(tooMany.valid === false, 'step2: thermoCount above THERMO_COUNT_MAX is refused');
})();

(function testStep3Validation() {
  const ctx = loadPageScript(noopFetch);
  const ok = ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: 0 }], -50.0, 50.0);
  assert(ok.valid === true, 'step3: a real tc_type code + an in-range offset validates');

  const badType = ctx.validateStep3(1, [{ tc_type: 99, cal_offset_c: 0 }], -50.0, 50.0);
  assert(badType.valid === false, 'step3: an out-of-range tc_type code is refused');

  const badOffset = ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: 999 }], -50.0, 50.0);
  assert(badOffset.valid === false, 'step3: an out-of-bound cal_offset_c is refused');

  const nanOffset = ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: NaN }], -50.0, 50.0);
  assert(nanOffset.valid === false, 'step3: NaN cal_offset_c is refused');
})();

(function testStep3SheathTau() {
  const ctx = loadPageScript(noopFetch);
  const v = (t) => ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: 0, tc_sheath_tau_s: t }], -50.0, 50.0).valid;
  assert(v(0) && v(60) && v(600), 'step3: sheath tau 0/60/600 accepted');
  assert(!v(601) && !v(-1) && !v(NaN) && !v(59.5) && !v('60'), 'step3: sheath tau out of range/non-integer refused');
  assert(ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: 0 }], -50.0, 50.0).valid, 'step3: absent sheath tau is not an error');
  assert(ctx.SHEATH_TAU_MIN_S === 0 && ctx.SHEATH_TAU_MAX_S === 600 && ctx.SHEATH_TAU_TUBED_DEFAULT_S === 60,
    'step3: sheath tau bounds/default');
  const base = { name: 'Z', cal_offset_c: 0 };
  // HWINDOW-G3: executed clamp of a stored long heater window (not a source regex).
  const hq = (w, on, off) => ctx.zoneToPostParams({ heater_window_ms: w, heater_min_on_ms: on, heater_min_off_ms: off }, 0).join('&');
  const hl = hq(180000, 30000, 45000);
  assert(/z0_window=60000(&|$)/.test(hl) && /z0_minon=20000(&|$)/.test(hl) && /z0_minoff=20000(&|$)/.test(hl),
    'zoneToPostParams: stored 180000/30000/45000 re-posts as 60000/20000/20000');
  const hk = hq(60000, 15000, 12000);
  assert(/z0_window=60000(&|$)/.test(hk) && /z0_minon=15000(&|$)/.test(hk) && /z0_minoff=12000(&|$)/.test(hk),
    'zoneToPostParams: a 60000 window keeps its own min on/off');
  const q0 = ctx.zoneToPostParams(base, 0).join('&');
  assert(q0.indexOf('sheath_tau') < 0, 'zoneToPostParams: absent tau is omitted (preserved), never replayed as 0');
  const q1 = ctx.zoneToPostParams(Object.assign({}, base, { tc_sheath_tau_s: 180 }), 0).join('&');
  assert(q1.indexOf('z0_sheath_tau=180') >= 0, 'zoneToPostParams: tau from GET is echoed');
  const q2 = ctx.zoneToPostParams(Object.assign({}, base, { tc_sheath_tau_s: 0 }), 0).join('&');
  assert(q2.indexOf('z0_sheath_tau=0') >= 0, 'zoneToPostParams: tau 0 is echoed');
  const bare = ctx.step3SheathHtml(0, { tc_sheath_tau_s: 0 });
  assert(/value="" selected>Choose/.test(bare) && /value="60">Yes, a normal tube/.test(bare), 'step3: an unsaved answer shows Choose..., three answers offered');
  const bareSaved = ctx.step3SheathHtml(0, { tc_sheath_tau_s: 0 }, true);
  assert(/value="0" selected>No, bare/.test(bareSaved), 'step3: saved bare TC shows the bare answer');
  const tubed = ctx.step3SheathHtml(0, { tc_sheath_tau_s: 240 });
  const tubedSaved = ctx.step3SheathHtml(0, { tc_sheath_tau_s: 240 }, true);
  assert(/value="adv" selected/.test(tubedSaved) && /value="240"/.test(tubedSaved), 'step3: a stored other value is kept under Advanced');
  assert(/Advanced/.test(tubed) && /only if you measured it/.test(tubed), 'step3: the odd value lives under Advanced');
})();

// ---- Task requirement 4 / plan section 2: 0 means UNSET for max_temp_c and
// max_ramp_c_per_hr (settled in 1fc9b1dd), never a valid commissioned limit.
// isZoneCommissioned() is the single place this rule lives for the wizard;
// step 2's zone cards render its badge off this exact function.
(function testZoneLimitsZeroMeansUnset() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.formatZoneLimitC(0) === 'not set', 'formatZoneLimitC(0) reads as NOT SET, never as "0°C"');
  assert(ctx.formatZoneLimitC(1250) === '1250°C', 'formatZoneLimitC renders a real limit with its value');

  assert(ctx.isZoneCommissioned({ max_temp_c: 1250, max_ramp_c_per_hr: 200 }) === true,
    'a zone with both limits set is commissioned');
  assert(ctx.isZoneCommissioned({ max_temp_c: 0, max_ramp_c_per_hr: 200 }) === false,
    'a zone with max_temp_c still 0 is NOT commissioned, even with a ramp limit set');
  assert(ctx.isZoneCommissioned({ max_temp_c: 1250, max_ramp_c_per_hr: 0 }) === false,
    'a zone with max_ramp_c_per_hr still 0 is NOT commissioned, even with a temp limit set');
})();

// ---- Step 4 (zone type) validation -------------------------------------
(function testStep4Validation() {
  const ctx = loadPageScript(noopFetch);
  const heaterOnly = ctx.validateStep4([{ zone_type: 0 }]);
  assert(heaterOnly.valid === true, 'step4: a heater zone needs no on/off fields at all');

  const validOnOff = ctx.validateStep4([{ zone_type: 1, hyst_c: 2.0, min_on_s: 30, min_off_s: 30 }]);
  assert(validOnOff.valid === true, 'step4: an on/off zone with in-range hyst/min-on/min-off validates');

  const badHyst = ctx.validateStep4([{ zone_type: 1, hyst_c: 0, min_on_s: 30, min_off_s: 30 }]);
  assert(badHyst.valid === false, 'step4: on/off hysteresis below 0.5 is refused');

  const badMinOn = ctx.validateStep4([{ zone_type: 1, hyst_c: 2.0, min_on_s: 0, min_off_s: 30 }]);
  assert(badMinOn.valid === false, 'step4: on/off min_on_s of 0 is refused (1-3600)');

  assert(/stalled/.test(ctx.ZONE_TYPE_CONSEQUENCE_TEXT) &&
    /adding no heat/.test(ctx.ZONE_TYPE_CONSEQUENCE_TEXT),
    'step4: the reused consequence text names the disabled guards and the zeroed coupling row/column');
})();

// ---- Step 5 (relay assignment) validation, including the on/off-vs-cap
// interaction (bf1db47f: on/off zones count toward max_simultaneous_relays
// and are suppressed last) -------------------------------------------------
(function testStep5Validation() {
  const ctx = loadPageScript(noopFetch);
  const ok = ctx.validateStep5([{ zone_type: 0 }, { zone_type: 1 }], 2);
  assert(ok.valid === true, 'step5: one on/off zone within a cap of 2 validates');

  const capExceeded = ctx.validateStep5([{ zone_type: 1 }, { zone_type: 1 }, { zone_type: 1 }], 2);
  assert(capExceeded.valid === false, 'step5: 3 on/off zones alone exceeding a cap of 2 is refused');
  assert(/on\/off device/.test(capExceeded.errors[0]) && /Raise that number/.test(capExceeded.errors[0]), 'step5: the refusal says on/off devices count toward the cap and what to do');

  const unlimitedOk = ctx.validateStep5([{ zone_type: 1 }, { zone_type: 1 }, { zone_type: 1 }], 0);
  assert(unlimitedOk.valid === true, 'step5: cap 0 (unlimited) never refuses on the on/off count');

  assert(ctx.RELAY_COUNT_MAX === 4, 'step5: all four ESP relays are always offered');
  assert(fs.readFileSync(PAGE_PATH, 'utf8').indexOf("'relay_count=' + RELAY_COUNT_MAX,") >= 0, 'step5: the zones POST always carries relay_count=4 (hardware count)');
})();

// ---- Step 6 (zone commissioning limits): 0-means-unset refusal AND the
// abs-max-vs-Pico-ceiling relationship (requirement 3) -------------------
(function testStep6Validation() {
  const ctx = loadPageScript(noopFetch);
  const ok = ctx.validateStep6([{ zone_type: 0, max_temp_c: 1200, max_ramp_c_per_hr: 200 }], null);
  assert(ok.valid === true, 'step6: a fully-commissioned heater zone with no known Pico ceiling validates');

  const unsetTemp = ctx.validateStep6([{ zone_type: 0, max_temp_c: 0, max_ramp_c_per_hr: 200 }], null);
  assert(unsetTemp.valid === false, 'step6: max_temp_c left at 0 is refused (1fc9b1dd)');

  const unsetRamp = ctx.validateStep6([{ zone_type: 0, max_temp_c: 1200, max_ramp_c_per_hr: 0 }], null);
  assert(unsetRamp.valid === false, 'step6: max_ramp_c_per_hr left at 0 on a heater zone is refused');

  const onOffNoRampNeeded = ctx.validateStep6([{ zone_type: 1, max_temp_c: 800, max_ramp_c_per_hr: 0 }], null);
  assert(onOffNoRampNeeded.valid === true, 'step6: an on/off zone needs no ramp rate (not PID/ramped)');

  const onOffStillNeedsMaxTemp = ctx.validateStep6([{ zone_type: 1, max_temp_c: 0, max_ramp_c_per_hr: 0 }], null);
  assert(onOffStillNeedsMaxTemp.valid === false, 'step6: an on/off zone still needs a real max_temp_c');

  // Ruling 1: the limits step never refuses a zone max for exceeding the safety ceiling (the board raises it).
  const aboveCeiling = ctx.validateStep6([{ zone_type: 0, max_temp_c: 1300, max_ramp_c_per_hr: 200 }], 1200);
  assert(aboveCeiling.valid === true, 'ruling 1: step6 accepts a zone max above the current safety ceiling');
  const overRange = ctx.validateStep6([{ zone_type: 0, max_temp_c: 2600, max_ramp_c_per_hr: 200 }], 1200);
  assert(overRange.valid === false, 'step6: a zone max above 2500 C is refused');
  const lowMax = ctx.validateStep6([{ zone_type: 0, max_temp_c: 50, max_ramp_c_per_hr: 200 }], 1200);
  assert(lowMax.valid === false, 'step6: a zone max under 100 C is refused');
})();

// ---- getAbsMaxTempC(): reads the Pico's abs_max_temp_c off GET
// /api/safety/commissioning's params[] (id 260) verbatim -- never a second,
// wizard-owned copy of the number, and never confuses "unset"/"unknown"
// with a real 0. -----------------------------------------------------------
(function testGetAbsMaxTempC() {
  const ctx = loadPageScript(noopFetch);
  const set = ctx.getAbsMaxTempC({ params: [{ id: 260, name: 'abs_max_temp_c', set: true, value: 1250 }] });
  assert(set === 1250, 'getAbsMaxTempC reads a set value straight off params[]');

  const unset = ctx.getAbsMaxTempC({ params: [{ id: 260, name: 'abs_max_temp_c', set: false }] });
  assert(unset === null, 'getAbsMaxTempC returns null (not 0) when the Pico field is unset');

  const missing = ctx.getAbsMaxTempC({ params: [] });
  assert(missing === null, 'getAbsMaxTempC returns null when the field is absent entirely');

  const noCommissioning = ctx.getAbsMaxTempC(null);
  assert(noCommissioning === null, 'getAbsMaxTempC returns null when GET /api/safety/commissioning itself failed');
})();

// ---- Identification-round-trip regression (2026-09-08 hazard report):
// zones_http_post_parse.c treats z%u_k/z%u_tau/z%u_deadtime as
// OMIT-DELETES -- a submission that doesn't name them zeroes the measured
// plant model. Steps 2 and 3 originally hand-built a short params list
// containing only the field(s) each screen edits and POSTed that alone,
// which would have wiped model identification (and tripped required-field
// 400s on relay_mask/kp/ki/kd/etc) on a real board. The fix routes both
// steps through the same submitZonesConfig()/zoneToPostParams() helper
// steps 4-6 already used; these tests assert the POST body actually carries
// the identification fields through when only an UNRELATED field changes,
// by driving submitZonesConfig() directly (the same call step 2/3's commit
// handlers now make) and by simulating each handler's own merge logic. ----
(function testSubmitZonesConfigEchoesIdentification() {
  let capturedBody = null;
  const ctx = loadPageScript(makeFetch((url, opts) => {
    if (opts && opts.body) capturedBody = opts.body;
    return { ok: true, status: 200, body: {} };
  }));
  const data = {
    thermo_count: 1, relay_count: 1, max_simultaneous_relays: 0, continue_on_zone_trip: false,
    timing_profiles: [{ name: 'Profile 0' }],
    zones: [{
      name: 'Zone 1', relay_mask: 1, thermo_mask: 1, tc_type: 3, cal_offset_c: 0,
      pid_kp: 10, pid_ki: 1, pid_kd: 0, control_mode: 0, max_ramp_c_per_hr: 100,
      sanity_rate_c_per_min: 5, max_temp_c: 1200, min_temp_c: -20,
      heater_window_ms: 0, heater_min_on_ms: 0, heater_min_off_ms: 0, timing_profile: 0,
      model_k_dc: 42.5, model_tau_s: 600, model_dead_time_s: 30,
    }],
  };
  ctx.submitZonesConfig(data, data.zones);
  assert(capturedBody !== null, 'submitZonesConfig posts a body');
  assert(/z0_k=42\.5/.test(capturedBody), 'submitZonesConfig echoes the measured model K');
  assert(/z0_tau=600/.test(capturedBody), 'submitZonesConfig echoes the measured model tau');
  assert(/z0_deadtime=30/.test(capturedBody), 'submitZonesConfig echoes the measured model dead time');
})();

// Step 2's own merge logic (name/thermo_mask edited, everything else --
// including the model fields -- must survive from the GET-returned zone).
(function testStep2MergePreservesIdentification() {
  let capturedBody = null;
  const ctx = loadPageScript(makeFetch((url, opts) => {
    if (opts && opts.body) capturedBody = opts.body;
    return { ok: true, status: 200, body: {} };
  }));
  const data = {
    thermo_count: 1, relay_count: 1, timing_profiles: [{ name: 'Profile 0' }],
    zones: [{
      name: 'Old Name', relay_mask: 1, thermo_mask: 1, tc_type: 3, cal_offset_c: 0,
      pid_kp: 10, pid_ki: 1, pid_kd: 0, control_mode: 0, max_ramp_c_per_hr: 100,
      sanity_rate_c_per_min: 5, max_temp_c: 1200, min_temp_c: -20,
      heater_window_ms: 0, heater_min_on_ms: 0, heater_min_off_ms: 0, timing_profile: 0,
      model_k_dc: 42.5, model_tau_s: 600, model_dead_time_s: 30,
    }],
  };
  const zones = data.zones;
  const liveZones = [{ name: 'New Name', thermo_mask: 2 }]; // step2ReadCurrentZones()'s own shape
  const thermoCountNow = 1;
  const dataCopy = Object.assign({}, data);
  dataCopy.thermo_count = thermoCountNow;
  const mergedZones = [];
  for (let mi = 0; mi < thermoCountNow; mi++) {
    const copy = Object.assign({}, zones[mi] || {});
    copy.name = liveZones[mi].name;
    copy.thermo_mask = liveZones[mi].thermo_mask;
    mergedZones.push(copy);
  }
  ctx.submitZonesConfig(dataCopy, mergedZones);
  assert(/z0_name=New\+Name/.test(capturedBody) || /z0_name=New%20Name/.test(capturedBody),
    'step2 merge: the edited field (name) is applied');
  assert(/z0_thermo_mask=2/.test(capturedBody), 'step2 merge: the edited field (thermo_mask) is applied');
  assert(/z0_k=42\.5/.test(capturedBody), 'step2 merge: model K survives an unrelated (name/thermo_mask) step commit');
  assert(/z0_tau=600/.test(capturedBody), 'step2 merge: model tau survives an unrelated step commit');
  assert(/z0_deadtime=30/.test(capturedBody), 'step2 merge: model dead time survives an unrelated step commit');
})();

// ---- Step 8: CT mapping validation (this pass) ------------------------
(function testValidateStep8() {
  const ctx = loadPageScript(noopFetch);
  const notInstalled = ctx.validateStep8(0, null, 0, []);
  assert(notInstalled.valid, 'step8: ct_installed=0 needs no mapping validation at all');

  const noTopology = ctx.validateStep8(1, null, 0, []);
  assert(!noTopology.valid, 'step8: ct_installed=1 with no topology set is refused');

  const perZoneOk = ctx.validateStep8(1, 0, 0x3, [0, 1]); // CT0->zone0, CT1->zone1
  assert(perZoneOk.valid, 'step8: per-zone topology, distinct zones per CT is valid');

  const perZoneClash = ctx.validateStep8(1, 0, 0x3, [0, 0]); // both CTs -> zone0
  assert(!perZoneClash.valid, 'step8: per-zone topology, two CTs mapped to the same zone is refused');
  assert(/both read Relay0 \(K3\/J8\)/.test(perZoneClash.errors[0]), 'step8: the clash names the relay');

  const summedOk = ctx.validateStep8(1, 1, 0x3, [0, 0]); // summed: same zone id on multiple CTs is fine
  assert(summedOk.valid, 'step8: summed topology tolerates the same zone id on multiple CT channels');
})();

// ---- Step 8: validateStep8() must consult committed_mask/committed_zone
// too, not only the sweep-measured mask -- a channel a previous session
// already committed but never re-swept this session must still count as
// mapped (mask | committed_mask), and a channel known to BOTH sources that
// disagrees on zone must block until the operator re-commits. ------------
(function testValidateStep8ConsultsCommittedMask() {
  const ctx = loadPageScript(noopFetch);

  // CT0 only known via committed_mask (never swept this session) -- must
  // still count as mapped, not be treated as absent.
  const committedOnly = ctx.validateStep8(1, 0, 0x0, [], 0x1, [2]);
  assert(committedOnly.valid,
    'step8: a channel known only via committed_mask (not the sweep) is still recognized as mapped');

  // CT0 known via BOTH sources, same zone -- agreement, no error.
  const bothAgree = ctx.validateStep8(1, 0, 0x1, [1], 0x1, [1]);
  assert(bothAgree.valid, 'step8: sweep and committed agreeing on the same zone is not flagged');

  // CT0 known via BOTH sources, DIFFERENT zone -- must block and name both.
  const disagree = ctx.validateStep8(1, 0, 0x1, [0], 0x1, [2]);
  assert(!disagree.valid, 'step8: sweep vs committed disagreement on the same channel blocks the step');
  assert(/the check found Relay0 \(K3\/J8\)/.test(disagree.errors[0]), 'step8: disagreement names the sweep-measured zone');
  assert(/safety processor has Relay2 \(K2\/J4\) saved/.test(disagree.errors[0]),
    'step8: disagreement names the committed zone');
  assert(/sensor setup for it again/.test(disagree.errors[0]), 'step8: disagreement tells the operator to save the mapping again');

  // A channel with no committed_mask/committed_zone args at all (backward
  // compatibility with the pre-fix call shape) must not throw or misbehave.
  const noCommittedArgs = ctx.validateStep8(1, 0, 0x3, [0, 1]);
  assert(noCommittedArgs.valid, 'step8: omitting committed_mask/committed_zone entirely still validates correctly');

  // The union must actually be WALKED, not merely computed: two channels
  // known only through committed_mask/committed_zone (sweep arrays empty,
  // so every such channel sits past zoneForCh.length) that both claim the
  // same zone is exactly the per-zone clash this step exists to refuse.
  // Bounding the walk by zoneForCh alone made this pass vacuously.
  const committedOnlyClash = ctx.validateStep8(1, 0, 0x0, [], 0x3, [1, 1]);
  assert(!committedOnlyClash.valid,
    'step8: two committed-only channels claiming the same zone is refused, not skipped');
  assert(/both read Relay1 \(K5\/J11\)/.test(committedOnlyClash.errors[0]),
    'step8: the committed-only clash names the contested zone');

  // Same two channels, distinct zones -- must still pass.
  const committedOnlyOk = ctx.validateStep8(1, 0, 0x0, [], 0x3, [0, 1]);
  assert(committedOnlyOk.valid, 'step8: committed-only channels on distinct zones validate');

  // A mask bit with no usable zone behind it must be reported, never folded
  // into the duplicate-detection map as undefined (where two such channels
  // would read as a bogus clash on the same phantom zone).
  const maskWithoutZone = ctx.validateStep8(1, 0, 0x0, [], 0x3, [undefined, undefined]);
  assert(!maskWithoutZone.valid, 'step8: a mapped channel with no zone behind it is refused');
  assert(/no relay came back with it/.test(maskWithoutZone.errors[0]),
    'step8: a mapped channel with no zone says so plainly rather than naming a phantom zone');
})();

// L3: step 5 refuses two zones on one relay and names the contactor.
(function testStep5RelayOverlap() {
  const ctx = loadPageScript(noopFetch);
  const clash = ctx.validateStep5([{ relay_mask: 0x08 }, { relay_mask: 0x08 }], 0);
  assert(!clash.valid && /K1\/J3 is assigned to zone 1 and zone 2/.test(clash.errors[0]),
    'step5: two zones on relay bit 3 are refused and name K1/J3');
  assert(ctx.validateStep5([{ relay_mask: 0x01 }, { relay_mask: 0x06 }], 0).valid,
    'step5: disjoint relays validate');
})();

// M-A: contactor labels are bound to the right relay index, and 3 round-trips.
(function testCtRelayLabels() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.ctRelayLabel(0) === 'Relay0 (K3/J8)' && ctx.ctRelayLabel(1) === 'Relay1 (K5/J11)' &&
         ctx.ctRelayLabel(2) === 'Relay2 (K2/J4)' && ctx.ctRelayLabel(3) === 'Relay3 (K1/J3)',
    'step7: ct map labels follow relay bits 0..3 (K3/J8, K5/J11, K2/J4, K1/J3)');
  const r3 = ctx.validateStep8(1, 0, 0x0, [], 0x1, [3]);
  assert(r3.valid, 'step8: a committed map value of 3 (relay K1/J3) is valid and round-trips');
})();

// ---- Verify CT mapping (section of step 7): heat-required marking is not silently walkable past ----
(function testVerifyHeatWarningPresent() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/This heats the kiln/.test(html), 'verify: the page source names the heat warning verbatim');
  assert(/s7VerifyAck/.test(html), 'verify: an explicit presence/safety acknowledgement checkbox gates the start button');
  assert(/Closing this page does not stop it/.test(html), 'verify: closing the tab not stopping a running sweep is stated, not implied');
  assert(!/id: 8, title: 'CT mapping verification'/.test(html), 'verify: CT mapping verification is no longer a separate step');
})();

// Step 8 used to print "Verification complete." and post state 'done' for
// ANY sweep that reached state 'done', whether or not it had resolved a
// single CT channel -- a confident false statement about a safety-relevant
// commissioning step. On this bench every zone is expected to come out
// INCONCLUSIVE (a ~4 W fixture draws far too little current to attribute),
// so the all-inconclusive case below is the NORMAL case here, not an edge.
(function testStep9VerdictRefusesGreenWhenNothingResolved() {
  const ctx = loadPageScript(noopFetch);

  const nothing = ctx.ctVerifySweepVerdict({ state: 'done', zones_total: 3, ct_map_derived_mask: 0,
    ct_map_reason: 'no channel above the respond floor' });
  assert(nothing.resolved === false, 'step8 verdict: a done sweep that resolved NO channel is not a pass');
  assert(/could not tell which sensor/.test(nothing.text), 'step8 verdict: the inconclusive text says so plainly');
  assert(!/^Verification complete/.test(nothing.text),
    'step8 verdict: an inconclusive run never claims verification is complete');
  assert(/no channel above the respond floor/.test(nothing.text),
    'step8 verdict: the firmware reason is carried through, not swallowed');

  const partial = ctx.ctVerifySweepVerdict({ state: 'done', zones_total: 3, ct_map_derived_mask: 0x3 });
  assert(partial.resolved === false, 'step8 verdict: 2 of 3 zones resolved is still not a pass');

  const all = ctx.ctVerifySweepVerdict({ state: 'done', zones_total: 3, ct_map_derived_mask: 0x7 });
  assert(all.resolved === true, 'step8 verdict: a channel resolved for every zone is a pass');

  const noZones = ctx.ctVerifySweepVerdict({ state: 'done', zones_total: 0, ct_map_derived_mask: 0 });
  assert(noZones.resolved === false, 'step8 verdict: a sweep over zero zones proves nothing');

  const missing = ctx.ctVerifySweepVerdict({ state: 'done', zones_total: 3 });
  assert(missing.resolved === false,
    'step8 verdict: an absent ct_map_derived_mask is inconclusive, never a pass');

  const running = ctx.ctVerifySweepVerdict({ state: 'running', zones_total: 3, ct_map_derived_mask: 0x7 });
  assert(running.resolved === false, 'step8 verdict: only a finished sweep can be a pass');
})();

(function testVerifyInconclusiveDoesNotPersistDone() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(!/document\.getElementById\('s7VerifyOk'\)\.innerHTML = '<p class="wok">Verification complete\.<\/p>'/.test(html),
    'verify: the unconditional green verdict on state=done is gone');
  assert(/if \(!v\.resolved\)[\s\S]{0,1200}?postStepState\(7, 'done'\)/.test(html),
    'verify: postStepState(7, done) is reached only after the resolved check');
  // An inconclusive SWEEP must leave step 7 PENDING: computeCompleteness()
  // treats a skipped safety step as an outstanding reason forever, so posting
  // skipped from the result path would trade one wrong verdict for another.
  assert(!/postStepState\(7, 'skipped'/.test(html), 'verify: step 7 never posts skipped (a sweep result stays pending)');
  const ni = html.indexOf('if (!v.resolved) {');
  const nd = html.indexOf("postStepState(7, 'done')", ni);
  assert(ni > 0 && !/postStepState/.test(html.slice(ni, html.indexOf('return;', ni))),
    'verify: the inconclusive branch posts nothing');
})();

// The state strings below are the ones the firmware actually emits --
// exec_state_name() (dashboard_exec_http.c) and autotune_state_name()
// (dashboard_json.c) are both lowercase. The original version of this test
// fed 'RUNNING'/'IDLE', which the firmware never sends, so it passed against
// a ctVerifyCheckBusy() that could not refuse a real firing (idealized-test-
// input class). Do not "fix" a failure here by re-uppercasing the fixture.
(function testStep9CheckBusy() {
  const ctx = loadPageScript(makeFetch((url) => {
    if (url === '/api/profile_exec') return { ok: true, status: 200, body: { state: 'running' } };
    if (url === '/api/autotune') return { ok: true, status: 200, body: { state: 'idle' } };
    return { ok: true, status: 200, body: {} };
  }));
  return ctx.ctVerifyCheckBusy().then((reason) => {
    assert(typeof reason === 'string' && /firing is running/.test(reason),
      'ctVerifyCheckBusy: a running firing refuses the CT verification sweep');
  });
})();

(function testStep9CheckBusyPausedFiring() {
  const ctx = loadPageScript(makeFetch((url) => {
    if (url === '/api/profile_exec') return { ok: true, status: 200, body: { state: 'paused' } };
    if (url === '/api/autotune') return { ok: true, status: 200, body: { state: 'idle' } };
    return { ok: true, status: 200, body: {} };
  }));
  return ctx.ctVerifyCheckBusy().then((reason) => {
    assert(typeof reason === 'string' && /firing is running/.test(reason),
      'ctVerifyCheckBusy: a PAUSED firing still refuses the sweep (relays are still owned)');
  });
})();

(function testStep9CheckBusyRunningAutotune() {
  const ctx = loadPageScript(makeFetch((url) => {
    if (url === '/api/profile_exec') return { ok: true, status: 200, body: { state: 'idle' } };
    if (url === '/api/autotune') return { ok: true, status: 200, body: { state: 'stepping' } };
    return { ok: true, status: 200, body: {} };
  }));
  return ctx.ctVerifyCheckBusy().then((reason) => {
    assert(typeof reason === 'string' && /autotune is running/.test(reason),
      'ctVerifyCheckBusy: a running autotune refuses the sweep');
  });
})();

(function testStep9CheckBusyFinishedRunsDoNotBlock() {
  const ctx = loadPageScript(makeFetch((url) => {
    if (url === '/api/profile_exec') return { ok: true, status: 200, body: { state: 'done' } };
    if (url === '/api/autotune') return { ok: true, status: 200, body: { state: 'done' } };
    return { ok: true, status: 200, body: {} };
  }));
  return ctx.ctVerifyCheckBusy().then((reason) => {
    assert(reason === null,
      'ctVerifyCheckBusy: a FINISHED firing/autotune (state "done") does not block the sweep forever');
  });
})();

(function testStep9CheckBusyNeverBlocksOnFailedFetch() {
  const ctx = loadPageScript(function () { return Promise.reject(new Error('network down')); });
  return ctx.ctVerifyCheckBusy().then((reason) => {
    assert(reason === null, 'ctVerifyCheckBusy: a failed fetch never blocks the start (matches ' +
      'checkFiringOrAutotuneRunning()\'s own rule)');
  });
})();

// §4: a CT-less kiln (this bench's normal state -- project_no_cts_fitted_
// guard_coverage) must be able to reach "setup complete". Step 7's Stage & commit
// posts 'done' for ct_installed=0 (a complete answer, never a deferral) -- the old
// separate "No CT installed & mark done" button on the verification step is gone.
(function testCtSkipPostsDoneNotSkipped() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(!/ct_installed=0, no check/.test(html), 'step7: the old no-CT mark-done button is gone (Stage & commit covers it)');
  const ctx = loadPageScript(noopFetch);
  assert(ctx.ctStep7ShouldPostDone(0, null) === true, 'step7: committed ct_installed=0 posts done without any readiness data');
  assert(ctx.ctStep7ShouldPostDone(0, readinessOf([item('ct_attribution', 'deliberately_off')])) === true,
    'step7: ct_installed=0 posts done');
})();

// Stage & commit with CTs fitted must NOT mark the step done until the board's ct_attribution item reads ok.
(function testStep7StageCommitDoneRule() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.ctStep7ShouldPostDone(1, readinessOf([item('ct_attribution', 'not_done')])) === false,
    'step7: ct_installed=1 with attribution not_done leaves the step pending');
  assert(ctx.ctStep7ShouldPostDone(1, readinessOf([item('ct_attribution', 'cannot_yet')])) === false,
    'step7: ct_installed=1 with attribution cannot_yet leaves the step pending');
  assert(ctx.ctStep7ShouldPostDone(1, null) === false, 'step7: ct_installed=1 with unreadable readiness leaves the step pending');
  assert(ctx.ctStep7ShouldPostDone(1, readinessOf([])) === false, 'step7: ct_installed=1 with no attribution item leaves the step pending');
  assert(ctx.ctStep7ShouldPostDone(1, readinessOf([item('ct_attribution', 'ok')])) === true,
    'step7: ct_installed=1 with attribution already ok posts done');
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(ctx.ctStep7ShouldPostDone(1, readinessOf([item('ct_attribution', 'ok')]), true) === false,
    'step7: this commit changed ct_installed/ct_topology -> a stale attribution ok must not mark done');
  assert(ctx.ctStep7ShouldPostDone(0, readinessOf([item('ct_attribution', 'not_done')]), true) === true,
    'step7: ct_installed=0 is done even when the commit changed it');
  assert(/var ctChanged = \(fields\.ctInstalled !== ctInstalledCommitted\) \|\|\s*\(fields\.ctInstalled === 1 && fields\.ctTopology !== ctTopoLoaded\);/.test(html),
    'step7: ctChanged compares the commit against the values the screen loaded');
  assert(/if \(ctStep7ShouldPostDone\(fields\.ctInstalled, readiness, ctChanged\)\) \{\s*return postStepState\(7, 'done'\)/.test(html),
    'step7: the Stage & commit success path posts done only through ctStep7ShouldPostDone()');
  assert(/ct_staged/.test(html) && /current sensor values are not saved yet/.test(html), 'step7: the pending-save message exists');
})();

// The Verify CT mapping Start button is disabled while the CT setup widget has a run in progress.
(function testVerifyStartDisabledWhileCtSetupActive() {
  const ctx = loadPageScript(noopFetch);
  const act = ctx.ctVerifyStartState(true, true);
  assert(act.disabled === true && /sensor setup above is running/.test(act.hint), 'verify: Start disabled (with a hint) while CT setup is active even with the presence box checked');
  assert(ctx.ctVerifyStartState(false, true).disabled === true, 'verify: Start disabled while CT setup is active and unchecked');
  assert(ctx.ctVerifyStartState(false, false).disabled === true, 'verify: Start disabled until the presence box is checked');
  const ok = ctx.ctVerifyStartState(true, false);
  assert(ok.disabled === false && ok.hint === '', 'verify: Start enabled when present and CT setup idle');
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(ctx.ctVerifyStartState(true, null).disabled === true && ctx.ctVerifyStartState(true, undefined).disabled === true,
    'verify: Start disabled while the CT setup state is unknown');
  // Behaviour: drive ctVerifyWire() with the views the CT setup widget would hand its onView hook.
  const ctx2 = loadPageScript(noopFetch);
  const ack = ctx2.document.getElementById('s7VerifyAck');
  const startBtn = ctx2.document.getElementById('s7VerifyStart');
  const ctl = ctx2.ctVerifyWire(true);
  assert(startBtn.disabled === true, 'verify: Start starts disabled');
  ack.checked = true; ctl.refresh();
  assert(startBtn.disabled === true, 'verify: presence box checked but no CT setup view yet -> still disabled');
  ctl.onView({ active: true });
  assert(startBtn.disabled === true, 'verify: CT setup active -> disabled');
  ctl.onView({ active: false });
  assert(startBtn.disabled === false, 'verify: CT setup idle and presence confirmed -> enabled');
  ctl.onView({ active: true });
  assert(startBtn.disabled === true, 'verify: CT setup run starts -> disabled again');
  ctl.onView({ active: false }); ack.checked = false; ctl.refresh();
  assert(startBtn.disabled === true, 'verify: presence box cleared -> disabled');
  const ctx3 = loadPageScript(noopFetch);
  const noWidget = ctx3.ctVerifyWire(false);
  ctx3.document.getElementById('s7VerifyAck').checked = true; noWidget.refresh();
  assert(ctx3.document.getElementById('s7VerifyStart').disabled === false, 'verify: no CT widget on the page -> nothing to wait for');
  assert(/verifyCtl = ctVerifyWire\(!!window\.kcCtCommission\)/.test(html) && /onView: function \(v\) \{ if \(verifyCtl\) verifyCtl\.onView\(v\); \}/.test(html),
    'verify: renderStep7 passes the widget view to the section');
})();

// Every progress POST carries the layout the page was built for (the board refuses a stale tab with 409).
(function testProgressPostCarriesLayout() {
  const bodies = [];
  const ctx = loadPageScript(makeFetch((url, opts) => {
    if (opts && opts.method === 'POST') bodies.push(String(opts.body));
    return { ok: true, status: 200, body: { items: [] } };
  }));
  return ctx.postStepState(3, 'done', 'n').then(() => {
    assert(bodies.length === 1 && /^layout=7&step=3&state=done&note=n$/.test(bodies[0]),
      'progress POST carries layout=7 first, got ' + bodies[0]);
    assert(ctx.SETUP_WIZARD_LAYOUT === 7, 'page layout constant is 7');
  });
})();

// Three-source CT mapping rows spell out each source explicitly.
(function testCtMapSourceTexts() {
  const ctx = loadPageScript(noopFetch);
  const none = ctx.ctMapSourceTexts(0, { mask: 0, relay: [], committedMask: 0, committedRelay: [], kMask: 0, k: [] }, {});
  assert(none.sweep === 'Check: not done yet' && none.sp === 'Saved on the safety processor: not saved' && none.gain === 'not calibrated yet',
    'ct rows: nothing known -> not run yet / not set / no gain yet');
  const byId = { 776: { set: true, value: 0.0425 }, 777: { set: false, value: 0 } };
  const afterSetup = ctx.ctMapSourceTexts(0, { mask: 0, relay: [], committedMask: 1, committedRelay: [2], kMask: 0, k: [] }, byId);
  assert(/^Saved on the safety processor: Relay2/.test(afterSetup.sp), 'ct rows: committed mapping names the relay');
  assert(afterSetup.gain === 'Calibration 0.0425 V/A (from the sensor setup)', 'ct rows: committed safety-processor gain shown when the sweep has none');
  assert(afterSetup.sweep === 'Check: not done yet', 'ct rows: a CT-setup-only channel still reads "not run yet" for the sweep');
  const unsetGain = ctx.ctMapSourceTexts(1, { mask: 0, relay: [], committedMask: 0, committedRelay: [], kMask: 0, k: [] }, byId);
  assert(unsetGain.gain === 'not calibrated yet', 'ct rows: an unset gain param reads no gain yet');
  const swept = ctx.ctMapSourceTexts(0, { mask: 1, relay: [1], committedMask: 0, committedRelay: [], kMask: 1, k: [12.5] }, byId);
  assert(/^Check: Relay1/.test(swept.sweep) && /^Calibration 12\.5/.test(swept.gain),
    'ct rows: the sweep value wins the gain slot when k_mask has the bit');
})();

(function testCtSkipDoneAllowsCompletion() {
  const ctx = loadPageScript(noopFetch);
  const allOkReadiness = readinessOf(
    ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), [])
  );
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.map((s) => [String(s.id), { state: 'done' }])),
  };
  // Step 7 stored 'done' via Stage & commit with ct_installed=0 -- must NOT read as a blocking skip.
  allDoneProgress.steps['7'] = { state: 'done', note: '' };
  const merged = ctx.mergeAllSteps(allDoneProgress, allOkReadiness);
  const gate = ctx.computeCompleteness(merged, allOkReadiness);
  assert(gate.complete === true,
    'a CT-less kiln that finished step 7 via the Stage & commit no-CT path (state done) can reach setup complete');
})();

// §5: step 7's abs-max comparison must slice to thermo_count, matching step
// 6 (:2043) -- zones_http_get.c always emits all 5 MAX31856_CHANNEL_COUNT
// slots and zones_http_post_parse.c deliberately preserves stale values at
// slots >= thermo_count when the zone count is lowered, so comparing the
// whole array lets an off-screen stale slot block abs_max_temp_c with a
// number that appears on no screen in the wizard.
(function testStep7SourceSlicesToThermoCount() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/thermoCountS7[\s\S]{0,400}slice\(0, thermoCountS7\)/.test(html),
    'step7: the initial render slices zones to thermo_count');
  assert(!/freshThermoCount/.test(html), 'ruling 1: step 7 has no commit-time ceiling re-check against zones any more');
})();

// ---- Step 10: hand-entered gains vs. autotune branch -------------------
(function testAutotunePrecheck() {
  const ctx = loadPageScript(noopFetch);
  const noTc = ctx.autotunePrecheck({ thermo_mask: 0, relay_mask: 1, zone_type: 0 });
  assert(/no thermocouple/.test(noTc), 'step10: no-thermocouple refusal matches autotune_engine.c verbatim');

  const onOff = ctx.autotunePrecheck({ thermo_mask: 1, relay_mask: 1, zone_type: 1 });
  assert(/on\/off device, not a heater/.test(onOff), 'step10: on/off-zone refusal matches autotune_engine.c verbatim');

  const noRelay = ctx.autotunePrecheck({ thermo_mask: 1, relay_mask: 0, zone_type: 0 });
  assert(/no relay/.test(noRelay), 'step10: no-relay refusal matches autotune_engine.c verbatim');

  const ok = ctx.autotunePrecheck({ thermo_mask: 1, relay_mask: 1, zone_type: 0 });
  assert(ok === null, 'step10: a normal heater zone with sensor+relay has no client-side autotune precheck refusal');
})();

(function testStep10HandEnteredCountsAsComplete() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/I already have PID numbers/.test(html),
    'step10: the UI states hand-entered gains explicitly complete the step, not a silent loophole');
  assert(/autotune is not mandatory|complete this step just as fully/.test(html),
    'step10: the deliberate-choice framing is present in the page text');
})();

// ---- Completion gate: NEGATIVE TEST (task requirement) -----------------
// Prove computeCompleteness() can actually fail this test if it regresses --
// simulate the exact bug class this repo has shipped before ("a check that
// cannot fail proves nothing"): make the readiness-not_done branch a no-op
// and confirm the test goes RED, then restore by hand.
(function testCompletenessGateCatchesOutstandingItem() {
  const ctx = loadPageScript(noopFetch);
  const readiness = readinessOf([item('guard_max_temp', 'not_done', 'zone 1 has no ceiling')]);
  const merged = ctx.mergeAllSteps({ version: 1, steps: {} }, readiness);
  const gate = ctx.computeCompleteness(merged, readiness);
  assert(gate.complete === false, 'completeness gate: a not_done readiness item blocks "complete"');
  assert(gate.reasons.some((r) => /no maximum temperature/.test(r.text)),
    'completeness gate: the outstanding item is named in the reasons list');
})();

// ---- Step 7: safety processor commissioning (embedded per owner decision) --
// validateStep7() and the enum-label helper it shares with the confirm
// dialog. Fields: tc_type (261), tc_offset_c (266), abs_max_temp_c (260),
// ct_installed (265), ct_topology (799) -- same ids/codes
// safety_commissioning_page.html's own GROUPS table uses.
(function testStep7Validate() {
  const ctx = loadPageScript(noopFetch);
  const okFields = { tcType: 3, tcOffsetC: 0, absMaxTempC: 1300, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 1, ctTopology: 1, mainsV: 240, powerW: 10000, maxRateCPerMin: 0 };
  assert(ctx.validateStep7(okFields, [1000, 1200]).valid === true,
    'step7: a real tc_type + positive abs_max_temp_c above every zone ceiling + CT answers validates');

  const noType = Object.assign({}, okFields, { tcType: -1 });
  assert(ctx.validateStep7(noType, []).valid === false, 'step7: tc_type must be chosen (no default)');

  const badType = Object.assign({}, okFields, { tcType: 8 });
  assert(ctx.validateStep7(badType, []).valid === false, 'step7: an out-of-range tc_type code is refused');

  const zeroMax = Object.assign({}, okFields, { absMaxTempC: 0 });
  assert(ctx.validateStep7(zeroMax, []).valid === false,
    'step7: abs_max_temp_c of 0 is refused -- no "unlimited" value');

  const nanOffset = Object.assign({}, okFields, { tcOffsetC: NaN });
  assert(ctx.validateStep7(nanOffset, []).valid === false, 'step7: a non-finite tc_offset_c is refused');

  // tc_sheath_tau_s (267): bare/tubed must be answered; tubed is 1..600 whole seconds.
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: '' }), []).valid === false,
    'step7: bare/tubed must be answered');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: 60 }), []).valid === true,
    'step7: tubed 60 s validates');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: 600 }), []).valid === true,
    'step7: tubed 600 s validates (inclusive)');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: 601 }), []).valid === false,
    'step7: tubed 601 s is refused');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: 0 }), []).valid === false,
    'step7: tubed 0 s is refused (choose bare)');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: 60.5 }), []).valid === false,
    'step7: a fractional tube tau is refused (U16 seconds)');
  assert(ctx.validateStep7(Object.assign({}, okFields, { tcSheath: 'tubed', tcSheathTauS: NaN }), []).valid === false,
    'step7: an empty tube tau is refused');

  const noCtAnswer = Object.assign({}, okFields, { ctInstalled: -1 });
  assert(ctx.validateStep7(noCtAnswer, []).valid === false,
    'step7: ct_installed must be answered explicitly -- no default');

  const ctYesNoTopology = Object.assign({}, okFields, { ctTopology: -1 });
  assert(ctx.validateStep7(ctYesNoTopology, []).valid === false,
    'step7: ct_installed=yes requires a chosen ct_topology');

  const ctNoTopologyOptional = Object.assign({}, okFields, { ctInstalled: 0, ctTopology: -1 });
  assert(ctx.validateStep7(ctNoTopologyOptional, []).valid === true,
    'step7: ct_installed=no does not require a topology answer (deliberately_off is a legitimate finish)');
})();

// ZONEPOWER: the split of the heater power between the heating zones (step 7).
(function testStep7ZoneSplit() {
  const ctx = loadPageScript(noopFetch);
  const H = (w, extra) => Object.assign({ zone_type: 0, coil_power_w: w, name: 'Z' }, extra || {});
  const OO = { zone_type: 1, coil_power_w: 0, name: 'Vent' };
  const st = (zs, whole) => ctx.step7ZoneSplitState(zs, zs.length, whole);
  const plan = (zs, choice, typed, whole) => ctx.step7ZoneSplitPlan(zs, zs.length, choice, typed, whole);
  assert(st([H(0), H(0), H(0)], 9000).choice === 'none', 'zonepower: nothing stored means no answer chosen');
  assert(st([H(3000), H(3000), H(3000)], 9000).choice === 'same', 'zonepower: equal shares adding up to the whole read as the same');
  assert(st([H(3000), H(3000), H(3000)], 7000).choice === 'diff', 'zonepower: equal shares not adding up to the whole read as different');
  assert(st([H(4000), H(2500)], 6500).choice === 'diff', 'zonepower: unequal values read as different');
  assert(st([H(0), OO, H(0)], 9000).heaters.join() === '0,2' && st([H(0), OO], 9000).choice === 'single', 'zonepower: an on/off zone is not counted; one heating zone asks nothing');
  assert(plan([H(0), OO, H(0)], 'same', {}, 9000).writes.length === 2 && plan([H(0), OO, H(0)], 'same', {}, 9000).writes.every((w) => w.w === 4500 && w.i !== 1),
    'zonepower: the same = whole / heating zones, the on/off zone is left out');
  assert(plan([H(0), H(0), H(0)], 'same', {}, 793).writes.every((w) => w.w === 264.3), 'zonepower: a share is rounded to 0.1 W');
  assert(plan([H(264.3), H(264.3), H(264.3)], 'same', {}, 793).writes.length === 0, 'zonepower: a stored share equal to whole/n within rounding is not rewritten');
  assert(plan([H(0), H(0), H(0)], '', {}, 9000).writes.length === 0 && plan([H(0), H(0)], 'none', {}, 9000).writes.length === 0 && plan([H(0), H(0)], '', {}, 9000).errors.length === 0, 'zonepower: no answer writes nothing and refuses nothing');
  assert(plan([H(0), H(0)], 'unknown', {}, 9000).writes.length === 0 && plan([H(3000), H(3000)], 'unknown', {}, 6000).writes.map((w) => w.w).join() === '0,0', 'zonepower: "do not know" stores 0 only where a value is stored');
  const d = plan([H(0), OO, H(0)], 'diff', { 0: '6000', 2: '3000' }, 9000);
  assert(d.writes.length === 2 && d.writes[0].w === 6000 && d.writes[1].i === 2 && d.writes[1].w === 3000, 'zonepower: typed values are sent per zone');
  assert(plan([H(6000), H(3000)], 'diff', { 0: '6000', 1: '3000' }, 9000).writes.length === 0, 'zonepower: typed values equal to the stored ones are not rewritten');
  assert(plan([H(0), H(0)], 'diff', { 0: '6000', 1: '' }, 9000).errors.length === 1, 'zonepower: an empty box is refused');
  assert(plan([H(0), H(0)], 'diff', { 0: '6000', 1: '0.01' }, 9000).errors.length === 1 && plan([H(0), H(0)], 'diff', { 0: '200000', 1: '5' }, 9000).errors.length === 1, 'zonepower: a value outside 0.1 to 100000 W is refused');
  assert(/watts/.test(plan([H(0), H(0)], 'diff', { 0: '-5', 1: '5' }, 9000).errors[0]), 'zonepower: the refusal is in plain words');
  assert(plan([H(0)], 'same', {}, 9000).writes.length === 0, 'zonepower: one heating zone writes nothing');
  const noWhole = plan([H(0), H(0)], 'same', {}, NaN);
  assert(noWhole.writes.length === 0 && noWhole.errors.length === 1 && /whole kiln/.test(noWhole.errors[0]), 'zonepower: "the same" without a whole-kiln power says so once');
})();

// ZONEPOWER: the zones write before the safety values; a refusal is shown and stops the save.
const zonePowerTest = (function testStep7ZonePowerWrite() {
  const mk = () => ({ thermo_count: 2, generation: 7, timing_profiles: [{ name: 'P' }], zones: [
    { name: 'Top', zone_type: 0, thermo_mask: 1, relay_mask: 1, coil_power_w: 0 }, { name: 'Bot', zone_type: 0, thermo_mask: 2, relay_mask: 2, coil_power_w: 0 }] });
  // the write the page does after the safety values were saved, against the zones the step was drawn from
  function run(mode, choice, typed) {
    const posts = [], zd = mk();
    const ctx = loadPageScript((url, opts) => {
      if (opts && opts.method === 'POST') {
        posts.push(opts.body);
        if (mode === 'down') return Promise.reject(Object.assign(new Error('Failed to fetch'), { name: 'TypeError' }));
        const body = mode === 'refuse' ? { reason: 'the board said no' } : mode === 'stale' ? { error: 'zones_config_stale' } : {};
        return makeFetch(() => ({ ok: !(mode === 'refuse' || mode === 'stale'), status: mode === 'stale' ? 409 : mode === 'refuse' ? 400 : 200, body }))(url, opts);
      }
      return makeFetch(() => ({ ok: true, status: 200, body: { generation: 8 } }))(url, opts);
    });
    const plan = ctx.step7ZoneSplitPlan(zd.zones, 2, choice, typed || {}, 9000);
    if (plan.errors.length) return Promise.resolve({ r: null, posts, zd, plan }); // the page stops before anything is sent
    return ctx.step7WriteZonePlan(zd, plan).then((r) => ({ r, posts, zd, plan }));
  }
  return Promise.all([run('refuse', 'same'), run('ok', 'same'), run('ok', ''), run('stale', 'same'), run('down', 'same'), run('ok', 'diff', { 0: '6000', 1: '' })]).then((all) => {
    const [ref, ok, none, stale, down, bad] = all;
    assert(ref.r.ok === false && /The safety values are saved/.test(ref.r.message) && /the board said no/.test(ref.r.message) && /Save again/.test(ref.r.message), 'zonepower: a refused zones write says the safety values are saved, the zone power is not, and why');
    assert(ok.r.ok === true && ok.posts.length === 1 && /z0_coilpower=4500/.test(ok.posts[0]) && /z1_coilpower=4500/.test(ok.posts[0]) && /expected_generation=7/.test(ok.posts[0]),
      'zonepower: the zones are written once with each share and the generation the step was drawn from');
    assert(ok.zd.zones[0].coil_power_w === 4500 && ok.zd.zones[1].coil_power_w === 4500 && ok.zd.generation === 8, 'zonepower: after a good write the local copy and generation are updated');
    assert(none.r.ok === true && none.posts.length === 0, 'zonepower: no answer chosen: no zones write at all');
    assert(stale.r.ok === false && /another window/.test(stale.r.message) && /safety values are saved/.test(stale.r.message), 'zonepower: a change made elsewhere gives the changed-elsewhere refusal');
    assert(down.r.ok === false && /not known whether/.test(down.r.message) && /Reload/.test(down.r.message), 'zonepower: no answer: not known whether it was stored, reload');
    assert(bad.plan.errors.length === 1 && bad.posts.length === 0 && /watts/.test(bad.plan.errors[0]), 'zonepower: a refused value is never sent');
  });
})();

// ZONEPOWER: stored shares and mixed state
(function testStep7ZoneSplitMixed() {
  const ctx = loadPageScript(noopFetch);
  const H = (w) => ({ zone_type: 0, coil_power_w: w, name: 'Z' });
  const z = [H(3000), H(0)];
  assert(ctx.step7ZoneSplitState(z, 2, 9000).choice === 'mixed', 'zonepower: some shares stored, one 0: mixed, nothing preselected');
  assert(ctx.step7ZoneSplitPlan(z, 2, '', {}, 9000).writes.length === 0, 'zonepower: mixed state, unanswered: nothing is written');
  const d = ctx.step7ZoneSplitPlan(z, 2, 'diff', { 0: '3000', 1: '' }, 3000);
  assert(d.errors.length === 1 && d.writes.length === 0, 'zonepower: mixed state, "different": the empty box is required');
  assert(ctx.step7ZoneSplitPlan([H(264.299988), H(264.299988), H(264.299988)], 3, 'diff', { 0: '264.3', 1: '264.3', 2: '264.3' }, 792.9).writes.length === 0, 'zonepower: shares shown rounded to 0.1 W are not rewritten');
  const src = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/Math\.round\(st\.values\[i\] \* 10\) \/ 10/.test(src), 'zonepower: stored shares are shown rounded to 0.1 W');
  assert(/step7Commit\([\s\S]{0,400}step7WriteZonePlan\(/.test(src) && !/step7WriteZonePowers/.test(src), 'zonepower: the safety save comes before the zones write (source order)');
  assert(/if \(!res\.ok\) return;[\s\S]{0,200}step7WriteZonePlan\(/.test(src) && !/step7WriteZonePlan\([\s\S]{0,600}step7Commit\(/.test(src.slice(src.indexOf('step7Save\').addEventListener'))), 'zonepower: a refused or cancelled safety save sends no zones write');
  assert(/if \(!zres\.ok\) \{ renderErrList\(errEl, \[zres\.message\]\); return; \}/.test(src), 'zonepower: a failed zones half shows its message and does not mark the step done');
  assert(/Choose this only if the nameplate or the element list says so/.test(src), 'zonepower: the hint for the same says when to choose it');
})();


// Requirement 2, the abs-max relationship (must never be tighter than the
// ESP's) -- REFUSED, not clamped, mirroring step 6's own check in the
// opposite direction.
// Step 7 must write the two values the safety processor's own commissioned test requires (mains_voltage_v 782,
// max_rate_c_per_min 516) plus the deprecated tc_source/borrowed_zone/placement trio (257-259) as fixed 0.
(function testStep7MainsRateAndPairs() {
  const ctx = loadPageScript(noopFetch);
  const f = { tcType: 3, tcOffsetC: 0, absMaxTempC: 1300, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 0, ctTopology: -1, mainsV: 240, powerW: 10000, maxRateCPerMin: 0 };
  assert(ctx.validateStep7(f, []).valid === true, 'step7: mains 240 and rate guard 0 (off) validate');
  assert(ctx.validateStep7(Object.assign({}, f, { mainsV: NaN }), []).valid === false, 'step7: a missing mains voltage is refused');
  assert(ctx.validateStep7(Object.assign({}, f, { mainsV: 30 }), []).valid === false, 'step7: mains below 50 V is refused');
  assert(ctx.validateStep7(Object.assign({}, f, { powerW: NaN }), []).valid === false && ctx.validateStep7(Object.assign({}, f, { powerW: 0 }), []).valid === false, 'step7: a missing or zero full-output power is refused');
  assert(ctx.step7SuggestedPowerW([{ coil_power_w: 4000 }, { coil_power_w: 2500.4 }]) === 6500, 'step7: power suggestion is the sum when every zone power is known');
  assert(ctx.step7SuggestedPowerW([{ coil_power_w: 3600 }, {}, {}]) === '' && ctx.step7SuggestedPowerW([{}]) === '' && ctx.step7SuggestedPowerW([]) === '',
    'step7: one known power of three suggests nothing (all or nothing)');
  assert(ctx.validateStep7(Object.assign({}, f, { powerW: 10.8 }), []).valid === false && ctx.validateStep7(Object.assign({}, f, { powerW: 100 }), []).valid === true && ctx.validateStep7(Object.assign({}, f, { powerW: 99 }), []).valid === false,
    'step7: a power under 100 W is refused (10.8 W is a misread 10,800), a 100 W test kiln is allowed (WIZ2-R2 L6)');
  assert(ctx.validateStep7(Object.assign({}, f, { mainsV: 600 }), []).valid === false, 'step7: mains above 500 V is refused');
  assert(ctx.validateStep7(Object.assign({}, f, { maxRateCPerMin: 20 }), []).valid === true, 'step7: rate guard 20 C/min validates');
  assert(ctx.validateStep7(Object.assign({}, f, { maxRateCPerMin: 5 }), []).valid === false, 'step7: rate guard 5 (between 0 and 15) is refused');
  assert(ctx.validateStep7(Object.assign({}, f, { maxRateCPerMin: 90 }), []).valid === false, 'step7: rate guard 90 is refused');
  const ids = ctx.step7BuildBodyPairs(f, null, {}).map(function (p) { return p.id; }).sort(function (a, b) { return a - b; }).join(',');
  assert(ids === '257,258,259,261,265,266,267,516,782,793,800,801,802', 'ruling 1: step7 pairs do not send the ceiling id 260 (' + ids + ')');
  const mapSet = { 800: { set: true, value: 1 }, 801: { set: true, value: 2 }, 802: { set: true, value: 0 } };
  const keep = ctx.step7BuildBodyPairs(f, null, mapSet).map(function (p) { return p.id; });
  assert(keep.indexOf(800) < 0 && keep.indexOf(801) < 0 && keep.indexOf(802) < 0, 'step7 M1: no current sensors does not rewrite a stored zone channel map (' + keep + ')');
  const part = ctx.step7BuildBodyPairs(f, null, { 801: { set: true, value: 2 } }).filter(function (p) { return p.id >= 800; }).map(function (p) { return p.id + '=' + p.value; }).join(',');
  assert(part === '800=0,802=2', 'step7 M1: only the zones with no stored channel get one (' + part + ')');
  const ct = ctx.step7BuildBodyPairs(Object.assign({}, f, { ctInstalled: 1, ctTopology: 0 }), null, {}).map(function (p) { return p.id; });
  assert(ct.indexOf(799) >= 0, 'step7: CT fitted adds ct_topology');
})();

// M4: a zone added after step 4 was done reopens step 4, although readiness still reads ok for it.
(function testStep4ReopenedByAddedZone() {
  const ctx = loadPageScript(noopFetch);
  const step4 = ctx.WIZARD_STEPS.filter(function (x) { return x.id === 4; })[0];
  const ok = { control_mode: { status: 'ok', label: 'Control mode', detail: '' } };
  assert(ctx.computeStepState(step4, { state: 'pending', note: 'zone added' }, ok).state === 'pending', 'step4 M4: the reopen mark keeps step 4 pending while readiness is ok');
  assert(ctx.computeStepState(step4, { state: 'pending', note: '' }, ok).state === 'check', 'step4 M4: without the mark an ok readiness shows check, not done');
  assert(ctx.computeStepState(step4, { state: 'done', note: '' }, ok).state === 'done', 'step4 M4: saved again, step 4 is done');
  const rate = ctx.validateStep7({ tcType: 3, tcOffsetC: 0, absMaxTempC: 1300, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 0, ctTopology: -1, mainsV: 240, powerW: 10000, maxRateCPerMin: 10 }, []);
  assert(!rate.valid && /switch it off/.test(rate.errors[0]) && /15 \u00b0C/.test(rate.errors[0]), 'step7 L3: an old rate guard under 15 is told to be 0 or at least 15 (' + rate.errors[0] + ')');
})();

// Step 4 temperature control: preselection and the zone list that is saved.
(function testStep4TemperatureControl() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, false, false) === '2', 'step4 mode: on a board where no heater zone has a mode and step 4 was never done, On is preselected');
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, true, false) === '0', 'step4 mode: a zone at OFF after the step was done stays Off');
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, false, true) === '', 'step4 mode H1: a zone at OFF next to a zone with a mode is not preselected');
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, true, true) === '0', 'step4 mode H1: step 4 done, a zone at OFF stays Off even next to others');
  assert(ctx.step4ModeChoiceFor({ control_mode: 2 }, true) === '2' && ctx.step4ModeChoiceFor({ control_mode: 2 }, false) === '2', 'step4 mode: PID stays On');
  assert(ctx.step4ModeChoiceFor({ control_mode: 1 }, false) === 'keep' && ctx.step4ModeChoiceFor({ control_mode: 3 }, true) === 'keep', 'step4 mode: bang-bang and fuzzy keep their mode');
  const zones = [{ control_mode: 0, zone_type: 0 }, { control_mode: 3, zone_type: 0 }, { control_mode: 1, zone_type: 1 }, { control_mode: 2, zone_type: 0 }];
  const cards = [{ type: 0, mode: '2' }, { type: 0, mode: 'keep' }, { type: 1, mode: '2', failsafe: false, hyst: 2, minOn: 30, minOff: 30 }, { type: 0, mode: '0' }];
  const live = ctx.step4BuildLiveZones(zones, 4, function (i) { return cards[i]; });
  assert(live.map(function (z) { return z.control_mode; }).join(',') === '2,3,1,0', 'step4 mode: saved modes are On=2, kept 3, on/off device keeps 1, Off=0 (' + live.map(function (z) { return z.control_mode; }) + ')');
  assert(zones[0].control_mode === 0, 'step4 mode: the input zones are not mutated');
})();

(function testStep7AbsMaxNeverTighterThanEsp() {
  const ctx = loadPageScript(noopFetch);
  const base = { tcType: 3, tcOffsetC: 0, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 0, ctTopology: -1, mainsV: 240, powerW: 10000, maxRateCPerMin: 0 };

  const atCeiling = Object.assign({}, base, { absMaxTempC: 1200 });
  assert(ctx.validateStep7(atCeiling, [1200]).valid === true,
    'step7: abs_max_temp_c exactly equal to the highest zone max_temp_c is accepted');

  const aboveCeiling = Object.assign({}, base, { absMaxTempC: 1300 });
  assert(ctx.validateStep7(aboveCeiling, [1200]).valid === true,
    'step7: abs_max_temp_c above every zone ceiling is accepted');

  const fracEq = Object.assign({}, base, { absMaxTempC: 1260.3 });
  assert(ctx.validateStep7(fracEq, [1260.30005]).valid === true,
    'step7: typed 1260.3 vs raw zone max 1260.30005 is accepted');
  const fracUnder = Object.assign({}, base, { absMaxTempC: 1260.1 });
  assert(ctx.validateStep7(fracUnder, [1260.30005]).valid === true,
    'ruling 1: step7 does not compare the ceiling with zone maxima (lower 1260.1 accepted here; step 7 cannot change it)');
  const fracJustUnder = Object.assign({}, base, { absMaxTempC: 1260.25 });
  assert(ctx.validateStep7(fracJustUnder, [1260.3]).valid === true,
    'ruling 1: no ceiling comparison (1260.25)');

  const fracSlack = Object.assign({}, base, { absMaxTempC: 1260.294 });
  assert(ctx.validateStep7(fracSlack, [1260.3]).valid === true,
    'ruling 1: no ceiling comparison (1260.294)');

  const belowCeiling = Object.assign({}, base, { absMaxTempC: 1000 });
  const v = ctx.validateStep7(belowCeiling, [1200]);
  assert(v.valid === true, 'ruling 1: step7 does not refuse a ceiling below a zone max (the limits step raises it)');

  const zeroZones = Object.assign({}, base, { absMaxTempC: 1000 });
  assert(ctx.validateStep7(zeroZones, [0, 0]).valid === true,
    'step7: zones with max_temp_c still 0 (uncommissioned) are excluded from the ceiling comparison');
})();

// step7EnumLabelFor: the confirm dialog must name "Type K -> Type T", not
// "3 -> 7" -- same human-label rule safety_commissioning_page.html's
// findCriticalChanges() already applies to tc_type.
(function testStep7EnumLabelFor() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.step7EnumLabelFor(261, '3') === 'Type K', 'step7: tc_type code 3 labels as Type K');
  assert(ctx.step7EnumLabelFor(265, '1') === 'fitted', 'step7: ct_installed=1 labels as fitted');
  assert(ctx.step7EnumLabelFor(799, '1') === 'one for the whole kiln', 'step7: ct_topology=1 labels as Summed');
  assert(ctx.step7EnumLabelFor(999, '1') === null, 'step7: an unknown field id has no enum label');
})();

// CR1-verify gap wording (requirement 3): the page must say plainly that a
// successful commit confirms the CONFIG RECORD, not the physical chip.
(function testStep7Cr1GapWordingHonest() {
  const html = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/cannot prove the chip took it/.test(html),
    'step7: the CR1-verify gap is stated explicitly, not implied as a stronger confirmation');
})();

// ---- Step 4/6 confirmation drift fix (docs/audits/setup_wizard_review_
// 2026-09-08.md): step4ZoneTypeConfirmLines()/step6LimitConfirmLines() are
// the pure line-builders the click handlers feed into the shared
// kcConfirmConsequentialChange(). Testing these top-level functions
// directly (same technique as validateStep4/validateStep6) is what proves
// "requires confirmation" / "routine steps do not prompt" without needing
// to drive the stub DOM's querySelector (which this harness's makeDocument
// does not implement -- it always returns null/[]).
(function testStep4ZoneTypeConfirmLinesFiresOnNewOnOff() {
  const ctx = loadPageScript(noopFetch);
  const prior = [{ zone_type: 0, name: 'Bisque' }];
  const live = [{ zone_type: 1 }];
  const lines = ctx.step4ZoneTypeConfirmLines(prior, live, 1);
  assert(lines.length === 1, 'step4: switching a zone to ON_OFF_DEVICE produces exactly one confirm line');
  assert(/Zone 1 \(Bisque\)/.test(lines[0]), 'step4: the confirm line names the zone (number + stored name)');
  assert(/heater becomes an on\/off device/.test(lines[0]), 'step4: the confirm line states the direction of the change');
  assert(lines[0].indexOf(ctx.ZONE_TYPE_CONSEQUENCE_TEXT) !== -1,
    'step4: the confirm line reuses ZONE_TYPE_CONSEQUENCE_TEXT verbatim, not a third wording');
})();

(function testStep4ZoneTypeConfirmLinesRoutineCasesDoNotPrompt() {
  const ctx = loadPageScript(noopFetch);
  // No change at all.
  assert(ctx.step4ZoneTypeConfirmLines([{ zone_type: 0 }], [{ zone_type: 0 }], 1).length === 0,
    'step4: an unchanged heater zone produces no confirm line');
  // Already on/off, staying on/off (only its hyst/min-on/min-off fields
  // changed) -- not a NEW disablement, so no line.
  assert(ctx.step4ZoneTypeConfirmLines([{ zone_type: 1 }], [{ zone_type: 1 }], 1).length === 0,
    'step4: a zone already on/off staying on/off produces no confirm line');
  // Switching BACK to Heater re-enables guards -- safety-increasing, not
  // confirmed (over-confirming a safe direction trains click-through).
  assert(ctx.step4ZoneTypeConfirmLines([{ zone_type: 1 }], [{ zone_type: 0 }], 1).length === 0,
    'step4: switching a zone back to Heater produces no confirm line');
})();

(function testStep6LimitConfirmLinesFiresOnChangedCeiling() {
  const ctx = loadPageScript(noopFetch);
  const prior = [{ name: 'Bisque', max_temp_c: 1200, max_ramp_c_per_hr: 200, min_temp_c: -20 }];
  const liveTempChanged = [{ max_temp_c: 1300, max_ramp_c_per_hr: 200 }];
  const lines = ctx.step6LimitConfirmLines(prior, liveTempChanged, 1);
  assert(lines.length === 1, 'step6: a changed max_temp_c produces exactly one confirm line');
  assert(/Zone 1 \(Bisque\): highest temperature 1300°C \(was 1200°C\)/.test(lines[0]),
    'step6: the confirm line names the zone and old->new max temp');

  const liveRampChanged = [{ max_temp_c: 1200, max_ramp_c_per_hr: 250 }];
  const rampLines = ctx.step6LimitConfirmLines(prior, liveRampChanged, 1);
  assert(rampLines.length === 1 && /fastest heating 250°C per hour \(was 200°C per hour\)/.test(rampLines[0]),
    'step6: a changed max_ramp_c_per_hr produces a confirm line naming old->new');
})();

(function testStep6LimitConfirmLinesRoutineCasesDoNotPrompt() {
  const ctx = loadPageScript(noopFetch);
  const prior = [{ max_temp_c: 1200, max_ramp_c_per_hr: 200, min_temp_c: -20 }];
  // Nothing changed at all.
  assert(ctx.step6LimitConfirmLines(prior, [{ max_temp_c: 1200, max_ramp_c_per_hr: 200 }], 1).length === 0,
    'step6: unchanged max_temp_c/max_ramp_c_per_hr produce no confirm line');
  // min_temp_c is NOT one of the two consequence-bearing fields (it narrows
  // the broken-sensor floor, it does not raise a ceiling) -- confirming it
  // here would be over-confirming a field this step's own UI does not even
  // treat as consequence-bearing.
  const liveMinTempOnly = [{ max_temp_c: 1200, max_ramp_c_per_hr: 200, min_temp_c: 5 }];
  assert(ctx.step6LimitConfirmLines(prior, liveMinTempOnly, 1).length === 0,
    'step6: a changed min_temp_c alone produces no confirm line');
})();

// ---- Lossless unedited save (zprecfx3 MED-1/LOW-1): inputs show kgR6(raw)
// but remember the exact GET value; an unedited field must post raw and must
// not trip the ceiling-change confirm.
function parseInputsFromHtml(html) {
  const inputs = {};
  const re = /<input\b([^>]*)>/g;
  let m;
  while ((m = re.exec(html))) {
    const attrs = {};
    const are = /([\w-]+)="([^"]*)"/g;
    let a;
    while ((a = are.exec(m[1]))) attrs[a[1]] = a[2];
    const cls = attrs['class'];
    let val = attrs.value;
    inputs[cls] = { get value() { return val; }, set value(v) { val = String(v); }, getAttribute: (k) => (k in attrs ? attrs[k] : null), setAttribute: (k, v) => { attrs[k] = String(v); }, removeAttribute: (k) => { delete attrs[k]; } };
  }
  return inputs;
}
function fakeStep6El(htmlByZone) {
  const cards = htmlByZone.map((h) => parseInputsFromHtml(h));
  return {
    cards,
    querySelector: (sel) => {
      const mm = /data-zone="(\d+)"/.exec(sel);
      const card = cards[Number(mm[1])];
      return { querySelector: (cs) => card[cs.replace(/^\./, '')] || null };
    },
  };
}

(function testWizardKgR6AndKgPost() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.kgR6(null) === '' && ctx.kgR6(undefined) === '', 'wizard kgR6: null/undefined render empty');
  assert(ctx.kgR6(NaN) === '', 'wizard kgR6: NaN renders empty');
  assert(ctx.kgR6(123.400002) === 123.4, 'wizard kgR6: rounds to 6 significant digits');
  assert(ctx.formatZoneLimitC(1260.30005) === '1260.3\u00b0C', 'wizard formatZoneLimitC rounds via kgR6');
  const raw = { 'data-raw': '123.400002', 'data-disp': '123.4' };
  const mk = (value) => ({ value, getAttribute: (k) => (k in raw ? raw[k] : null) });
})();

(function testWizardStep6UneditedSaveIsLossless() {
  const ctx = loadPageScript(noopFetch);
  const zones = [{ name: 'Z', zone_type: 0, max_temp_c: 123.400002, max_ramp_c_per_hr: 123.400002, min_temp_c: -20.1000004, cal_offset_c: 0.100000024 }];
  const el = fakeStep6El([ctx.step6ZoneRowHtml(0, zones[0])]);
  assert(String(el.cards[0].s6maxtemp.value) === '123.4' && String(el.cards[0].s6ramp.value) === '123.4' && String(el.cards[0].s6mintemp.value) === '-20.1',
    'step6: inputs display the 6-digit rounded value');
  const live = ctx.step6ReadLiveZones(el, zones, 1);
  assert(ctx.step6LimitConfirmLines(zones, live, 1).length === 0,
    'step6: unedited fractional max_temp/max_ramp gives zero confirm lines');
  const q = ctx.zoneToPostParams(live[0], 0).join('&');
  assert(q.indexOf('z0_maxtemp=123.400002') >= 0, 'step6: unedited save posts raw max_temp');
  assert(q.indexOf('z0_ramp=123.400002') >= 0, 'step6: unedited save posts raw max_ramp');
  assert(q.indexOf('z0_mintemp=-20.1000004') >= 0, 'step6: unedited save posts raw min_temp');
  // Edited value posts the edited value and does produce a confirm line.
  el.cards[0].s6maxtemp.value = '1300';
  const live2 = ctx.step6ReadLiveZones(el, zones, 1);
  assert(ctx.zoneToPostParams(live2[0], 0).join('&').indexOf('z0_maxtemp=1300') >= 0,
    'step6: edited max_temp posts the edited value');
  assert(ctx.step6LimitConfirmLines(zones, live2, 1).length === 1, 'step6: edited max_temp gives a confirm line');
  // Revert puts the displayed (rounded) value back and the field reads unedited again.
  el.cards[0].s6ramp.value = '999';
  ctx.step6RevertInputsOn(el, zones, 1);
  assert(String(el.cards[0].s6maxtemp.value) === '123.4', 'step6RevertInputs restores the displayed value');
  assert(String(el.cards[0].s6ramp.value) === '123.4', 'step6RevertInputs restores the displayed ramp value');
  assert(ctx.step6LimitConfirmLines(zones, ctx.step6ReadLiveZones(el, zones, 1), 1).length === 0,
    'step6RevertInputs: reverted fields read as unedited');
})();

(function testWizardStep3CalUneditedPostsRaw() {
  const ctx = loadPageScript(noopFetch);
  const z = { tc_type: 3, cal_offset_c: 0.100000024 };
  const inputs = parseInputsFromHtml(ctx.step3ZoneRowHtml(0, z));
  assert(inputs.s3cal.getAttribute('data-raw') === '0.100000024', 'step3: cal input carries data-raw');
  assert(String(inputs.s3cal.value) === '0.1', 'step3: cal input displays the rounded value');
  assert(ctx.window.kcUnit.readInput(inputs.s3cal) === 0.100000024, 'step3: unedited cal posts raw');
  const card = { querySelector: (cs) => (cs === '.s3type' ? { value: '3' } : inputs[cs.replace(/^\./, '')]) };
  const doc0 = ctx.document;
  ctx.document = Object.assign({}, doc0, { querySelector: () => card });
  assert(ctx.step3ReadCurrentZones(1, [{}])[0].cal_offset_c === 0.100000024, 'step3: unedited read-back keeps the raw cal');
  inputs.s3cal.value = '0.5';
  assert(ctx.step3ReadCurrentZones(1, [{}])[0].cal_offset_c === 0.5, 'step3: edited read-back uses the edited cal');
})();

// ---- Selected C/F unit (owner 2026-12-05): typed and shown temperatures follow the kiln's unit; API stays C. ----
(function testWizardUnitFahrenheit() {
  const ctx = loadPageScript(noopFetch);
  const ku = ctx.window.kcUnit;
  ku.updateFromStatus({ temp_unit: 'F' });
  const near = (a, b) => Math.abs(a - b) < 1e-9;
  // Step 3 cal offset is a DELTA: 2 C shows 3.6 (no +32); typing 2 (F) posts 2*5/9 C.
  const z = { tc_type: 3, cal_offset_c: 2 };
  const html3 = ctx.step3ZoneRowHtml(0, z);
  const in3 = parseInputsFromHtml(html3);
  assert(String(in3.s3cal.value) === '3.6' && in3.s3cal.getAttribute('data-tkind') === 'delta', 'units step3: 2 C offset shows 3.6 F, no +32');
  assert(/Calibration offset \(<span class="kcv"[^>]*>\u00b0F<\/span>\)/.test(html3), 'units step3: cal label shows F');
  const card = { querySelector: (cs) => (cs === '.s3type' ? { value: '3' } : in3[cs.replace(/^\./, '')]) };
  ctx.document = Object.assign({}, ctx.document, { querySelector: () => card });
  assert(ctx.step3ReadCurrentZones(1, [{}])[0].cal_offset_c === 2, 'units step3: untouched box posts stored C exactly');
  in3.s3cal.value = '2';
  assert(near(ctx.step3ReadCurrentZones(1, [{}])[0].cal_offset_c, 10 / 9), 'units step3: typed 2 F posts 1.111 C');
  assert(/from -90 to 90\s\u00b0F/.test(ctx.validateStep3(1, [{ tc_type: 3, cal_offset_c: 999 }], -50, 50).errors[0]),
    'units step3: validation message shows the delta range in F (-90 to 90)');
  // Step 6: abs limits get +32, the ramp rate is a rate (no +32), min temp abs.
  const zz = { name: 'Z', zone_type: 0, max_temp_c: 1000, max_ramp_c_per_hr: 100, min_temp_c: -20 };
  const el = fakeStep6El([ctx.step6ZoneRowHtml(0, zz)]);
  assert(String(el.cards[0].s6maxtemp.value) === '1832' && String(el.cards[0].s6ramp.value) === '180' && String(el.cards[0].s6mintemp.value) === '-4',
    'units step6: max 1832 F, ramp 180 F/hr (no +32), min -4 F');
  assert(/Fastest heating \(<span class="kcv"[^>]*>\u00b0F per hour<\/span>\)/.test(ctx.step6ZoneRowHtml(0, zz)), 'units step6: ramp label shows F/hr');
  let live = ctx.step6ReadLiveZones(el, [zz], 1)[0];
  assert(live.max_temp_c === 1000 && live.max_ramp_c_per_hr === 100 && live.min_temp_c === -20, 'units step6: untouched boxes post stored C exactly');
  el.cards[0].s6maxtemp.value = '2000'; el.cards[0].s6ramp.value = '90';
  live = ctx.step6ReadLiveZones(el, [zz], 1)[0];
  assert(near(live.max_temp_c, (2000 - 32) * 5 / 9) && near(live.max_ramp_c_per_hr, 50), 'units step6: typed F converts to C (abs -32, rate x5/9)');
  assert(ctx.formatZoneLimitC(100, 'rate') === '212\u00b0F' ? false : ctx.formatZoneLimitC(100, 'rate') === '180\u00b0F', 'units: formatZoneLimitC rate has no +32');
  assert(/0\.9 to 45\s\u00b0F/.test(ctx.validateStep4([{ zone_type: 1, hyst_c: 99, min_on_s: 5, min_off_s: 5 }]).errors[0]), 'units step4: hysteresis message in F');
  // Step 7 offset delta, ceiling abs messages.
  const msg7 = ctx.validateStep7({ tcType: 3, tcOffsetC: 99, absMaxTempC: 1000, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 0 }, []).errors.join('|');
  assert(/between -90 \u00b0F and 90 \u00b0F/.test(msg7), 'units step7: offset limit 50 C delta shows as 90 F, not 122');
})();

(function testKgR6CopiesIdenticalToZonesPage() {
  const zp = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8').split('\n').map((l) => l.replace(/\r$/, ''));
  const wz = fs.readFileSync(PAGE_PATH, 'utf8').split('\n').map((l) => l.replace(/\r$/, ''));
  ['function kgR6('].forEach((pre) => {
    const a = zp.find((l) => l.indexOf(pre) === 0), b = wz.find((l) => l.indexOf(pre) === 0);
    assert(!!a && a === b, 'drift pin: ' + pre + ' identical in zones_page.html and setup_wizard_page.html');
  });
})();

// ---- commissioning_shared.js: the read-back verification itself (Non-
// negotiable 1: "a post-write read-back that fails loudly on disagreement").
// Loads the real shared file (not a reimplementation) into its own vm
// context with a stub fetch: POST reports {ok:true} (as a real board would
// for an accepted commit) but the follow-up GET reports a DIFFERENT value
// for the critical field than what was just sent -- kcCommissioningCommitAndVerify
// must resolve {ok:false} and name the field, never trust the POST's ok:true alone.
const COMMISSIONING_SHARED_PATH = resolveDriverFile(resolveDriversDir(__dirname), 'commissioning_shared.js');

function loadCommissioningShared(fetchImpl, confirmImpl) {
  const code = fs.readFileSync(COMMISSIONING_SHARED_PATH, 'utf8');
  // The shared module must answer through app.js's themed kcConfirm (a
  // Promise), never the native window.confirm -- which throws here so a
  // regression back to it fails loudly.
  const answer = confirmImpl || (() => true);
  const sandbox = { fetch: fetchImpl, kcConfirm: (m) => Promise.resolve(answer(m)), console,
    confirm: () => { throw new Error('native window.confirm() called -- must use kcConfirm'); } };
  sandbox.window = sandbox;
  sandbox.globalThis = sandbox;
  vm.createContext(sandbox);
  new vm.Script(code, { filename: 'commissioning_shared.js' }).runInContext(sandbox);
  return sandbox;
}

// ---- kcConfirmConsequentialChange() (commissioning_shared.js): the generic
// sibling steps 4/6 use in place of a bespoke confirm implementation.
(function testConfirmConsequentialChangeNoLinesNeverPrompts() {
  let confirmCalled = false;
  const ctx = loadCommissioningShared(() => Promise.resolve({ ok: true, json: () => Promise.resolve({}) }),
    () => { confirmCalled = true; return true; });
  return ctx.kcConfirmConsequentialChange([], {}).then((result) => {
    assert(result === true, 'kcConfirmConsequentialChange: an empty change list resolves true');
    assert(confirmCalled === false, 'kcConfirmConsequentialChange: a routine (no-op) call never shows a dialog');
  });
})();

(function testConfirmConsequentialChangeConfirmedProceeds() {
  const ctx = loadCommissioningShared(
    () => Promise.resolve({ ok: true, json: () => Promise.resolve({ state: 'idle' }) }),
    () => true
  );
  return ctx.kcConfirmConsequentialChange(['Zone 1: Heater -> On/off device.'], {}).then((result) => {
    assert(result === true, 'kcConfirmConsequentialChange: confirming a real change resolves true');
  });
})();

(function testConfirmConsequentialChangeDeclinedRefuses() {
  const ctx = loadCommissioningShared(
    () => Promise.resolve({ ok: true, json: () => Promise.resolve({ state: 'idle' }) }),
    () => false
  );
  return ctx.kcConfirmConsequentialChange(['Zone 1: Heater -> On/off device.'], {}).then((result) => {
    assert(result === false, 'kcConfirmConsequentialChange: declining resolves false (caller must revert, not just skip the save)');
  });
})();

(function testConfirmConsequentialChangeRefusedWhenBusy() {
  let confirmCalled = false;
  let busyMsg = null;
  const ctx = loadCommissioningShared(
    (url) => Promise.resolve({ ok: true, json: () => Promise.resolve(url.indexOf('profile_exec') !== -1 ? { state: 'running' } : { state: 'idle' }) }),
    () => { confirmCalled = true; return true; }
  );
  return ctx.kcConfirmConsequentialChange(['Zone 1: Heater -> On/off device.'], {
    onBusy: (msg) => { busyMsg = msg; },
  }).then((result) => {
    assert(result === false, 'kcConfirmConsequentialChange: a running firing refuses without ever asking to confirm');
    assert(confirmCalled === false, 'kcConfirmConsequentialChange: busy refusal short-circuits before the confirm dialog');
    assert(typeof busyMsg === 'string' && /profile is currently firing/.test(busyMsg),
      'kcConfirmConsequentialChange: the busy refusal is reported via onBusy, naming the reason');
  });
})();

(function testReadbackMismatchFailsLoudly() {
  const boardValue = { 261: '3' }; // board's own tc_type after the "successful" commit
  const fetchImpl = (url, opts) => {
    if (opts && opts.method === 'POST') {
      return Promise.resolve({ ok: true, json: () => Promise.resolve({ ok: true }) });
    }
    // GET read-back: reports a DIFFERENT value (7, Type T) than what was
    // sent (3, Type K) -- the board silently did not apply the write.
    return Promise.resolve({
      ok: true,
      json: () => Promise.resolve({ params: [{ id: 261, name: 'tc_type', value: boardValue[261], set: true }] }),
    });
  };
  const ctx = loadCommissioningShared(fetchImpl);
  const bodyPairs = [{ id: 261, name: 'tc_type', value: '7' }]; // what we tried to write
  const critical = [{ id: 261, name: 'tc_type', oldDisplay: 'Type K', newDisplay: 'Type T' }];
  return ctx.kcCommissioningCommitAndVerify(bodyPairs, critical, { setMsg: () => {} }).then((res) => {
    assert(res.ok === false, 'read-back mismatch: overall result is NOT ok, even though POST reported ok:true');
    assert(/does NOT match what was just written/.test(res.message),
      'read-back mismatch: message fails loudly and names the disagreement');
    assert(/tc_type/.test(res.message), 'read-back mismatch: the offending field is named');
  });
})();

(function testReadbackMatchSucceeds() {
  const fetchImpl = (url, opts) => {
    if (opts && opts.method === 'POST') {
      return Promise.resolve({ ok: true, json: () => Promise.resolve({ ok: true }) });
    }
    return Promise.resolve({
      ok: true,
      json: () => Promise.resolve({ params: [{ id: 261, name: 'tc_type', value: '7', set: true }] }),
    });
  };
  const ctx = loadCommissioningShared(fetchImpl);
  const bodyPairs = [{ id: 261, name: 'tc_type', value: '7' }];
  const critical = [{ id: 261, name: 'tc_type', oldDisplay: 'Type K', newDisplay: 'Type T' }];
  return ctx.kcCommissioningCommitAndVerify(bodyPairs, critical, { setMsg: () => {} }).then((res) => {
    assert(res.ok === true, 'read-back match: agreeing read-back reports ok:true');
    assert(/confirmed by read-back/.test(res.message), 'read-back match: message says confirmed');
  });
})();

// M2: the board prints six digits (%.6g), a value typed in F is a long fraction in C. Every converted entry reads back as a match
// (ceiling, offset, rate guard) and a really different value still fails.
(function testReadbackAtSixDigitsInF() {
  const entries = [
    { id: 260, name: 'abs_max_temp_c', sent: (2350 - 32) * 5 / 9, printed: '1287.78', other: '1290' },
    { id: 266, name: 'tc_offset_c', sent: 3 * 5 / 9, printed: '1.66667', other: '1.7' },
    { id: 516, name: 'max_rate_c_per_min', sent: 40 * 5 / 9, printed: '22.2222', other: '22.3' },
    { id: 516, name: 'max_rate_c_per_min', sent: 60 * 5 / 9, printed: '33.3333', other: '33.4' },
  ];
  return entries.reduce((chain, e) => chain.then(() => {
    const run = (printed) => {
      const fetchImpl = (url, opts) => (opts && opts.method === 'POST')
        ? Promise.resolve({ ok: true, json: () => Promise.resolve({ ok: true }) })
        : Promise.resolve({ ok: true, json: () => Promise.resolve({ params: [{ id: e.id, name: e.name, value: printed, set: true }] }) });
      const ctx = loadCommissioningShared(fetchImpl);
      return ctx.kcCommissioningCommitAndVerify([{ id: e.id, name: e.name, value: e.sent }], [{ id: e.id, name: e.name, oldDisplay: '(unset)', newDisplay: String(e.sent) }], { setMsg: () => {} });
    };
    return run(e.printed).then((res) => {
      assert(res.ok === true, 'readback in F: ' + e.name + ' sent ' + e.sent + ' read back as ' + e.printed + ' is a match (' + res.message.slice(0, 40) + ')');
      return run(e.other);
    }).then((res) => { assert(res.ok === false && /does NOT match/.test(res.message), 'readback in F: ' + e.name + ' read back as ' + e.other + ' still fails'); });
  }), Promise.resolve());
})();

// ---- JS hygiene pass (docs/audits/setup_wizard_review_2026-09-08.md) -----

// §1: gGoto() + the 'hashchange' listener used to BOTH render on a real
// navigation (gGoto() rendered directly, unconditionally, on top of setting
// window.location.hash -- which then also fired 'hashchange', which rendered
// again), so one click rendered twice and re-fetched that step's data twice.
// gRenderNavCount (exposed for exactly this purpose) counts every actual
// render; a real navigation must produce exactly one.
(function testOneRenderPerNavigation() {
  const ctx = loadPageScript(noopFetch, '');
  return runMicrotasks().then(() => {
    const before = ctx.gRenderNavCount;
    ctx.gGoto(2); // hash '' -> '#step=2': a real change, so gGoto() must NOT render synchronously.
    assert(ctx.gRenderNavCount === before,
      'gGoto() to a new hash defers rendering to the hashchange event instead of rendering directly');
    fireHashChange(ctx); // simulates the browser's one resulting event
    assert(ctx.gRenderNavCount === before + 1,
      'exactly one render happens per navigation once hashchange fires');
    // A second, distinct navigation must also be exactly one render, not an
    // accumulating double per click.
    ctx.gGoto(3);
    fireHashChange(ctx);
    assert(ctx.gRenderNavCount === before + 2,
      'a second navigation adds exactly one more render, not two');
  });
})();

// gGoto() to a step that is ALREADY open (hash unchanged, e.g. re-clicking
// the same "Open" button) must still render once directly -- no hashchange
// event fires in that case, so skipping the direct render would render
// nothing at all.
(function testGGotoRendersDirectlyWhenHashAlreadyCorrect() {
  const ctx = loadPageScript(noopFetch, '#step=5');
  return runMicrotasks().then(() => {
    const before = ctx.gRenderNavCount;
    ctx.gGoto(5); // hash is already '#step=5' -- no hashchange will fire
    assert(ctx.gRenderNavCount === before + 1,
      'gGoto() to the step already open renders directly exactly once (no hashchange would fire otherwise)');
  });
})();

// NEGATIVE TEST for §1 (task requirement): proof the counter can actually
// catch a regression. Performed by hand against the real file, not simulated
// here -- see the report for the exact steps (reintroduce the old
// unconditional render + hash-set in gGoto(), re-run this file, quote the
// failing line, revert, confirm `git diff` empty). Left as a comment (like
// the commissioning_shared.js negative test below) so the procedure is
// preserved without permanently shipping a broken gGoto().

// §2: a save confirmation used to be written directly into the DOM and then
// immediately raced by loadAll()'s re-render of that same step, which wiped
// it. armStepMessage()/consumeArmedStepMessage() are the fix -- a message
// armed for step N is applied once, after step N's own next render actually
// finishes, so it survives the refresh instead of losing the race.
(function testArmedStepMessageSurvivesRerender() {
  const ctx = loadPageScript(noopFetch);
  let applied = 0;
  ctx.armStepMessage(1, () => { applied++; });
  // A render of a DIFFERENT step must not consume or apply step 1's armed message.
  ctx.consumeArmedStepMessage(2);
  assert(applied === 0, 'an armed message for step 1 is not applied when a different step (2) renders');
  // The matching step's render applies it exactly once.
  ctx.consumeArmedStepMessage(1);
  assert(applied === 1, 'an armed message for step 1 is applied when step 1 itself renders (survives the refresh)');
  // It must not fire a second time on a later, unrelated render of the same step.
  ctx.consumeArmedStepMessage(1);
  assert(applied === 1, 'a consumed armed message is not re-applied on a later render of the same step');
})();

// §3: document.querySelector('.zonecard[data-zone="N"]') in
// step2ReadCurrentZones() used to be unscoped, so it worked only because step
// 2 happened to be the only visible screen with a .zonecard at the time --
// step 3 uses the identical class/attribute shape. Prove the fixed, scoped
// selector (#stepBody2 .zonecard[...]) resolves the step-2 card even with a
// same-indexed decoy elsewhere in the DOM ahead of it in document order.
(function testStep2SelectorScopedNotFooledByDuplicateElsewhere() {
  const cards = [
    { container: 'stepBody3', zone: 0, name: 'DECOY (step 3 zone card)', tcValue: 4 },
    { container: 'stepBody2', zone: 0, name: 'Zone One', tcValue: 8 },
  ];
  const ctx = loadPageScript(noopFetch, '', makeScopedZoneDocument(cards));
  const zones = ctx.step2ReadCurrentZones(1, [{}]);
  assert(zones[0].name === 'Zone One',
    'step2ReadCurrentZones() resolves the #stepBody2-scoped card, not a same-zone-index decoy elsewhere in the DOM');
  assert(zones[0].thermo_mask === 8, 'step2ReadCurrentZones() reads the single select value (J7 = 8) as the mask, not the decoy 4');
})();

// WIZ-C 1: Save untouched in step 3 keeps the thermocouple of an on/off zone; a heater zone changed to on/off still gets 0.
(function testStep2KeepsOnOffThermocouple() {
  const cards = [{ container: 'stepBody2', zone: 0, name: 'Vent', tcValue: 2, kind: 'onoff' }, { container: 'stepBody2', zone: 1, name: 'Top', tcValue: 1, kind: 'onoff' }];
  const ctx = loadPageScript(noopFetch, '', makeScopedZoneDocument(cards));
  const zs = ctx.step2ReadCurrentZones(2, [{ zone_type: 1, thermo_mask: 2 }, { zone_type: 0, thermo_mask: 1 }]);
  assert(zs[0].thermo_mask === 2 && zs[0].zone_type === 1, 'wiz-c 1: an on/off zone that was on/off keeps its thermocouple mask');
  assert(zs[1].thermo_mask === 0 && zs[1].zone_type === 1, 'wiz-c 1: a heater zone newly changed to on/off gets mask 0 as before (no "none" choice exists)');
})();

// WIZ-C 6: a control-on zone stored without a relay (its relay became an aux output) is not refused by step 6 Save; a new zone or one that had a relay is.
(function testStep5NoRelayOnlyRefusedWhenItHadOne() {
  const ctx = loadPageScript(noopFetch);
  assert(ctx.validateStep5([{ zone_type: 0, control_mode: 2, relay_mask: 0, no_relay_ok: true }], 0).valid, 'wiz-c 6: a zone that had no relay before may save without one');
  assert(!ctx.validateStep5([{ zone_type: 0, control_mode: 2, relay_mask: 0 }], 0).valid, 'wiz-c 6: a zone that had a relay (or is new) is still refused without one');
})();

// WIZ-C 2 / 7 / 9: the emergency stop step says what the button test can and cannot show; the power sentence and the zone button moved.
(function testWizCTexts() {
  const src = fs.readFileSync(PAGE_PATH, 'utf8').replace(/\r\n/g, '\n');
  const es = src.slice(src.indexOf('function renderStep11'), src.indexOf('function wizardLoginReadBackText'));
  assert(/Make sure no firing is running[\s\S]*Press the emergency stop button[\s\S]*"pressed"[\s\S]*Release the button[\s\S]*"not pressed"[\s\S]*Clear the stop on the[\s\S]*Safety page/.test(es), 'wiz-c 2: the steps are in the new order');
  assert(/I have a button\. I pressed it and this page showed it\./.test(es) && /first empty firing and listen for the main contactor/.test(es), 'wiz-c 2: tick text and the firing note');
  // ESTOPWIRE (owner rule 2027-01-01): no option to turn the emergency stop off. No reason box; the tick box opens from the board's own flag.
  assert(!/s11Reason|does not show here|s11Alt/.test(es), 'estopwire: the "does not show here" box and its reason text are gone');
  assert(/st\.estop_seen === true/.test(es) && /if \(p === true\) s11VisitPressed = true/.test(es) && /var openBtn = s11VisitPressed;/.test(es) && /var openWire = s11Seen && s11NotPressedNow;/.test(es), 'estopwire M3: the button box opens only from a press this visit saw; the no-button box from the board flag with the input not pressed');
  assert(/I have no emergency stop button\. I fitted the wire, and I accept that the kiln runs without an emergency stop\./.test(es) && /The controller saw the circuit open earlier\. If you have a button, press it now\./.test(es) && /Tick only one of the two boxes/.test(es) && /'Tested with the button' : 'No button, wire accepted'/.test(es), 'estopwire M3: the two separate choices, exactly one needed, and the note says which');
  assert(/if \(verified\) \{[\s\S]*?has your confirmation[\s\S]*?\} else \{/.test(es) && /if \(!saveBtn\) return/.test(es), 'estopwire M2: an already verified board shows the confirmation and the live line, no tick box and no Save');
  assert(/return loadAll\(\)\.catch/.test(es), 'estopwire M2: after a failed or lost reply the page re-reads readiness, so a verified board shows as done');
  assert(/My kiln has no emergency stop button/.test(es) && /no setting that switches the emergency stop off/.test(es) && /two-pin terminal marked J1/.test(es) && /accept that this kiln runs with no emergency stop/.test(es) && /switch it off at the breaker/.test(es), 'estopwire: the fold-out says there is no off setting and that the wire across the two terminals is the way');
  assert(/With no wire fitted, see "pressed"[\s\S]*Switch the kiln off at the breaker[\s\S]*Fit the wire[\s\S]*Switch the breaker on[\s\S]*sign in again[\s\S]*see "not pressed"[\s\S]*If the Safety page still shows a stop, clear it there[\s\S]*Tick the box below and save/i.test(es) && /take it out first \(breaker off\)/.test(es) && /Always switch the breaker off before opening the cabinet/.test(es), 'estopwire: the steps, the already-fitted case and the breaker rule');
  assert(/j\.error/.test(es), 'estopwire: the board\'s plain refusal sentence is shown when the confirmation is refused');
  assert(!/contactor opened|must open/.test(es), 'wiz-c 2: the page no longer asks for the contactor to open on an idle kiln');
  assert(/The power of the kiln is asked in step ' \+ stepLabel\(7\)/.test(src), 'wiz-c 7: the wizard says where the power is asked');
  assert(/id="s2count"[^;]*\+ '"> ' \+\s*'<button type="button" id="s2rebuild"/.test(src), 'wiz-c 7: "Use N zones" sits next to the count box');
  assert(/<input type="hidden" id="s7AbsMax"/.test(src) && !/<input type="text" id="s7AbsMax"/.test(src), 'wiz-c 9: the hottest temperature is text with a hidden value');
})();

// ---- WEB_AUTH_PLAN.md section 11: "the setup wizard should recommend
// enabling it. It presents an 'enable authentication' step that is
// skippable, defaults the checkbox to off ... and states in one line what is
// at stake." This is a shape assertion on the real WIZARD_STEPS table (not a
// second, hand-maintained copy of it) so a future edit that renames/removes
// this step without updating the plan's own acceptance line is caught here,
// not just by eye. Step id renumbered 13 -> 12 -> 11 -> 10 (2026-09-19 twice, then 2026-12-13 when CT mapping verification merged into step 7; first two
// passes: former step 11 "Coupling matrix (optional)" removed first, then
// the standalone CT install/calibrate step folded into safety commissioning
// (step 7), each shifting everything after it down by one) -- this test
// follows both renumberings. It intentionally does NOT drive the DOM-only
// renderStep10() (fetch/document-heavy, same class as the other untested
// optional-step renderers 8-9) -- see the file header's extraction
// rationale for why this suite only reaches the page's pure/state functions.
(function testStep10AuthWizardStepExistsAndIsOptional() {
  const ctx = loadPageScript(noopFetch);
  const step10 = ctx.WIZARD_STEPS.filter((s) => s.id === 10)[0];
  assert(!!step10, 'WIZARD_STEPS declares a step 10 (displayed 11) (section 11\'s authentication step)');
  assert(/login/i.test(step10.title), 'step 10 (displayed 11) is titled about authentication, not a generic placeholder');
  assert(step10.safety === false, 'step 10 (displayed 11) is not safety-relevant (skipping it must never block the gate)');
  assert(step10.readinessKeys.length === 0,
    'step 10 (displayed 11) declares no readiness keys -- it is purely optional/recommend-only, per plan section 11');

  // Confirm the "never blocks completion" half end-to-end through the real
  // gate function, the same way testGateBlocksOnUnmappedFiringGateItem()
  // above proves the opposite direction for a real blocking item.
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.filter((s) => s.id !== 10).map((s) => [String(s.id), { state: 'done' }])),
  };
  allDoneProgress.steps['10'] = { state: 'skipped', note: 'left off' };
  const stepKeyItems = ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), []);
  const readiness = readinessOf(stepKeyItems);
  const merged = ctx.mergeAllSteps(allDoneProgress, readiness);
  const gate = ctx.computeCompleteness(merged, readiness);
  assert(gate.complete === true,
    'skipping step 10 (displayed 11) (authentication, non-safety) does not block "Setup complete" -- same precedent as ' +
    'testGateAllowsSkippedNonSafetyStep\'s non-safety-skip assertion above');
})();

// ---- NEGATIVE TEST (task requirement): prove testReadbackMismatchFailsLoudly
// can actually fail, not just always pass. See report for the exact steps
// taken by hand: (1) in commissioning_shared.js's commitAndVerify(), the
// mismatch line
//   return !p || !p.set || String(p.value) !== String(pair.value);
// was changed to `return false;` (bug: mismatch never detected), (2) this
// test file was re-run, (3) testReadbackMismatchFailsLoudly went RED on its
// first assertion ("read-back mismatch: overall result is NOT ok, even
// though POST reported ok:true") because res.ok came back true, (4) the
// edit was reversed by hand, (5) `git diff` on commissioning_shared.js
// confirmed empty before this pass committed.

// ---- WZ-01..WZ-13 wizard review fixes (REVIEW_WIZARD) ------------------
(function testWizardReviewFixes() {
  const ctx = loadPageScript(noopFetch);
  // WZ-01: float32 read-back of ordinary decimals must match.
  const f32 = (x) => Math.fround(x);
  assert(ctx.pidReadbackMatches(0.3, f32(0.3)) === true, 'WZ-01: Ki=0.3 float32 read-back matches');
  assert(ctx.pidReadbackMatches(100.3, f32(100.3)) === true, 'WZ-01: Kp=100.3 float32 read-back matches');
  assert(ctx.pidReadbackMatches(0.3, 0.31) === false, 'WZ-01: a genuinely different gain still mismatches');
  assert(ctx.pidReadbackMatches(5, undefined) === false, 'WZ-01: a missing stored value mismatches');
  // WZ-02: Pico A5 bounds.
  const ok = { tcType: 3, tcOffsetC: 0, absMaxTempC: 1300, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: 0, mainsV: 240, powerW: 10000, maxRateCPerMin: 0 };
  assert(ctx.validateStep7(Object.assign({}, ok, { tcOffsetC: 50 }), []).valid === true, 'WZ-02: offset 50 accepted');
  assert(ctx.validateStep7(Object.assign({}, ok, { tcOffsetC: 60 }), []).valid === false, 'WZ-02: offset 60 refused');
  assert(ctx.validateStep7(Object.assign({}, ok, { tcOffsetC: -50.5 }), []).valid === false, 'WZ-02: offset -50.5 refused');
  assert(ctx.validateStep7(Object.assign({}, ok, { absMaxTempC: 1372 }), []).valid === true, 'WZ-02: abs_max 1372 (type K limit, ruling 3) accepted');
  assert(ctx.validateStep7(Object.assign({}, ok, { absMaxTempC: 2501 }), []).valid === false, 'WZ-02: abs_max 2501 refused');
  // WZ-03: step numbers in messages are 1-based like the headings.
  assert(ctx.stepLabel(2) === 3, 'WZ-03: stepLabel is id+1');
  const merged = ctx.mergeAllSteps({ version: 1, steps: { '6': { state: 'skipped' } } }, { items: [] });
  const gate = ctx.computeCompleteness(merged, { items: [{ key: 'x', status: 'ok' }] });
  const skipReason = gate.reasons.filter((r) => /was skipped/.test(r.text))[0];
  assert(skipReason && /^Step 7 \(Temperature limits\)/.test(skipReason.text),
    'WZ-03: skipped step id 6 is reported as "Step 7", got ' + (skipReason && skipReason.text));
  // WZ-12: a missing cross_zone_max_delta_c is omitted, an explicit value is sent.
  assert(!/xzone/.test(ctx.zoneToPostParams({ name: 'a' }, 0).join('&')), 'WZ-12: missing xzone is omitted');
  assert(/z0_xzone=0/.test(ctx.zoneToPostParams({ cross_zone_max_delta_c: 0 }, 0).join('&')), 'WZ-12: stored 0 is echoed');
  // WZ-13
  assert(/WERE saved/.test(ctx.step10FailureText(true, 'nope')) && ctx.step10FailureText(false, 'nope') === 'nope',
    'WZ-13: policy failure after a saved password says so');
  // WZ-09: plain-text 400 reason survives.
})();

// WZ-04/08/10/11: source-level pins for DOM-only behaviour.
(function testWizardDomPins() {
  const src = fs.readFileSync(PAGE_PATH, 'utf8').replace(/\r\n/g, '\n');
  assert(/m\.id === 8; \}\)\[0\]/.test(src), 'WZ-04: PID step (id 8) status reads its own detail');
  assert(/lockSave\('step3Save'\)/.test(src), 'WZ-11: step 3 Save is locked');
  assert(/return step3SettleThenVerify\(thermoCount, masks\)/.test(src), 'WZ-10: step 3 verify waits to settle first');
  assert(/zz\.pid_kp > 0/.test(src), 'WZ-05: step 9 done requires every zone kp > 0');
})();

// A5: J7 (thermo_mask bit 3) choice in step 2: present, exclusive, kept by the reader, named in errors.
(function testWizardJ7() {
  const src = fs.readFileSync(PAGE_PATH, 'utf8').replace(/\r\n/g, '\n');
  const ctx = loadPageScript(noopFetch);
  assert(/class="s2tc"/.test(src) && /Input J7 \(safety processor\)/.test(src), 'A5: step 2 offers the J7 choice in the single select');
  assert(/share/.test(src), 'A5: step 2 J7 shows the shared-sensor warning');
  assert(/<option value="8"/.test(src) && !/type="checkbox" class="s2chan"/.test(src), 'A5: step 2 J7 is the exact value 8 and there are no per-channel checkboxes');
  const j7twice = ctx.validateStep2(2, [{ thermo_mask: 8 }, { thermo_mask: 8 }]);
  assert(!j7twice.valid && /J7/.test(j7twice.errors.join(' ')), 'A5: two J7 zones refused, J7 named');
  assert(ctx.validateStep2(2, [{ thermo_mask: 8 }, { thermo_mask: 1 }]).valid, 'A5: J7 on one zone and a channel on another is valid');
})();

// Owner 2026-11-28: one zone, one thermocouple.
(function testWizardOneThermocouplePerZone() {
  const ctx = loadPageScript(noopFetch);
  const two = ctx.validateStep2(1, [{ thermo_mask: 3 }]);
  assert(!two.valid && /choose one thermocouple/.test(two.errors.join(' ')) && /Zone 1/.test(two.errors.join(' ')), 'one-tc: two bits refused');
  assert(!ctx.validateStep2(1, [{ thermo_mask: 9 }]).valid, 'one-tc: channel plus J7 refused');
  const zero = ctx.validateStep2(1, [{ thermo_mask: 0 }]);
  assert(!zero.valid && /choose the thermocouple it reads/.test(zero.errors.join(' ')), 'one-tc: zero refused');
  const shared = ctx.validateStep2(2, [{ thermo_mask: 2 }, { thermo_mask: 2 }]);
  assert(!shared.valid && /zone 1 and zone 2/.test(shared.errors.join(' ')), 'one-tc: shared refused, both zones named');
  assert(ctx.validateStep2(1, [{ thermo_mask: 4 }]).valid && ctx.validateStep2(1, [{ thermo_mask: 8 }]).valid, 'one-tc: single bit accepted');
  assert(!ctx.validateStep2(0, []).valid, 'one-tc: at least one zone required');
  const html = ctx.step2ZoneRowHtml(0, { thermo_mask: 3 });
  assert(/<option value="" selected>Choose/.test(html), 'one-tc: legacy multi-bit mask shows the choose-one placeholder');
  assert(/<option value="2" selected>Input TC1/.test(ctx.step2ZoneRowHtml(0, { thermo_mask: 2 })), 'one-tc: single mask preselects its option');
})();

// Review fixes 2026-11-28 (LOW-2/5/6/7, INFO-1/2).
(function testOneTcReviewFixes() {
  const ctx = loadPageScript(noopFetch);
  assert(/<option value="8" selected>Input J7 \(safety processor\)/.test(ctx.step2ZoneRowHtml(0, { thermo_mask: 8 })), 'J7 preselect: mask 8 selects option value 8');
  assert(/<option value="" selected>Choose/.test(ctx.step2ZoneRowHtml(0, { thermo_mask: 16 })), 'INFO-1: single bit above 3 (16) shows the placeholder');
  assert(/<option value="" selected>Choose/.test(ctx.step2ZoneRowHtml(0, { thermo_mask: 0x12 })), 'INFO-1: mask 0x12 shows the placeholder, not TC1');
  assert(!ctx.validateStep2(1, [{ thermo_mask: 0x12 }]).valid, 'INFO-1: validateStep2 refuses mask 0x12');
  const v = ctx.validateStep2(2, [{ thermo_mask: 4 }, { thermo_mask: 4 }]);
  assert(/Thermocouple input TC2 is used by zone 1 and zone 2/.test(v.errors.join(' ')), 'LOW-7: duplicate message names TC2, not "channel 2"');
  // LOW-6: count raised without Apply: cards on screen (1) differ from the requested count (3).
  const doc = { querySelectorAll: () => [{}] , getElementById: () => makeElement(), querySelector: () => null, body: makeElement('body'), documentElement: makeElement('documentElement') };
  const ctx2 = loadPageScript(noopFetch, '', doc);
  assert(ctx2.step2CountUnapplied(3) === true, 'LOW-6: count 3 with 1 rendered card is unapplied');
  assert(ctx2.step2CountUnapplied(1) === false, 'LOW-6: count equal to the rendered cards is applied');
  const wsrc = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/if \(step2CountUnapplied\(thermoCountNow\)\) \{\s*rebuild\(thermoCountNow\);[\s\S]{0,300}?return;[\s\S]{0,400}?validateStep2\(thermoCountNow/.test(wsrc), 'LOW-6: Save rebuilds the cards and stops before validating when the count is unapplied');
  assert(/step2EffectiveMasks\(n, base, validCount\)/.test(wsrc), 'LOW-5: rebuild() uses step2EffectiveMasks for new zones');
  // LOW-a: the real GET always returns 3 zone entries; a zone grown past the stored count must not reuse a hidden zone's mask.
  const three = [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }];
  const eff = ctx.step2EffectiveMasks(2, three, 1);
  assert(eff[0] === 1 && eff[1] === 2, 'MED-3: grown zone 2 keeps its hidden TC1 when no visible zone uses it (' + eff.join(',') + ')');
  const eff2 = ctx.step2EffectiveMasks(3, [{ thermo_mask: 2 }, { thermo_mask: 2 }, { thermo_mask: 2 }], 1);
  assert(eff2[0] === 2 && eff2[1] === 1 && eff2[2] === 4, 'MED-3: grown rows skip a used channel (' + eff2.join(',') + ')');
  const eff3 = ctx.step2EffectiveMasks(2, [{ thermo_mask: 16 }, { thermo_mask: 3 }], 2);
  assert(eff3[0] === 16 && eff3[1] === 3, 'MED-3: visible stored rows keep an invalid mask as is, never auto-assigned (' + eff3.join(',') + ')');
  const eff4 = ctx.step2EffectiveMasks(2, [{ thermo_mask: 0 }, { thermo_mask: 0 }], 2);
  assert(eff4[0] === 0 && eff4[1] === 0, 'MED-3: a kept card left on "Choose one..." stays 0 (' + eff4.join(',') + ')');
  const eff5 = ctx.step2EffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 8 }], 1);
  assert(eff5[1] === 2, 'MED-3: a hidden J7 mask is never carried into a grown row (' + eff5.join(',') + ')');
  const eff6 = ctx.step2EffectiveMasks(4, [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }, {}], 3);
  assert(eff6[3] === 0, 'MED-3: all of TC0..TC2 used gives the grown row the placeholder 0 (' + eff6.join(',') + ')');
  // ON/OFF zones may have thermo_mask 0; heater zones still need exactly one TC.
  const eoo = ctx.step2EffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 1 }], 1);
  assert(eoo[1] === 0, 'ONOFF-TC: a grown ON/OFF row is never auto-assigned a TC (' + eoo.join(',') + ')');
  const eoh = ctx.step2EffectiveMasks(2, [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 0 }], 1);
  assert(eoh[1] === 2, 'ONOFF-TC: a grown heater row still gets the lowest unused TC (' + eoh.join(',') + ')');
  assert(ctx.zonesThermoMaskProblem({ thermo_count: 2, zones: [{ thermo_mask: 1, zone_type: 0 }, { thermo_mask: 0, zone_type: 1 }] }, null) === '', 'ONOFF-TC: wizard accepts an ON/OFF zone with mask 0');
  assert(ctx.zonesThermoMaskProblem({ thermo_count: 2, zones: [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 0 }] }, null) !== '', 'ONOFF-TC: wizard refuses a heater zone with mask 0');
  assert(ctx.zonesThermoMaskProblem({ thermo_count: 2, zones: [{ thermo_mask: 1 }, { thermo_mask: 3, zone_type: 1 }] }, null) !== '', 'ONOFF-TC: wizard refuses an ON/OFF zone with two TCs');
  assert(ctx.zonesThermoMaskProblem({ thermo_count: 2, zones: [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 0 }] }, [{ thermo_mask: 1 }, { thermo_mask: 0, zone_type: 1 }]) === '', 'ONOFF-TC: liveZones type overrides stored type');
  const v16 = ctx.validateStep2(2, [{ thermo_mask: 16 }, { thermo_mask: 16 }]);
  assert(!/TC4/.test(v16.errors.join(' ')), 'INFO: mask 16 never prints TC4');
  // LOW-c: rebuild() merges the cards already on screen so name/TC edits survive an unapplied count change.
  assert(/var base = step2ReadCurrentZones\(kept, zones\);/.test(wsrc) && /document\.querySelectorAll\('#stepBody2 \.zonecard'\)\.length;\s*var kept/.test(wsrc), 'LOW-c: rebuild() reads the rendered cards before redrawing');
  // LOW-e: zero zones refused up front.
  assert(/function submitZonesConfig\(data, liveZones, extraParams\) \{[\s\S]{0,400}?\(data\.thermo_count \|\| 0\) >= 1[\s\S]{0,200}?At least one zone is required/.test(wsrc), 'LOW-e: submitZonesConfig front-checks thermo_count >= 1 (source)');
  const ctx4 = loadPageScript(noopFetch);
  ctx4.submitZonesConfig({ thermo_count: 0, zones: [] }, []).then(() => assert(false, 'LOW-e: zero zones must reject'), (e) => {
    assert(/at least one zone is required -- set the zone count in step 3/i.test(e.message), 'LOW-e: zero zones refused with a clear message (' + e.message + ')');
  });
  // INFO-2: submitZonesConfig refuses a legacy zero/multi-bit mask before posting, naming the zone.
  let posted = false;
  const ctx3 = loadPageScript(makeFetch((u, o) => { if (o && o.method === 'POST') posted = true; return { ok: true, status: 200, body: {} }; }));
  const bad = { thermo_count: 2, relay_count: 1, timing_profiles: [], zones: [{ thermo_mask: 1 }, { thermo_mask: 3 }] };
  ctx3.submitZonesConfig(bad, bad.zones).then(() => assert(false, 'INFO-2: multi-bit mask must reject'), (e) => {
    assert(/Zone 2 must use exactly one thermocouple -- fix it on the zones page \(\/settings\/zones\) or in step 3/.test(e.message) && !posted, 'INFO-2: multi-bit mask refused before the POST, zone 2 named (' + e.message + ')');
  });
  const zero = { thermo_count: 1, relay_count: 1, timing_profiles: [], zones: [{ thermo_mask: 0 }] };
  ctx3.submitZonesConfig(zero, zero.zones).then(() => assert(false, 'INFO-2: zero mask must reject'), (e) => {
    assert(/Zone 1 must use exactly one thermocouple/.test(e.message) && !posted, 'INFO-2: zero mask refused before the POST');
  });
})();

// F1/F3/F4: J7 zone posts cal 0, step 3 is read-only for J7, shared-sensor message is 1-based.
(function testWizardJ7Behavior() {
  const ctx = loadPageScript(noopFetch);
  const q = ctx.zoneToPostParams({ thermo_mask: 8, cal_offset_c: 2.5, tc_type: 3 }, 0).join('&');
  assert(/z0_cal=0(&|$)/.test(q), 'F1: mask-8 zone POST carries cal 0 despite stored cal');
  const q2 = ctx.zoneToPostParams({ thermo_mask: 1, cal_offset_c: 2.5 }, 0).join('&');
  assert(/z0_cal=2\.5(&|$)/.test(q2), 'F1: ordinary zone still posts its cal');
  const html = ctx.step3ZoneRowHtml(0, { thermo_mask: 8, tc_type: 3, cal_offset_c: 2.5 });
  assert(/readonly/.test(html) && /J7 \(safety processor\)/.test(html) && !/<select class="s3type"/.test(html) && !/type="number" step="0.1" class="s3cal"/.test(html),
    'F3: step 3 row for J7 is read-only "J7 (safety processor)"');
  const html2 = ctx.step3ZoneRowHtml(0, { thermo_mask: 1, tc_type: 3, cal_offset_c: 2.5 });
  assert(/<select class="s3type"/.test(html2), 'F3: step 3 ordinary zone keeps its select');
  const v = ctx.validateStep2(2, [{ thermo_mask: 8 }, { thermo_mask: 8 }]);
  assert(/zone 1 and zone 2/.test(v.errors.join(' ')) && /J7/.test(v.errors.join(' ')), 'F4: message is 1-based and says J7');
  const v2 = ctx.validateStep2(3, [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 1 }]);
  assert(/Thermocouple input TC0 is used by zone 1 and zone 3/.test(v2.errors.join(' ')), 'F4: channel message is 1-based zones');
})();

// ---- Second Save on the same page (owner report 2026-12-05: "save and mark done ... fails the
// second time i hit it without refreshing the page"). Each zones POST bumps the board's
// generation; submitZonesConfig must adopt the new one so the next Save sends it, not the stale
// one its step's GET saw (which the board refuses 409 zones_config_stale).
const secondSaveTest = (function testSecondSaveAdoptsNewGeneration() {
  let gen = 7;
  const posted = [];
  const ctx = loadPageScript(makeFetch((url, opts) => {
    if (opts && opts.method === 'POST' && url === '/api/zones') {
      const m = /expected_generation=(\d+)/.exec(opts.body);
      posted.push(m ? Number(m[1]) : null);
      if (m && Number(m[1]) !== gen) return { ok: false, status: 409, body: { error: 'zones_config_stale' } };
      gen++;
      return { ok: true, status: 200, body: {} };
    }
    if (url === '/api/zones') return { ok: true, status: 200, body: { generation: gen } };
    return { ok: true, status: 200, body: {} };
  }));
  const data = {
    thermo_count: 1, relay_count: 1, generation: 7, timing_profiles: [{ name: 'Profile 0' }],
    zones: [{ name: 'Zone 1', relay_mask: 1, thermo_mask: 1, tc_type: 3, cal_offset_c: 0 }],
  };
  return ctx.submitZonesConfig(data, data.zones)
    .then(() => ctx.submitZonesConfig(data, data.zones))
    .then(() => {
      assert(posted[0] === 7 && posted[1] === 8, 'second Save sends the post-save generation (posted ' + posted.join(',') + ')');
      assert(data.generation === 9, 'data.generation tracks the board after each Save (got ' + data.generation + ')');
    }, (e) => assert(false, 'second Save on the same page must not be refused: ' + (e && e.message)));
})();
// HOTSAVE: a refused zones save carrying a plain-words "reason" (maximum temperature below what the kiln reads now)
// shows that sentence in the wizard, never the raw JSON body.
const reasonTest = (function testZonesRefusalShowsPlainReason() {
  const sentence = 'The kiln is at 883 F now. Set the maximum temperature to 901 F or more, or save it after the kiln cools.';
  const ctx = loadPageScript(makeFetch((url, opts) => {
    if (opts && opts.method === 'POST' && url === '/api/zones') {
      return { ok: false, status: 409, body: { ok: false, error: 'max_temp_below_live', reason: sentence } };
    }
    return { ok: true, status: 200, body: {} };
  }));
  const data = {
    thermo_count: 1, relay_count: 1, generation: 7, timing_profiles: [{ name: 'Profile 0' }],
    zones: [{ name: 'Zone 1', relay_mask: 1, thermo_mask: 1, tc_type: 3, cal_offset_c: 0 }],
  };
  return ctx.submitZonesConfig(data, data.zones).then(
    () => assert(false, 'a refused zones save must reject'),
    (e) => assert(e && e.message === sentence, 'the wizard shows the plain sentence, not JSON (got ' + (e && e.message) + ')'));
})();
(function testCopyPassingStepsAdoptGeneration() {
  const wsrc = fs.readFileSync(PAGE_PATH, 'utf8');
  const n = (wsrc.match(/submitZonesConfig\(dataCopy,[^\n]*\n\s*data\.generation = dataCopy\.generation;/g) || []).length;
  const calls = (wsrc.match(/submitZonesConfig\(dataCopy,/g) || []).length;
  assert(calls >= 2 && n === calls, 'every step that submits a copy of its data copies the new generation back (' + n + '/' + calls + ')');
})();

(function testStep7DerivedCtTopology() {
  const ctx = loadPageScript(noopFetch);
  const m = (t, a, b2, c) => {
    const o = {};
    if (t !== undefined) o[799] = { set: true, value: t };
    [a, b2, c].forEach((v, i) => { if (v !== undefined) o[800 + i] = { set: true, value: v }; });
    return o;
  };
  assert(ctx.step7DerivedCtTopology(m(0, 0, 1, 2)) === 0, 'topo: identity map is per-zone');
  assert(ctx.step7DerivedCtTopology(m(1, 1, 0, 2)) === 0, 'topo: permuted map (799 reads 1) is still per-zone');
  assert(ctx.step7DerivedCtTopology(m(1, 2, 2, 2)) === 1, 'topo: {2,2,2} is summed');
  assert(ctx.step7DerivedCtTopology(m(1)) === 1, 'topo: map unset falls back to 799');
  assert(ctx.step7DerivedCtTopology(m(undefined, 2, 2)) === null, 'topo: nothing usable is unknown');
  assert(ctx.step7ShouldPostCtTopology(0, '0') === false, 'topo: unchanged select does not post 799');
  assert(ctx.step7ShouldPostCtTopology(0, '1') === true, 'topo: changed select posts 799');
  assert(ctx.step7ShouldPostCtTopology(null, '0') === true, 'topo: previously unknown select posts 799');
})();

(function testStep7PostsTopologyOnlyWhenChanged() {
  const wsrc = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/step7ShouldPostCtTopology\(ctTopoLoaded, fields\.ctTopology\)\)\s*\{\s*pairs\.push\(\{ id: 799/.test(wsrc),
    'topo: Stage & commit pushes the 799 pair only behind step7ShouldPostCtTopology');
})();

// CT setup in step 8 (P2): typed cal rows, map selects and per-channel guided widgets are gone; one guided widget.
(function testStep7CtSetupSection() {
  const src = fs.readFileSync(PAGE_PATH, 'utf8').replace(/\r\n/g, '\n');
  assert(!/ct-cal-afs|ct-cal-apply|ct-cal-zeromv|s7CtMapSel|s7CtCalWrap|cgc-live|cgc-open|cgc-host|wireStep7CtCalButtons|kcCtGuidedCal/.test(src),
    'ct-setup: typed cal rows, map selects and per-channel guided widgets removed from the wizard');
  const pairs = src.slice(src.indexOf('function step7BuildBodyPairs'), src.indexOf('var STEP7_TC_TYPES') > 0 ? src.indexOf('/* ==========================================================================\n * DOM wiring below'): 0);
  assert(!/id: 26[234]/.test(pairs) && /id: 265/.test(pairs), 'ct-setup: Stage & commit posts no 262-264 but still posts 265');
  assert(/id="s7CtSetup" style="display:none"/.test(src) && /ctInstalledCommitted === 1 && window\.kcCtCommission/.test(src),
    'ct-setup: section hidden unless committed ct_installed=1');
  assert(/kcCtCommission\.mount\(/.test(src), 'ct-setup: widget mounted via kcCtCommission');
  const detail = src.slice(src.indexOf('function gRenderStepDetail'));
  assert(/if \(step7Cc\) \{ step7Cc\.stop\(\); step7Cc = null; \}/.test(detail.slice(0, detail.indexOf('renderPromise'))),
    'ct-setup: gRenderStepDetail stops the widget (poll timer and pagehide) when leaving step 8 (id 7)');
  assert(/Do this after the sensor setup above/.test(src), 'verify: the section intro says when to run');
  assert(/id="s7Verify" style="display:none"/.test(src) && /if \(ctInstalledCommitted === 1\) \{\s*document\.getElementById\('s7Verify'\)\.style\.display = '';/.test(src),
    'verify: section hidden unless committed ct_installed=1');
  assert(/ctVerifyStopPoll\(\);/.test(detail.slice(0, detail.indexOf('renderPromise'))) &&
    /function renderStep7\(\) \{\s*var el = document\.getElementById\('stepBody7'\);\s*ctVerifyStopPoll\(\);/.test(src),
    'verify: the sweep poll timer is stopped on every step re-render and on leaving the step');
  assert(!/title: 'CT mapping verification'/.test(src) && /readinessKeys: \['safety_commissioned', 'ct_attribution'\]/.test(src),
    'verify: step 7 carries both readiness keys; no separate id 8 CT step');
  const save = src.slice(src.indexOf("getElementById('step7Save').addEventListener"), src.indexOf("var tcTypeRaw = document.getElementById('s7TcType')"));
  assert(/if \(step7Cc && step7Cc\.view\(\)\.active\) \{[^}]*The sensor setup is still running\. Finish it first[^}]*return;\s*\}/.test(save),
    'ct-setup: Stage & commit refuses with a what-to-do message while CT setup runs (it holds the config writer)');
})();

// FX-C P3: leaving step 8 with a live CT setup run asks first; Refresh/re-render never cancels.
const ctLeaveTest = (function testLeavingCtSetupAsks() {
  function setup(active, answer) {
    const ctx = loadPageScript(noopFetch, '#step=7');
    const rec = { asked: [], cancelled: 0, stopped: 0 };
    ctx.window.kcConfirm = (m) => { rec.asked.push(m); return Promise.resolve(answer); };
    ctx.window.kcCtCommission = { leaveMessage: 'Leaving this step cancels the sensor setup, switches any heater off and saves nothing. Leave?' };
    return runMicrotasks().then(() => {
      ctx.step7Cc = { isActive: () => active, cancelRun: () => { rec.cancelled++; return Promise.resolve(); }, stop: () => { rec.stopped++; } };
      return { ctx, rec };
    });
  }
  return setup(true, false).then(({ ctx, rec }) => {
    const before = ctx.gRenderNavCount;
    ctx.window.location.hash = ''; // the navigation already changed the hash when the listener runs
    return ctx.gRenderTarget('overview').then(() => {
      assert(rec.asked.length === 1 && /Leaving this step cancels the sensor setup, switches any heater off and saves nothing\. Leave\?/.test(rec.asked[0]), 'leaving step 8 with a live run asks the operator');
      assert(rec.cancelled === 0 && ctx.gRenderNavCount === before && ctx.window.location.hash === '#step=7',
        'answering No stays on step 8: nothing cancelled, nothing rendered, hash restored');
    });
  }).then(() => setup(true, true)).then(({ ctx, rec }) => {
    const before = ctx.gRenderNavCount;
    return ctx.gRenderTarget('overview').then(() => {
      assert(rec.cancelled === 1 && ctx.gRenderNavCount === before + 1, 'answering Yes cancels the run (heat off) and navigates');
    });
  }).then(() => setup(true, true)).then(({ ctx, rec }) => {
    ctx.gRenderTarget(7);
    assert(rec.asked.length === 0 && rec.cancelled === 0, 're-rendering step 8 itself (reload, progress save) never asks or cancels');
  }).then(() => setup(false, true)).then(({ ctx, rec }) => {
    ctx.gRenderTarget('overview');
    assert(rec.asked.length === 0, 'no live run: leaving step 8 does not ask');
  });
})();

// ---- Owner 2026-12-18: an active safety trip (class runtime) is NOT a setup
// item. It must not make the gate incomplete, must not appear in the setup
// reasons or get a setup "Fix this" link, but must still show as a runtime notice.
(function testRuntimeTripIsNotSetup() {
  const ctx = loadPageScript(noopFetch);
  const allDoneProgress = {
    version: 1,
    steps: Object.fromEntries(ctx.WIZARD_STEPS.map((s) => [String(s.id), { state: 'done' }])),
  };
  const stepKeyItems = ctx.WIZARD_STEPS.reduce((acc, s) => acc.concat(s.readinessKeys.map((k) => item(k, 'ok'))), []);
  const trip = { key: 'safety_trip', label: 'Safety processor trip status', status: 'not_done', class: 'runtime',
    detail: 'safety trip latched (diag_trip_mask 0x0080): S7 E-stop -- release the E-stop, then Clear Trip on the Safety page', fix_url: '/safety' };
  const r = readinessOf(stepKeyItems.concat([trip]));
  const merged = ctx.mergeAllSteps(allDoneProgress, r);
  const gate = ctx.computeCompleteness(merged, r);
  assert(gate.complete === true, 'an active trip alone does not make setup incomplete');
  assert(!/Fix this/.test(ctx.gateReasonsHtml(gate.reasons)) && gate.reasons.length === 0, 'no setup reason / Fix this link for a trip');
  assert(gate.runtime.length === 1 && gate.runtime[0].key === 'safety_trip', 'trip is reported in the runtime list');
  const html = ctx.runtimeNoticeHtml(gate.runtime);
  assert(/safety trip latched/.test(html) && /firing will be refused/i.test(html) && /Clear Trip/.test(html) &&
    /href="\/safety"/.test(html) && !/Fix this/.test(html) && !/Setup NOT complete/.test(html),
    'runtime notice says latched, refused, Clear Trip, links /safety, no setup wording');
  // A link-down (cannot_yet) trip item must not claim a latched trip.
  const htmlDown = ctx.runtimeNoticeHtml([{ key: 'safety_trip', label: 'Safety processor trip status', status: 'cannot_yet',
    detail: 'safety link is down -- cannot tell tripped from unknown', fix_url: '/safety' }]);
  assert(!/trip latched/.test(htmlDown) && /not ready yet/.test(htmlDown), 'cannot_yet trip item uses generic wording, not "latched"');
  // A real setup item still produces setup reasons with its Fix this link.
  const setupBad = { key: 'network', label: 'Network configured', status: 'not_done', class: 'setup', detail: 'no wifi', fix_url: '/wifi' };
  const r2 = readinessOf(stepKeyItems.concat([trip, setupBad]));
  const g2 = ctx.computeCompleteness(ctx.mergeAllSteps(allDoneProgress, r2), r2);
  assert(g2.complete === false && g2.reasons.some((x) => x.step_id === 1) &&
    /Go to step|Open/.test(ctx.gateReasonsHtml(g2.reasons)) && g2.runtime.length === 1,
    'a real setup item still blocks with Fix this, trip stays runtime');
  // The list has its own link to the step: the sentence before it does not say "Go to step N." as well.
  const rl = readinessOf(stepKeyItems.concat([setupBad]));
  const hl = ctx.gateReasonsHtml(ctx.computeCompleteness(ctx.mergeAllSteps(allDoneProgress, rl), rl).reasons);
  assert((hl.match(/Go to step/g) || []).length === 1, 'the step is named once, in the link: ' + hl);
  assert(ctx.mergeAllSteps(allDoneProgress, rl).every((m) => m.id !== 1 || !/Go to step/.test(m.detail)), 'a step is not told to go to itself');
  // A new kiln has no stored zones: that is step 3 work, not a storage fault. Any other storage detail stays a fault.
  const emptyStore = { key: 'storage', label: 'x', status: 'not_done', detail: 'storage was reset or found empty -- commission zones at /settings/zones or restore a backup' };
  assert(ctx.plainItem(emptyStore).step === 2 && /No zone settings are saved yet/.test(ctx.plainItem(emptyStore).text), 'empty storage leads to the zones step');
  const badStore = { key: 'storage', label: 'x', status: 'not_done', detail: 'zone config failed to load cleanly (crc) -- see /settings/zones' };
  assert(ctx.plainItem(badStore).step === null && ctx.plainItem(badStore).url === '/settings/zones', 'a load fault stays a fault');
  // Class missing => setup (fail closed).
  const r3 = readinessOf([{ key: 'safety_trip', label: 'x', status: 'not_done', detail: '', fix_url: '/safety' }]);
  assert(ctx.computeCompleteness([], r3).complete === false, 'item without class field is treated as setup');
})();

// WIZ2-R2 M2: the confirm box lists a zone that step 4 switches from Off to On
(function testStep4ModeConfirmLines() {
  const ctx = loadPageScript(noopFetch);
  const prior = [{ control_mode: 0, zone_type: 0 }, { control_mode: 0, zone_type: 0 }, { control_mode: 2, zone_type: 0 }];
  const live = (modes) => modes.map((m, i) => Object.assign({}, prior[i], { control_mode: m }));
  assert(JSON.stringify(ctx.step4ModeConfirmLines(prior, live([2, 2, 2]), 3)) === JSON.stringify(['Zones 1 and 2: temperature control switched on (it was off)']), 'step4 M2: zones 1 and 2 Off -> On are listed together');
  assert(JSON.stringify(ctx.step4ModeConfirmLines(prior.slice(0, 1), live([2]), 1)) === JSON.stringify(['Zone 1: temperature control switched on (it was off)']), 'step4 M2: a single zone reads "Zone 1: temperature control On (was Off)"');
  assert(ctx.step4ModeConfirmLines(prior, live([0, 0, 2]), 3).length === 0, 'step4 M2: Off stays Off lists nothing');
  assert(ctx.step4ModeConfirmLines(prior, live([2, 0, 2]), 3)[0] === 'Zone 1: temperature control switched on (it was off)', 'step4 M2: only the zone that changes is listed');
  const onoff = [{ control_mode: 0, zone_type: 0 }];
  assert(ctx.step4ModeConfirmLines(onoff, [{ control_mode: 2, zone_type: 1 }], 1).length === 0, 'step4 M2: an on/off device has no temperature control line');
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, false, false) === '2', 'step4 M2: all Off and step 4 never done: On preselected (such a kiln cannot fire)');
  assert(ctx.step4ModeChoiceFor({ control_mode: 0 }, true, false) === '0', 'step4 M2: all Off with step 4 done stays Off');
  const wsrc = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/var lines = modeLines\.concat\(onOffLines\);/.test(wsrc), 'step4 M2: the confirm box gets the mode lines too');
})();
// WIZ2-R2 M3: step 7 writes only values that were read from the safety processor after the link came up
(function testStep7ValuesRead() {
  const ctx = loadPageScript(noopFetch);
  const base = { link_up: true, unset_reporting_reliable: true, stale: false, params: [] };
  assert(ctx.step7ValuesRead(base) === true, 'step7 M3: link up, reliable, not stale = read');
  assert(ctx.step7ValuesRead(Object.assign({}, base, { link_up: false })) === false, 'step7 M3: link down = not read');
  assert(ctx.step7ValuesRead(Object.assign({}, base, { unset_reporting_reliable: false })) === false, 'step7 M3: unset flags not reliable (link just came up, old firmware) = not read');
  assert(ctx.step7ValuesRead(Object.assign({}, base, { stale: true })) === false, 'step7 M3: stale cache = not read');
  assert(ctx.step7ValuesRead(null) === false && ctx.step7ValuesRead({ link_up: true, unset_reporting_reliable: true }) === false, 'step7 M3: no answer or no params = not read');
  const wsrc = fs.readFileSync(PAGE_PATH, 'utf8');
  assert(/if \(!step7ValuesRead\(freshCommissioning\)\) \{\s*return \{ ok: false, message: 'Nothing was saved\. ' \+ STEP7_NOT_READ_TEXT \};/.test(wsrc), 'step7 M3: step7Commit refuses when the values were not read');
  assert(/id="step7Retry">Try again/.test(wsrc), 'step7 M3: the not-read state offers Try again');
  assert(/\.catch\(function \(e\) \{\s*\/\* L5/.test(wsrc), 'step7 L5: a save with no answer ends in a message');
  assert(/newlyOnOff \? postStepStateOrThrow\(4, 'pending', STEP4_REOPEN_NOTE\)[\s\S]{0,200}submitZonesConfig\(dataCopy/.test(wsrc), 'step2 L4: the reopen mark is written before the zones save');
})();

// ---- WIZ-A2: rulings 1-13 ----
(function testWizA2Rulings() {
  const ctx = loadPageScript(noopFetch);
  const byKey = (k, st) => ({ [k]: { status: st, label: k, detail: '' } });
  // Ruling 9: one order list; the number shown is the position in it; ids do not change.
  assert(JSON.stringify(ctx.WIZARD_ORDER) === JSON.stringify([0, 1, 2, 3, 4, 5, 6, 7, 11, 8, 10, 9]), 'ruling 9: order list');
  assert(ctx.stepLabel(11) === 9 && ctx.stepLabel(8) === 10 && ctx.stepLabel(9) === 12 && ctx.stepLabel(2) === 3, 'ruling 9: shown numbers follow the order list');
  assert(ctx.SETUP_WIZARD_LAYOUT === 7 && ctx.WIZARD_STEPS.length === 12, 'layout 7, twelve steps');
  const merged = ctx.mergeAllSteps({ version: 1, steps: {} }, { items: [], byKey: {} }, {});
  assert(merged.map((s) => s.id).join() === '0,1,2,3,4,5,6,7,11,8,10,9' && merged[8].num === 9, 'ruling 9: mergeAllSteps follows the order and numbers it');
  // Ruling 5: set but not saved is "check", saved and agreeing is done, saved and disagreeing is regressed.
  const s3 = ctx.WIZARD_STEPS.filter((x) => x.id === 3)[0];
  const okAll = {}; s3.readinessKeys.forEach((k) => Object.assign(okAll, byKey(k, 'ok')));
  const chk = ctx.computeStepState(s3, { state: 'pending' }, okAll);
  assert(chk.state === 'check' && chk.detail === '', 'ruling 5: ok readiness without a save is state check, word said once');
  // WIZ-C 5: on a blank kiln (nothing saved) the word is "Not answered yet"; once something is saved it is "Already set, please check".
  const blankM = ctx.mergeAllSteps({ version: 1, steps: {} }, { items: Object.keys(okAll).map((k) => item(k, 'ok')) }, {});
  const blank3 = blankM.filter((x) => x.id === 3)[0];
  assert(blank3.state === 'check' && blank3.word === 'Not answered yet', 'wiz-c 5: blank kiln: a default value is "Not answered yet" (' + blank3.word + ')');
  const usedM = ctx.mergeAllSteps({ version: 1, steps: { 1: { state: 'done' } } }, { items: Object.keys(okAll).map((k) => item(k, 'ok')) }, {});
  assert(usedM.filter((x) => x.id === 3)[0].word === 'Already set, please check', 'wiz-c 5: after a save the word is "Already set, please check"');
  const reg = ctx.computeStepState(s3, { state: 'done' }, Object.assign({}, okAll, byKey(s3.readinessKeys[0], 'not_done')));
  assert(reg.state === 'regressed' && !/Needs another look/.test(reg.detail), 'wiz-c 5: the regressed detail does not repeat the state word (' + reg.detail + ')');
  // WIZ-C 4: ready is not shown while the thermocouple type step is in state check; the step is named
  const g4 = ctx.computeCompleteness([{ id: 3, title: 'Thermocouple types', state: 'check', safety: false }], { items: [{ key: 'network', status: 'ok' }] });
  assert(!g4.complete && g4.reasons.some((r) => r.step_id === 3), 'wiz-c 4: thermocouple type in state check blocks "ready" and links the step');
  const g4b = ctx.computeCompleteness([{ id: 3, title: 'Thermocouple types', state: 'done', safety: false }], { items: [{ key: 'network', status: 'ok' }] });
  assert(g4b.complete, 'wiz-c 4: done thermocouple type does not block');
  // WIZ-C 8: the final check is Done when nothing else is missing, pending otherwise
  const fin = (m) => m.filter((x) => x.id === 9)[0];
  const allKeys = []; ctx.WIZARD_STEPS.forEach((x) => x.readinessKeys.forEach((k) => allKeys.push(k)));
  const allDone = { version: 1, steps: {} }; ctx.WIZARD_STEPS.forEach((x) => { allDone.steps[x.id] = { state: 'done' }; });
  const rdOk = { items: allKeys.map((k) => item(k, 'ok')) };
  assert(fin(ctx.mergeAllSteps(allDone, rdOk, { onoffCount: 0 })).state === 'done', 'wiz-c 8: final check is Done when nothing else is missing');
  const rdBad = { items: allKeys.map((k) => item(k, k === 'network' ? 'not_done' : 'ok')) };
  assert(fin(ctx.mergeAllSteps(allDone, rdBad, { onoffCount: 0 })).state === 'pending', 'wiz-c 8: final check pending while something is missing');
  // WIZ-C 3: a zone on J7
  const zd = { zones: [{ zone_type: 0, thermo_mask: 1, tc_sheath_tau_s: 0 }, { zone_type: 0, thermo_mask: 8, tc_sheath_tau_s: 60 }] };
  assert(/Zone 2 reads this same thermocouple/.test(ctx.step7J7ZoneText(zd, 2)) && /separate/.test(ctx.step7J7ZoneText({ zones: [{ thermo_mask: 1 }] }, 1)), 'wiz-c 3: J7 zone text');
  assert(ctx.step7TubeDiffText(zd, 2, 60) === '' && /Zone 2/.test(ctx.step7TubeDiffText(zd, 2, 0)), 'wiz-c 3: a tube answer that differs is pointed out');
  assert(ctx.computeStepState(s3, { state: 'done' }, okAll).state === 'done', 'ruling 5: saved and ok is done');
  // Ruling 8: emergency stop takes its state from readiness only, one text everywhere.
  const s11 = ctx.WIZARD_STEPS.filter((x) => x.id === 11)[0];
  assert(ctx.computeStepState(s11, { state: 'done' }, byKey('estop_verified', 'not_done')).state === 'regressed', 'ruling 8: stored done but not verified is regressed');
  assert(ctx.computeStepState(s11, { state: 'pending' }, byKey('estop_verified', 'ok')).state === 'done', 'ruling 8: verified on the board is done');
  assert(ctx.estopNotTestedText() === 'The emergency stop has not been tested yet. Setup, step 9.', 'ruling 8: the one text');
  // Ruling 7: no on/off zone means step 5 (id 4) needs nothing.
  const s4 = ctx.WIZARD_STEPS.filter((x) => x.id === 4)[0];
  assert(ctx.computeStepState(s4, { state: 'pending' }, byKey('control_mode', 'not_done'), { onoffCount: 0 }).state === 'done', 'ruling 7: no on/off zone, step satisfied');
  assert(ctx.zoneUsesPid({ zone_type: 0, control_mode: 2 }) === true && ctx.zoneUsesPid({ zone_type: 1, control_mode: 2 }) === false && ctx.zoneUsesPid({ zone_type: 0, control_mode: 0 }) === false, 'ruling 12: gains only for PID zones');
  // Ruling 3: one table; type K ends at 1372; the stored 1355 stays valid.
  assert(ctx.tcMaxC(3) === 1372 && ctx.tcMaxC(1) === 1000, 'ruling 3: thermocouple range table');
  assert(ctx.tcMaxRefusal('Zone 1', 1355, 3) === '', 'ruling 3: a stored 1355 C with type K is valid');
  assert(/Zone 1 .* is hotter than a .* can measure/.test(ctx.tcMaxRefusal('Zone 1', 1400, 3)) && /other unit/.test(ctx.tcMaxRefusal('Zone 1', 1400, 3)), 'ruling 3: refusal names the range and offers the other unit');
  // Ruling 3 used in step 6 and 7, ruling 2: unchanged values are not re-judged.
  const v6 = ctx.validateStep6([{ zone_type: 0, tc_type: 3, max_temp_c: 1355, max_ramp_c_per_hr: 200 }], null, [], 3);
  assert(v6.valid === true, 'ruling 3: step 6 accepts 1355 C on type K');
  const v6b = ctx.validateStep6([{ zone_type: 0, tc_type: 3, max_temp_c: 1400, max_ramp_c_per_hr: 200 }], null, [], 3);
  assert(v6b.valid === false, 'ruling 3: step 6 refuses 1400 C on type K');
  // Ruling 4: a new minimum above 0 C is refused.
  const v6c = ctx.validateStep6([{ zone_type: 0, tc_type: 3, max_temp_c: 1000, max_ramp_c_per_hr: 200, min_temp_c: 50 }], null, [{ min_temp_c: 0 }], 3);
  assert(v6c.valid === false && /lowest temperature/i.test(v6c.errors.join(' ')), 'ruling 4: a new minimum above 0 C is refused');
  // Ruling 10: live temperature from the real serializer output.
  const fx = JSON.parse(fs.readFileSync(__dirname + '/fixtures/status_live_temps.json', 'utf8'));
  assert(ctx.zoneLiveReading(fx, 1).c === 21.5 && ctx.zoneLiveReading(fx, 2).c === 823.4, 'ruling 10: channels[] by mask bit from the real serializer output');
  assert(ctx.zoneLiveReading(fx, 4).valid === false, 'ruling 10: a faulted channel gives no reading');
  assert(ctx.zoneLiveReading(fx, 8).c === 815.5, 'ruling 10: mask 8 reads safety_temp_c');
  assert(ctx.zoneLiveReading({ channels: fx.channels, safety_temp_c: null }, 8).valid === false, 'ruling 10: null safety temperature is no reading');
  // Ruling 12: one zone turns the cross-zone guard into "deliberately off" without the board's help.
  const norm = ctx.normaliseReadiness({ items: [{ key: 'guard_cross_zone', status: 'cannot_yet', label: 'g', detail: '' }] }, { thermoCount: 1, onoffCount: 0 });
  assert(norm.items[0].status === 'deliberately_off', 'ruling 12: one zone, cross-zone guard deliberately off');
})();

// A read that gets no answer is asked again (twice at most); a real answer and a cancelled login are taken as they are.
const retryTest = (async function testReadRetries() {
  const ctx = loadPageScript(noopFetch);
  await runMicrotasks();
  ctx.FETCH_RETRY_MS = 1;
  ctx.window.kcIsAuthCancelled = (e) => !!(e && e.name === 'AuthCancelled');
  const run = async (answers) => {
    let calls = 0;
    ctx.fetch = () => { const a = answers[Math.min(calls, answers.length - 1)]; calls++; return a instanceof Error ? Promise.reject(a) : Promise.resolve({ ok: a < 400, status: a, json: () => Promise.resolve({ v: a }) }); };
    const keep = setInterval(() => {}, 50);
    const r = await ctx.fetchJsonOr('/api/zones', 'FB'); clearInterval(keep);
    return { r, calls };
  };
  const gone = new Error('Failed to fetch'); const login = new Error('x'); login.name = 'AuthCancelled';
  let x = await run([gone, 200]); assert(x.calls === 2 && x.r.v === 200, 'read: one missed answer is asked again and the second answer is used');
  x = await run([gone]); assert(x.calls === 3 && x.r === 'FB', 'read: no answer three times gives up (' + x.calls + ' tries)');
  x = await run([503, 200]); assert(x.calls === 2 && x.r.v === 200, 'read: a busy controller (503) is asked again');
  x = await run([404]); assert(x.calls === 1 && x.r === 'FB', 'read: a refusal is not asked again');
  x = await run([login]); assert(x.calls === 1 && x.r === 'FB', 'read: a cancelled login is not asked again');
})();

Promise.all([secondSaveTest, reasonTest, ctLeaveTest, retryTest, zonePowerTest]).then(() => {
  console.log('');
  console.log((passed + failed) + ' assertions, ' + passed + ' passed, ' + failed + ' failed');
  if (failed > 0) {
    console.log('FAILED: ' + failures.join(', '));
    process.exitCode = 1;
  }
});

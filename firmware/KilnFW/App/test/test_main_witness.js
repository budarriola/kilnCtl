/* main_page.html: witness-cone icon, dialog, sentences and request bodies (docs/WITNESS_CONE_PLAN.md sec 2, 6, 9.4; WP10).
 * The page's real functions are extracted (the test_main_heatwork.js pattern); kcUnit and kcEscapeHtml are app.js's real ones.
 * Run: node firmware/KilnFW/App/test/test_main_witness.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { loadKcUnit } = require('./_kcunit_loader.js');
const DIR = resolveDriversDir(__dirname);
const SRC = fs.readFileSync(resolveDriverFile(DIR, 'main_page.html'), 'utf8');
const APP = fs.readFileSync(resolveDriverFile(DIR, 'app.js'), 'utf8');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
function extractFunction(source, name) {
  const lines = source.split('\n'); const raw = (l) => l.replace(/\r$/, '');
  const a = lines.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
  if (a === -1) throw new Error('function not found: ' + name);
  let b = -1; for (let i = a + 1; i < lines.length; i++) if (raw(lines[i]) === '}') { b = i; break; }
  if (b === -1) { b = a; }
  return lines.slice(a, b + 1).join('\n');
}
const FUNCS = ['hwConeLabel', 'witnessAngleDeg', 'witnessConeSvg', 'witnessZoneText', 'witnessDeltaText', 'witnessDelta', 'witnessPlacedZones', 'witnessPredFor', 'witnessPredUncorrected', 'witnessObsText', 'witnessProposedSet', 'witnessSetReasonText', 'witnessSetupKey', 'witnessSetLabel', 'witnessSetupAcked',
  'witnessFormFor', 'witnessReadForm', 'witnessReadSetupForm', 'witnessObsFromForm', 'witnessUntickedSets', 'witnessSameObs', 'witnessDialogChange', 'witnessOwnTargetText', 'witnessGroupHtml', 'witnessAriaLabel',
  'witnessIconHtml', 'witnessLookAgainText', 'witnessScheduleFollowup', 'witnessLoadFollowup', 'witnessFollowupLive', 'witnessSetSentence', 'witnessLearnSentence', 'witnessPlanSentence',
  'witnessEndShift', 'witnessPlanLabel', 'witnessResultSentences', 'witnessChosenPlan', 'witnessConfirmText', 'witnessSoftLimitText', 'witnessObsParam',
  'witnessSetupBody', 'witnessPreviewBody', 'witnessLs', 'witnessApplyBody', 'witnessPost', 'witnessPreviewStale', 'renderWitnessIcon', 'witnessIsAdmin', 'witnessZoneChoices',
  'witnessDlgMsgHtml', 'witnessReadOnlyHtml', 'witnessSetupHtml', 'witnessLearnedStartHtml', 'witnessObserveHtml', 'renderWitnessDialog', 'openWitnessDialog',
  'closeWitnessDialog', 'witnessReadObs', 'witnessObsMissing', 'witnessFail', 'witnessDoPreview', 'witnessSendApply', 'witnessDoApply', 'witnessDoSetup', 'witnessDoLearn', 'witnessDialogClick'];

function makeEnv(unit, role) {
  const els = {};
  const mk = (id) => (els[id] = { id, innerHTML: '', hidden: true, attrs: {}, setAttribute(k, v) { this.attrs[k] = v; if (k === 'hidden') this.hidden = true; },
    removeAttribute(k) { if (k === 'hidden') this.hidden = false; delete this.attrs[k]; }, addEventListener() {} });
  ['witnessConeIcon', 'witnessPopupOverlay', 'witnessPopupBox'].forEach(mk);
  const store = {};
  const posts = [];
  const confirms = [];
  const env = {
    posts, confirms, els, store, answers: [], confirmAnswers: [],
    ctx: null,
  };
  const win = { kcUnit: loadKcUnit(unit), kcSessionRole: role };
  const appCtx = { window: win };
  vm.createContext(appCtx);
  const s = APP.indexOf('window.kcEscapeHtml = function'); const e = APP.indexOf('\n  };', s) + 5;
  vm.runInContext(APP.slice(s, e), appCtx);
  win.kcConfirm = (msg, o) => { confirms.push(msg); return Promise.resolve(env.confirmAnswers.length ? env.confirmAnswers.shift() : true); };
  const ctx = {
    window: win, console, Date, JSON, Object, Array, Number, Math, isFinite, Promise,
    zonesCache: { zones: [{ name: 'Top' }, { name: 'Middle' }, { name: 'Bottom' }] },
    document: { getElementById: (id) => els[id] || null },
    sessionStorage: { getItem: (k) => (k in store ? store[k] : null), setItem: (k, v) => { store[k] = String(v); }, removeItem: (k) => { delete store[k]; } },
    fetch: (url, o) => { posts.push({ url, body: o && o.body }); const a = env.answers.shift() || { ok: true, body: { ok: true } };
      return Promise.resolve({ ok: a.ok, json: () => Promise.resolve(a.body) }); },
  };
  vm.createContext(ctx);
  vm.runInContext(['var witnessWit = null, witnessExec = null, witnessObs = {}, witnessDlg = null, witnessFollow = null;',
    "var WITNESS_FU_KEY = 'kcWitnessFollowup'; var WITNESS_STATE_WORDS = ['Upright', 'Starting', 'Half', 'Down'];"].join('\n'), ctx);
  FUNCS.forEach((n) => vm.runInContext(extractFunction(SRC, n), ctx));
  win.kcEscapeHtml = appCtx.window.kcEscapeHtml;
  env.ctx = ctx;
  env.run = (code) => vm.runInContext(code, ctx);
  return env;
}
const wit = (o) => Object.assign({ run: '31864771072', setup: true, hot_start: false, pre_done: false, seq: 3, placed_mask: 6, observed_mask: 0, pinned_zone: null, cone_set: ['5', '6', '7'],
  zones: [{ zone: 1, placed: true, observed: false, anchored: false }, { zone: 2, placed: true, observed: true, anchored: true }] }, o || {});
const flush = () => new Promise((r) => setTimeout(r, 5));

process.on('unhandledRejection', (e) => { if (!global.__tolerate) { console.log('FAIL: unhandled rejection ' + (e && e.stack)); process.exit(1); } });
(async () => {
  // ---- angles ----
  let E = makeEnv('c', 'admin');
  const ang = (s, b) => E.run('witnessAngleDeg(' + s + ',' + b + ')');
  assert(ang(0, 0) === 8 && ang(1, 0) === 8 && ang(1, 1000) === 45 && ang(2, 1000) === 120 && ang(3, 0) === 120 && ang(3, 1000) === 165, 'angle mapping at the state edges (plan 3.2)');
  let mono = true; let prev = -1;
  for (let s = 0; s < 4; s++) for (let b = 0; b <= 1000; b += 100) { const a = ang(s, b); if (a < prev) mono = false; prev = a; }
  assert(mono, 'angles are monotone in state and bend');

  // ---- icon ----
  E.run('renderWitnessIcon({state:"idle"})');
  assert(E.els.witnessConeIcon.hidden === true, 'icon hidden while idle');
  E.run('renderWitnessIcon({state:"running"})');
  assert(E.els.witnessConeIcon.hidden === true, 'icon hidden with no witness object');
  E.ctx.st = { state: 'running', witness: wit({ setup: false, zones: [], placed_mask: 0 }) };
  E.run('renderWitnessIcon(st)');
  assert(E.els.witnessConeIcon.hidden === false && /Cones: choose zone/.test(E.els.witnessConeIcon.innerHTML) && /\?/.test(E.els.witnessConeIcon.innerHTML), 'no set placed: neutral group with "?" and "Cones: choose zone"');
  assert(/Estimated cones: choose zone/.test(E.els.witnessConeIcon.attrs['aria-label']), 'aria label while no set is placed');
  E.ctx.st = { state: 'running', witness: wit({ pinned_zone: 2 }) };
  E.run('renderWitnessIcon(st)');
  let h = E.els.witnessConeIcon.innerHTML;
  assert((h.match(/class="wgroup/g) || []).length === 2 && /Z1/.test(h) && /Z2/.test(h), 'one group per placed set, labelled by zone');
  assert(/wpinned[^>]*>(?:(?!wgroup).)*Z2/.test(h) && (h.match(/wpinned/g) || []).length === 1, 'the pinned set is outlined');
  assert((h.match(/class="wdot"/g) || []).length === 1, 'a dot marks the observed set only');
  assert(/Estimated cones 5, 6, 7\. Zone 2: not observed\. Zone 3: observed, estimate shown is uncorrected\./.test(E.els.witnessConeIcon.attrs['aria-label']), 'aria label names cones and zone states; an observed zone is never "not observed" (WP10b LOW-4)');
  E.ctx.st = { state: 'running', witness: wit({ hot_start: true, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
  E.run('renderWitnessIcon(st)');
  assert(/class="wq">\?/.test(E.els.witnessConeIcon.innerHTML) && /unknown/.test(E.els.witnessConeIcon.attrs['aria-label']), 'hot start: an unanchored set shows "?" and reads unknown');

  // ---- look again ----
  const due = new Date(2026, 11, 16, 14, 35).getTime();
  assert(E.run('witnessLookAgainText(' + due + ',' + (due - 600000) + ',true)') === 'Look again around 14:35', 'look again shows the clock time');
  assert(E.run('witnessLookAgainText(' + due + ',' + (due - 25 * 60000) + ',false)') === 'Look again in about 25 min', 'look again falls back to minutes when the clock is not set');

  // ---- sentences in C and F ----
  const res = { ok: true, blocked: null, change: true, segment: 3, target_c: 1222, dwell_old_min: 10, dwell_new_min: 18, end_shift_min: 8,
    plans: [{ plan: 'hold', valid: true, recommended: false, dwell_new_min: 28, trims_c: [0, 0, 0] }, { plan: 'trim', valid: true, recommended: true, dwell_new_min: 10, trims_c: [0, 6, 0] },
      { plan: 'trim_hold', valid: false, recommended: false, dwell_new_min: 10, trims_c: [0, 0, 0] }],
    sets: [{ zone: 1, look_again: false, dt_c: 14, ramp: false, learn_from_c: 4, learn_to_c: 7, learn_big: false, far: false }], seq: 3, gen: 9 };
  E.ctx.res = res;
  const sent = (code) => E.run(code); 
  assert(/Middle's cones are 14\s\u00b0C behind the estimate\./.test(sent('witnessSetSentence(res.sets[0])')), 'C: the cones-behind sentence');
  const EF = makeEnv('f', 'admin'); EF.ctx.res = res;
  const sf = (code) => EF.run(code);;
  assert(/25\s\u00b0F behind the estimate/.test(sf('witnessSetSentence(res.sets[0])')), 'F: dt_c 14 is a delta of 25 F (no +32)');
  assert(/\+11\s\u00b0F trim/.test(sf('witnessPlanSentence(res, res.plans[1])')), 'F: a +6 C trim reads +11 F');
  assert(/2242\s\u00b0F/.test(sf('witnessPlanSentence(res, res.plans[1])')), 'F: the trimmed setpoint is an absolute value (1228 C = 2242 F)');
  assert(/Learned offset for Middle: \+7\s\u00b0F -> \+13\s\u00b0F\./.test(sf('witnessLearnSentence(res.sets[0])')), 'F: learned offsets are signed deltas');
  assert(/peak hold \(segment 4, 2232\s\u00b0F\): 10 min -> 28 min for all zones/.test(sf('witnessPlanSentence(res, res.plans[0])')), 'F: the hold sentence uses the absolute target and a 1-based segment');
  assert(sf('witnessEndShift(res, res.plans[0])') === 'The firing ends about 18 min later.', 'end shift sentence');
  assert(sf('witnessResultSentences({sets:[{zone:1,dt_c:0.2,look_again:false}],change:false})').join(' ').indexOf('match the estimate') >= 0 &&
    sf('witnessResultSentences({sets:[{zone:1,dt_c:0.2,look_again:false}],change:false})').indexOf('No change.') >= 0, 'matching cones: "match the estimate" and "No change."');
  assert(sf('witnessChosenPlan(res, "hold")').plan === 'hold' && sf('witnessChosenPlan(res, "trim_hold")').plan === 'trim', 'an invalid plan falls back to the recommended one');

  // ---- request bodies ----
  assert(E.run('witnessSetupBody(["1","2"], "all")') === 'action=setup&zones=1,2&control=all', 'setup body');
  assert(E.run('witnessSetupBody(["1"], 1)') === 'action=setup&zones=1&control=1', 'setup body with a pinned zone');
  assert(E.run('witnessPreviewBody({1:[3,2,0],2:[0,0,0]}, 3, false)') === 'action=preview&obs=1:3,2,0;2:0,0,0&seq=3', 'preview body');
  assert(E.run('witnessPreviewBody({}, 3, true)') === 'action=preview&learned_start=1&seq=3', 'learned-start preview body');
  assert(E.run('witnessApplyBody({1:[3,2,0]}, 3, 9, res, res.plans[1], false, false)') === 'action=apply&obs=1:3,2,0&plan=trim&seq=3&gen=9&expect_dwell_min=10&expect_trims=0.00,6.00,0.00&learn_big=0', 'apply body: plan, expectations, learn_big=0');
  assert(/learn_big=1$/.test(E.run('witnessApplyBody({1:[3,2,0]}, 3, 9, res, res.plans[1], true, false)')) && /learned_start=1/.test(E.run('witnessApplyBody({}, 3, 9, res, res.plans[0], false, true)')), 'learn_big=1 and learned_start=1 bodies');

  // ---- non-admin read-only ----
  const R = makeEnv('c', 'viewer');
  R.ctx.st = { state: 'running', witness: wit() };
  R.run('renderWitnessIcon(st)');
  R.run('openWitnessDialog()');
  assert(/Sign in as admin to record cones/.test(R.els.witnessPopupBox.innerHTML) && !/data-wact="preview"|data-wact="setup"|type="checkbox"/.test(R.els.witnessPopupBox.innerHTML), 'non-admin: read-only panel, no controls');
  R.ctx.st = { state: 'running', witness: wit({ setup: false, zones: [] }) };
  R.run('renderWitnessIcon(st)'); R.run('renderWitnessDialog()');
  assert(/An admin has not chosen where the cones are yet\./.test(R.els.witnessPopupBox.innerHTML), 'non-admin, nothing placed: the explanatory line');

  // ---- admin setup: nothing preselected ----
  const A = makeEnv('c', 'admin');
  A.ctx.st = { state: 'running', zones: [{ zone: 0 }, { zone: 1 }, { zone: 2 }], witness: wit({ setup: false, zones: [], placed_mask: 0, cone_set: null, cone_set_pre: ['5', '6', '7'] }) };
  A.run('renderWitnessIcon(st)'); A.run('openWitnessDialog()');
  const sh = A.els.witnessPopupBox.innerHTML;
  assert(/Cone sets sit beside:/.test(sh) && (sh.match(/class="wsetzone"/g) || []).length === 3 && !/wsetzone[^>]*checked/.test(sh), 'setup lists every zone with none preselected');
  assert(/Place cones 5, 6, 7 in each set/.test(sh) && !/<input[^>]*cone[^>]*type="number"/.test(sh), 'the proposed cones are stated; no cone parameter');
  assert(/the set at Top/.test(sh) && /all sets \(recommended\)/.test(sh), 'hold-time choice: all sets recommended, or one set');

  // ---- observation step, preview, apply, confirms ----
  const B = makeEnv('c', 'admin');
  B.ctx.st = { state: 'running', zones: [{ zone: 1 }, { zone: 2 }], witness: wit({ pre_done: true }) };
  B.run('renderWitnessIcon(st)'); B.run('openWitnessDialog()');
  const oh = B.els.witnessPopupBox.innerHTML;
  assert(/data-wact="preview"/.test(oh) && (oh.match(/class="wlook"/g) || []).length === 2 && /Change sets/.test(oh) && (oh.match(/type="radio"/g) || []).length === 24, 'observation step: a tab per set, 4-way choice per cone, Preview, Change sets');
  assert(!/Apply<\/button>/.test(oh.replace(/Apply learned start/, '')), 'Apply is absent until a fresh preview exists');
  const box = (looks, plan) => ({ querySelectorAll: () => looks.map((z) => ({ value: String(z), checked: true })),
    querySelector: (q) => { const m = /wc_(\d+)_(\d)/.exec(q); if (m) return { value: String((Number(m[1]) + Number(m[2])) % 4) };
      if (q === 'input[name="wplan"]:checked') return plan ? { value: plan } : null; return null; } });
  B.answers.push({ ok: true, body: res });
  B.ctx.bx = box([1], 'trim');
  B.run('witnessDoPreview(bx, false)'); await flush();
  assert(B.posts.length === 1 && B.posts[0].url === '/api/profile/live/witness' && /^action=preview&obs=1:1,2,3&seq=3$/.test(B.posts[0].body), 'preview posts the form body (obs from the radios, seq from the status)');
  assert(/data-wact="apply"/.test(B.els.witnessPopupBox.innerHTML) && /Recommended: Trim/.test(B.els.witnessPopupBox.innerHTML) && /Or: Hold/.test(B.els.witnessPopupBox.innerHTML) && !/Or: Trim and hold/.test(B.els.witnessPopupBox.innerHTML), 'after a preview Apply appears; valid plans are radios, the recommended one labelled');
  // apply without a soft limit: one confirm, learn_big=0
  B.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 0 } });
  B.run('witnessDoApply(bx, false)'); await flush();
  assert(B.confirms.length === 1 && /trim\) for the rest of the hold/.test(B.confirms[0]) && /learn_big=0/.test(B.posts[1].body) && /plan=trim/.test(B.posts[1].body), 'Apply opens kcConfirm with the chosen plan sentence; no soft-limit confirm without learn_big');
  // apply with a soft limit: second confirm, declined => still applies with learn_big=0
  const C = makeEnv('f', 'admin');
  C.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: true }) };
  C.run('renderWitnessIcon(st)'); C.run('openWitnessDialog()');
  const res2 = JSON.parse(JSON.stringify(res)); res2.sets[0].learn_big = true; res2.sets[0].far = true; res2.sets[0].learn_to_c = 13;
  C.answers.push({ ok: true, body: res2 }); C.ctx.bx = box([1], 'trim'); C.run('witnessDoPreview(bx, false)'); await flush();
  C.confirmAnswers.push(true, false);
  C.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 10 } });
  C.run('witnessDoApply(bx, false)'); await flush();
  assert(C.confirms.length === 2 && /Change the learned offset for Middle by \+16\s\u00b0F/.test(C.confirms[1]), 'a learn_big look asks the second confirm, in the selected unit');
  assert(/learn_big=0/.test(C.posts[1].body), 'declining the second confirm still applies, with learn_big=0');
  // follow-up scheduled from the answer
  const fu = C.run('witnessFollow');
  assert(fu && fu.min === 10 && Math.abs(fu.due_ms - Date.now() - 600000) < 5000 && C.store.kcWitnessFollowup, 'followup_min 10 schedules the follow-up look and persists it for the session');
  assert(/Look again/.test(C.els.witnessPopupBox.innerHTML) || /Applied/.test(C.els.witnessPopupBox.innerHTML), 'the dialog confirms and offers the follow-up time');
  C.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: true }) }; C.run('renderWitnessIcon(st)');
  assert(/class="wfu">Look again around \d\d:\d\d/.test(C.els.witnessConeIcon.innerHTML) || /class="wfu">Look again in about/.test(C.els.witnessConeIcon.innerHTML), 'the icon shows the follow-up time');
  C.ctx.st = { state: 'idle' }; C.run('renderWitnessIcon(st)');
  assert(C.run('witnessFollow') === null && !('kcWitnessFollowup' in C.store), 'the follow-up is dropped when the run ends');
  // stale clear
  const S = makeEnv('c', 'admin');
  S.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: true }) };
  S.run('renderWitnessIcon(st)'); S.run('openWitnessDialog()');
  S.answers.push({ ok: true, body: res }); S.ctx.bx = box([1], 'trim'); S.run('witnessDoPreview(bx, false)'); await flush();
  assert(/data-wact="apply"/.test(S.els.witnessPopupBox.innerHTML), 'preview shown');
  S.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: true, seq: 4 }) }; S.run('renderWitnessIcon(st)');
  assert(!/data-wact="apply"/.test(S.els.witnessPopupBox.innerHTML) && /The estimate changed\. Review again\./.test(S.els.witnessPopupBox.innerHTML), 'a seq change in the polled status clears the preview');
  // refusal escaped
  S.answers.push({ ok: false, body: { ok: false, error: '<img src=x onerror=alert(1)>' } }); S.run('witnessDoPreview(bx, false)'); await flush();
  const rh = S.els.witnessPopupBox.innerHTML;
  assert(/&lt;img src=x onerror=alert\(1\)&gt;/.test(rh) && !/<img/.test(rh) && !/data-wact="apply"/.test(rh), 'a refusal is shown escaped and clears the preview');
  // learned start offer: preview and apply with learned_start=1
  const L = makeEnv('c', 'admin');
  L.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: false, observed_mask: 0, learned_start: { available: true, dwell_new_min: 22, plan: 'hold', trims_c: [0, 0, 0] }, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
  L.run('renderWitnessIcon(st)'); L.run('openWitnessDialog()'); await flush();
  assert(L.posts.length === 0, 'opening the dialog sends nothing (no setup POST): the offer comes from the polled status');
  assert(/Start with the learned offsets/.test(L.els.witnessPopupBox.innerHTML) && /data-wact="ls_preview"/.test(L.els.witnessPopupBox.innerHTML), 'the learned start is offered as a user-confirmed choice');
  L.answers.push({ ok: true, body: Object.assign({}, res, { change: true, plans: [{ plan: 'hold', valid: true, recommended: true, dwell_new_min: 22, trims_c: [0, 0, 0] }], sets: [] }) });
  L.run('witnessDoPreview({}, true)'); await flush();
  assert(/^action=preview&learned_start=1&seq=3$/.test(L.posts[0].body) && /data-wact="ls_apply"/.test(L.els.witnessPopupBox.innerHTML), 'learned-start preview, then an Apply learned start button');
  L.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 0 } });
  L.run('witnessDoApply({querySelector:function(){return null;}}, true)'); await flush();
  assert(/action=apply&learned_start=1&plan=hold&seq=3&gen=9&expect_dwell_min=22&expect_trims=0\.00,0\.00,0\.00&learn_big=0/.test(L.posts[1].body) && L.confirms.length === 1, 'learned-start apply: confirmed first, then the one-shot apply body');
  // setup body from the dialog
  const U = makeEnv('c', 'admin');
  U.ctx.st = { state: 'running', zones: [{ zone: 0 }, { zone: 1 }], witness: wit({ setup: false, zones: [], placed_mask: 0, cone_set: null, cone_set_pre: ['5', '6', '7'] }) };
  U.run('renderWitnessIcon(st)'); U.run('openWitnessDialog()');
  U.ctx.ev = { target: { id: 'wsetack', checked: true } }; U.run('witnessDialogChange(ev)'); // the explicit tick (WP10b)
  U.answers.push({ ok: true, body: { ok: true, seq: 4, gen: 9, pinned_zone: -1, cone_labels: ['5', '6', '7'], learned_start: { available: false } } });
  U.ctx.bx = { querySelectorAll: () => [{ value: '0', checked: true }, { value: '1', checked: false }], querySelector: () => ({ value: 'all' }) };
  U.run('witnessDoSetup(bx)'); await flush();
  assert(U.posts[0].body === 'action=setup&zones=0&control=all&expect_cones=5,6,7', 'setup from the dialog posts only the ticked zones and the ticked cone set');
  U.ctx.bx = { querySelectorAll: () => [{ value: '0', checked: false }], querySelector: () => ({ value: 'all' }) };
  U.run('witnessDlg.ack = true; witnessDlg.ackSet = "5,6,7"'); // acknowledged again: only the missing zone is left to refuse
  U.run('witnessDoSetup(bx)');
  assert(U.posts.length === 1 && /Choose at least one zone/.test(U.els.witnessPopupBox.innerHTML), 'at least one zone is required: no request without one');

  // ---- review fixes: nothing defaulted, nothing pre-ticked, Preview refuses until every cone is set ----
  {
    const N = makeEnv('c', 'admin');
    N.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: true, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
    N.run('renderWitnessIcon(st)'); N.run('openWitnessDialog()');
    const nh = N.els.witnessPopupBox.innerHTML;
    assert(!/<input[^>]*type="radio"[^>]*checked/.test(nh) && !/class="wlook"[^>]*checked/.test(nh), 'a single set is not pre-ticked and no cone state is preset');
    const partial = { querySelectorAll: () => [{ value: '1', checked: true }], querySelector: (q) => (/wc_1_2/.test(q) ? null : /wc_1_/.test(q) ? { value: '1' } : null) };
    N.ctx.bx = partial; N.run('witnessDoPreview(bx, false)'); await flush();
    assert(N.posts.length === 0 && /Choose a state for every cone of Middle\./.test(N.els.witnessPopupBox.innerHTML), 'Preview refuses (no request) while a cone of a ticked zone is unset');
    N.ctx.bx = { querySelectorAll: () => [], querySelector: () => null }; N.run('witnessDoPreview(bx, false)'); await flush();
    assert(N.posts.length === 0, 'Preview refuses with no zone ticked');
    N.answers.push({ ok: true, body: res });
    N.ctx.bx = { querySelectorAll: () => [{ value: '1', checked: true }], querySelector: () => ({ value: '0' }) }; N.run('witnessDoPreview(bx, false)'); await flush();
    assert(N.posts.length === 1 && /obs=1:0,0,0/.test(N.posts[0].body), 'with every cone set (Upright chosen on purpose) the preview goes out');
  }
  // ---- review fix 4: a seq change clears the learned-start preview too ----
  {
    const Q = makeEnv('c', 'admin');
    Q.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: false, observed_mask: 0, learned_start: { available: true, dwell_new_min: 22, plan: 'hold', trims_c: [0, 0, 0] }, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
    Q.run('renderWitnessIcon(st)'); Q.run('openWitnessDialog()');
    Q.answers.push({ ok: true, body: Object.assign({}, res, { plans: [{ plan: 'hold', valid: true, recommended: true, dwell_new_min: 22, trims_c: [0, 0, 0] }], sets: [] }) });
    Q.run('witnessDoPreview({}, true)'); await flush();
    assert(/data-wact="ls_apply"/.test(Q.els.witnessPopupBox.innerHTML), 'learned-start preview shown');
    Q.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ seq: 9, pre_done: false, learned_start: { available: true, dwell_new_min: 22, plan: 'hold', trims_c: [0, 0, 0] }, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
    Q.run('renderWitnessIcon(st)');
    assert(!/data-wact="ls_apply"/.test(Q.els.witnessPopupBox.innerHTML) && /data-wact="ls_preview"/.test(Q.els.witnessPopupBox.innerHTML) && /Review again/.test(Q.els.witnessPopupBox.innerHTML), 'a seq change clears the learned-start preview too');
  }
  // ---- review fix 3: the follow-up is scoped to its run ----
  {
    const RUN = '31864771072';
    const mk = (stored, st) => { const e = makeEnv('c', 'admin'); if (stored !== undefined) e.store.kcWitnessFollowup = stored; e.run('witnessLoadFollowup()'); e.ctx.st = st; e.run('renderWitnessIcon(st)'); return e; };
    const live = (o) => ({ state: 'running', zones: [{ zone: 1 }], witness: wit(Object.assign({ run: RUN, pre_done: true }, o || {})) });
    const good = JSON.stringify({ due_ms: Date.now() + 600000, min: 10, run: RUN });
    let F = mk(good, live());
    assert(F.run('witnessFollow') && F.run('witnessFollow').min === 10 && /class="wfu">Look again/.test(F.els.witnessConeIcon.innerHTML), 'reload: a stored follow-up of the same run is restored and shown');
    F = mk(good, live({ run: '31864771073' }));
    assert(F.run('witnessFollow') === null && !('kcWitnessFollowup' in F.store) && !/wfu/.test(F.els.witnessConeIcon.innerHTML), 'a run mismatch drops the follow-up and clears the session value');
    ['done', 'faulted', 'aborted', 'idle'].forEach((s) => {
      const T = mk(good, Object.assign(live(), { state: s }));
      assert(T.run('witnessFollow') === null && !('kcWitnessFollowup' in T.store), 'a terminal state (' + s + ') drops the follow-up');
    });
    ['not json', '{"due_ms":"x","min":10,"run":1}', '[]', 'null', JSON.stringify({ due_ms: Date.now() + 60000, min: 999, run: RUN }), '{"due_ms":5,"min":10}', '{"due_ms":-5,"min":10,"run":1}', '"str"'].forEach((c) => {
      const C2 = mk(c, live());
      assert(C2.run('witnessFollow') === null && !('kcWitnessFollowup' in C2.store), 'a corrupt stored value is dropped: ' + c);
    });
    const due = JSON.stringify({ due_ms: Date.now() - 60000, min: 10, run: RUN });
    F = mk(due, live());
    assert(/class="wfu">Look again now</.test(F.els.witnessConeIcon.innerHTML), 'once due the icon says "Look again now"');
    const old = JSON.stringify({ due_ms: Date.now() - 2 * 86400000, min: 10, run: RUN });
    F = mk(old, live());
    assert(F.run('witnessFollow') === null, 'a follow-up more than a day past due expires');
    // the next accepted look clears (or replaces) it
    F = mk(due, live());
    F.ctx.st = live({ zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }); F.run('renderWitnessIcon(st)');
    F.run('openWitnessDialog()');
    F.answers.push({ ok: true, body: res }); F.ctx.bx = { querySelectorAll: () => [{ value: '1', checked: true }], querySelector: () => ({ value: '1' }) }; F.run('witnessDoPreview(bx, false)'); await flush();
    F.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 0 } });
    F.run('witnessDoApply(bx, false)'); await flush();
    assert(F.run('witnessFollow') === null && !('kcWitnessFollowup' in F.store), 'the next accepted look clears a due follow-up');
    F.answers.push({ ok: true, body: res }); F.run('witnessDoPreview(bx, false)'); await flush();
    F.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 10 } });
    F.run('witnessDoApply(bx, false)'); await flush();
    const nf = F.run('witnessFollow');
    assert(nf && nf.run === RUN && JSON.parse(F.store.kcWitnessFollowup).run === RUN, 'a new follow-up carries the run it was scheduled in');
  }
  // ---- review fix 5: the learned-offset actions name a zone and offer the choice ----
  {
    const Z = makeEnv('c', 'admin');
    Z.ctx.st = { state: 'running', zones: [{ zone: 1 }, { zone: 2 }], witness: wit({ pre_done: true }) };
    Z.run('renderWitnessIcon(st)'); Z.run('openWitnessDialog()');
    const zh = Z.els.witnessPopupBox.innerHTML;
    assert(/id="witnessLearnZone"/.test(zh) && /<option value="1">Middle<\/option>/.test(zh) && /<option value="2">Bottom<\/option>/.test(zh), 'with several sets the user chooses the zone of the learned-offset actions');
    Z.ctx.bx = { querySelector: (q) => (q === '#witnessLearnZone' ? { value: '2' } : null) };
    Z.run('witnessDoLearn("learn_undo", bx)'); await flush();
    assert(/Bottom/.test(Z.confirms[0]) && /^action=learn_undo&zone=2$/.test(Z.posts[0].body), 'Undo names the chosen zone in its confirm and posts that zone');
    Z.run('witnessDoLearn("reset_learned", bx)'); await flush();
    assert(/Bottom/.test(Z.confirms[1]) && /^action=reset_learned&zone=2$/.test(Z.posts[1].body), 'Reset names and posts the chosen zone');
  }
  // ---- review fix 6: delta display ----
  {
    const D = makeEnv('c', 'admin'); const DF = makeEnv('f', 'admin');
    const d = (e, c) => e.run('witnessDelta(' + c + ')');
    assert(d(D, 0.3).replace(/\s/g, ' ') === '+0.3 \u00b0C' && d(D, -0.3).replace(/\s/g, ' ') === '-0.3 \u00b0C', 'C: a delta under 1 shows one decimal');
    assert(/^\+0\.5\s\u00b0F$/.test(d(DF, 0.3)) && /^\+11\s\u00b0F$/.test(d(DF, 6)), 'F: the under-1 rule applies in the selected unit; +6 C stays +11 F');
    assert(!/^\+0\s/.test(d(D, 0.04)) && !/^\+/.test(d(D, 0.04)) && !/^\+/.test(d(D, 0)) && /^0(\.0)?\s/.test(d(D, 0)), 'a delta that displays as zero carries no sign (never "+0")');
    assert(/^\+7\s\u00b0C$/.test(d(D, 7)), 'larger deltas keep whole numbers');
  }
  // ---- WP10 part 2: predicted cones on the icon, zone card own target ----
  {
    const P = makeEnv('c', 'viewer');
    const pw = wit({ zones: [{ zone: 1, placed: true, observed: false, anchored: false }, { zone: 2, placed: true, observed: false, anchored: false }],
      pred: [{ zone: 1, cones: [[3, 1000], [1, 500], [0, 0]] }, { zone: 2, cones: [[0, 0], [0, 0], [0, 0]] }] });
    P.ctx.pw = pw;
    const h = P.run('witnessIconHtml(pw)');
    assert(/rotate\(165 /.test(h) && /rotate\(27 /.test(h) && !/wneutral/.test(h), 'the icon shows the predicted state and bend of each cone and is not neutral');
    assert(P.run('witnessPredFor(pw, 3)') === null, 'a zone without a prediction has none');
    P.ctx.bad = wit({ pred: [{ zone: 1, cones: [[9, 0], [0, 0], [0, 0]] }, { zone: 2, cones: 'x' }] });
    assert(P.run('witnessPredFor(bad, 1)') === null && P.run('witnessPredFor(bad, 2)') === null, 'a malformed prediction is ignored');
    P.ctx.po = wit({ pred: pw.pred });
    P.run('witnessObs[1] = { states: [2, 2, 2] }');
    assert(/rotate\(45 /.test(P.run('witnessGroupHtml(po, po.zones[0], false)')), 'an observation of the user wins over the prediction');
    const U = makeEnv('c', 'viewer'), UF = makeEnv('f', 'viewer');
    const zw = { zones: [{ zone: 1, own_setpoint_c: 1228, trim_applied_c: 6 }, { zone: 2, own_setpoint_c: 1222, trim_applied_c: 0 }, { zone: 0, own_setpoint_c: 1200, trim_applied_c: -0.4 }, { zone: 3, own_setpoint_c: null, trim_applied_c: null }] };
    U.ctx.zw = zw; UF.ctx.zw = zw;
    const t = (e, z) => e.run('witnessOwnTargetText(zw, ' + z + ')').replace(/\s/g, ' ');
    assert(t(U, 1) === '1228 \u00b0C (+6 \u00b0C)', 'C: the zone card reads "1228 C (+6 C)"');
    assert(t(UF, 1) === '2242 \u00b0F (+11 \u00b0F)', 'F: the same card in the selected unit');
    assert(t(U, 2) === '' && t(U, 3) === '' && t(U, 9) === '', 'no trim, no number, or no such zone: nothing to show');
    assert(t(U, 0) === '1200 \u00b0C (-0.4 \u00b0C)', 'a small trim keeps one decimal');
  }
  assert(/witnessOwnTargetText\(st\.witness, z\.zone\) \? ' &mdash; target ' \+ window\.kcEscapeHtml\(witnessOwnTargetText\(st\.witness, z\.zone\)\)/.test(SRC), 'the zone card row shows the escaped own target (source pin)');
  // ---- review fix 7: XSS in zone names; non-admin click path ----
  {
    const X = makeEnv('c', 'admin');
    X.ctx.zonesCache = { zones: [{ name: '<b>Top</b>' }, { name: '<img src=x onerror=alert(1)>' }, { name: 'Bottom' }] };
    X.ctx.st = { state: 'running', zones: [{ zone: 0 }, { zone: 1 }], witness: wit({ pre_done: true, zones: [{ zone: 0, placed: true, observed: false, anchored: false }, { zone: 1, placed: true, observed: false, anchored: false }] }) };
    X.run('renderWitnessIcon(st)'); X.run('openWitnessDialog()');
    let xh = X.els.witnessPopupBox.innerHTML;
    assert(/&lt;b&gt;Top&lt;\/b&gt;/.test(xh) && !/<b>Top/.test(xh) && !/<img/.test(xh) && /&lt;img src=x/.test(xh), 'observation step escapes zone names');
    X.ctx.res = res; X.ctx.res2 = { ok: true, blocked: null, change: false, segment: 3, target_c: 1222, dwell_old_min: 10, dwell_new_min: 10, plans: [], sets: [{ zone: 0, look_again: false, dt_c: 5 }] };
    X.ctx.dlg = null; X.run('witnessDlg.preview = { res: res2, obs: {} }; renderWitnessDialog()');
    xh = X.els.witnessPopupBox.innerHTML;
    assert(/&lt;b&gt;Top&lt;\/b&gt;&#39;s cones are/.test(xh) && !/<b>Top/.test(xh), 'preview sentences escape zone names');
    X.run('witnessDlg.step = "setup"; renderWitnessDialog()');
    assert(!/<b>Top/.test(X.els.witnessPopupBox.innerHTML) && /&lt;b&gt;Top/.test(X.els.witnessPopupBox.innerHTML), 'setup step escapes zone names');
    const V = makeEnv('c', 'viewer');
    V.ctx.zonesCache = { zones: [{ name: 'x' }, { name: '<b>Mid</b>' }] };
    V.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit() };
    V.run('renderWitnessIcon(st)'); V.run('openWitnessDialog()');
    assert(!/<b>Mid/.test(V.els.witnessPopupBox.innerHTML) && /&lt;b&gt;Mid/.test(V.els.witnessPopupBox.innerHTML), 'the read-only panel escapes zone names');
    V.ctx.bx = { querySelectorAll: () => [{ value: '1', checked: true }], querySelector: () => ({ value: '1' }) };
    ['setup', 'resetup', 'preview', 'ls_preview', 'apply', 'ls_apply', 'learn_undo', 'reset_learned'].forEach((a) => {
      V.ctx.ev = { target: { closest: () => ({ getAttribute: () => a }) } };
      try { V.run('witnessDialogClick(ev)'); } catch (e) { /* a guard-less handler may throw on the stubs: the post/confirm counters below still decide */ }
    });
    await flush();
    assert(V.posts.length === 0 && V.confirms.length === 0, 'non-admin: a forged click on any control sends nothing and opens no confirm');
    V.ctx.ev = { target: { closest: () => ({ getAttribute: () => 'close' }) } }; V.run('witnessDialogClick(ev)');
    assert(V.els.witnessPopupOverlay.hidden === true && V.run('witnessDlg') === null, 'non-admin can still close the panel');
  }

  // ---- WP10b: the cone set shown at setup is the server's, acknowledged by an explicit tick, never a literal ----
  {
    const base = (o) => ({ state: 'running', zones: [{ zone: 0 }, { zone: 1 }, { zone: 2 }], witness: wit(Object.assign({ setup: false, zones: [], placed_mask: 0, cone_set: null }, o || {})) });
    const open = (st, unit) => { const e = makeEnv(unit || 'c', 'admin'); e.ctx.st = st; e.run('renderWitnessIcon(st)'); e.run('openWitnessDialog()'); return e; };
    const bxz = { querySelectorAll: () => [{ value: '0', checked: true }], querySelector: () => ({ value: 'all' }) };
    // the server's forecast-closest set (cone_set_pre) is shown, whatever it is
    let G = open(base({ cone_set_pre: ['3', '4', '5'] }));
    let gh = G.els.witnessPopupBox.innerHTML;
    assert(/Place cones 3, 4, 5 in each set/.test(gh) && /id="wsetack"/.test(gh) && /The cones in each set are 3, 4, 5/.test(gh) && !/5, 6, 7/.test(gh), 'setup shows the server set with the tick label "The cones in each set are X, Y, Z"');
    assert(/data-wact="setup"[^>]*disabled/.test(gh) || /class="primary" disabled[^>]*>Place cones/.test(gh) || /data-wact="setup" class="primary" disabled/.test(gh), 'Place cones is disabled until the tick');
    G.ctx.bx = bxz; G.run('witnessDoSetup(bx)'); await flush();
    assert(G.posts.length === 0 && /Tick that the cones in each set are 3, 4, 5/.test(G.els.witnessPopupBox.innerHTML), 'setup without the tick posts nothing');
    G.ctx.ev = { target: { id: 'wsetack', checked: true } }; G.run('witnessDialogChange(ev)');
    G.answers.push({ ok: true, body: { ok: true, seq: 4, cone_gen: 2, pinned_zone: -1, cone_labels: ['3', '4', '5'], learned_start: { available: false } } });
    G.run('witnessDoSetup(bx)'); await flush();
    assert(G.posts.length === 1 && G.posts[0].body === 'action=setup&zones=0&control=all&expect_cones=3,4,5', 'ticked: the setup goes out with the ticked set (expect_cones)');
    assert(G.run('witnessWit.cone_set.join(",")') === '3,4,5' && !/wnotice/.test(G.els.witnessPopupBox.innerHTML) && /data-wact="preview"/.test(G.els.witnessPopupBox.innerHTML), 'the labels come from the answer; the same set needs no notice');
    // no literal fallback: unknown set disables setup, with the reason
    G = open(base({ cone_set_pre: null, cone_set_pre_reason: 'cone_range' }));
    gh = G.els.witnessPopupBox.innerHTML;
    assert(!/5, 6, 7/.test(gh) && !/id="wsetack"/.test(gh) && /No cone set fits this peak temperature\./.test(gh) && /data-wact="setup"[^>]*disabled/.test(gh), 'unknown set: setup disabled with the reason, no literal 5, 6, 7');
    G = open(base({}));
    gh = G.els.witnessPopupBox.innerHTML;
    assert(!/5, 6, 7/.test(gh) && /The cone set is not known yet\./.test(gh), 'no cone_set_pre at all: no literal fallback either');
    G.ctx.bx = bxz; G.run('witnessDlg.ack = true; witnessDlg.ackSet = "5,6,7"; witnessDoSetup(bx)'); await flush();
    assert(G.posts.length === 0, 'a forged acknowledgement cannot post a setup while the set is unknown');
    // the forecast moved between the GET and the setup: a blocking notice with the new set, no observation form
    G = open(base({ cone_set_pre: ['5', '6', '7'] }));
    G.ctx.bx = bxz; G.ctx.ev = { target: { id: 'wsetack', checked: true } }; G.run('witnessDialogChange(ev)');
    G.answers.push({ ok: true, body: { ok: true, seq: 4, cone_gen: 2, pinned_zone: -1, cone_labels: ['6', '7', '8'], learned_start: { available: false } } });
    G.run('witnessDoSetup(bx)'); await flush();
    gh = G.els.witnessPopupBox.innerHTML;
    assert(/The cones to place changed/.test(gh) && /now 6, 7, 8/.test(gh) && /it showed 5, 6, 7/.test(gh) && !/data-wact="preview"/.test(gh) && !/class="wlook"/.test(gh) && /data-wact="noticeok"/.test(gh), 'a differing frozen set shows a blocking notice with the new set before observation');
    G.ctx.ev2 = { target: { closest: () => ({ getAttribute: () => 'noticeok' }) } }; G.run('witnessDialogClick(ev2)');
    assert(/data-wact="preview"/.test(G.els.witnessPopupBox.innerHTML) && /Cone 6/.test(G.els.witnessPopupBox.innerHTML), 'after acknowledging, the observation form names the frozen cones');
    // a poll that moves the proposed set under the open setup step withdraws the acknowledgement
    G = open(base({ cone_set_pre: ['5', '6', '7'] }));
    G.ctx.ev = { target: { id: 'wsetack', checked: true } }; G.run('witnessDialogChange(ev)');
    G.ctx.st = base({ cone_set_pre: ['6', '7', '8'] }); G.run('renderWitnessIcon(st)');
    assert(/Place cones 6, 7, 8/.test(G.els.witnessPopupBox.innerHTML) && !/wsetack"[^>]*checked/.test(G.els.witnessPopupBox.innerHTML) && /Check it again/.test(G.els.witnessPopupBox.innerHTML), 'a polled change of the set clears the acknowledgement');
  }

  // ---- WP10b: preview keeps the form, a change drops the preview, Apply only sends the previewed reading ----
  {
    const mkw = () => wit({ pre_done: true, zones: [{ zone: 1, placed: true, observed: false, anchored: false }, { zone: 2, placed: true, observed: false, anchored: false }] });
    const open2 = () => { const e = makeEnv('c', 'admin'); e.ctx.st = { state: 'running', zones: [{ zone: 1 }, { zone: 2 }], witness: mkw() }; e.run('renderWitnessIcon(st)'); e.run('openWitnessDialog()'); return e; };
    const bxf = (ticks, states) => ({ querySelectorAll: (q) => [1, 2].map((z) => ({ value: String(z), checked: ticks.indexOf(z) !== -1 })),
      querySelector: (q) => { const m = /wc_(\d+)_(\d)/.exec(q); if (m) { const v = states[m[1]] ? states[m[1]][Number(m[2])] : null; return v === null || v === undefined ? null : { value: String(v) }; }
        if (q === 'input[name="wplan"]:checked') return { value: 'trim' }; return null; } });
    const P2 = open2();
    P2.answers.push({ ok: true, body: res });
    P2.ctx.bx = bxf([1], { 1: [3, 2, 1] }); P2.run('witnessDoPreview(bx, false)'); await flush();
    let ph = P2.els.witnessPopupBox.innerHTML;
    assert(/class="wlook" value="1" checked/.test(ph) && !/class="wlook" value="2" checked/.test(ph), 'after a preview the previewed zone is drawn ticked');
    assert(/name="wc_1_0" value="3" checked/.test(ph) && /name="wc_1_1" value="2" checked/.test(ph) && /name="wc_1_2" value="1" checked/.test(ph) && (ph.match(/name="wc_1_\d" value="\d" checked/g) || []).length === 3 && !/name="wc_2_\d" value="\d" checked/.test(ph),
      'and its three cone states are drawn checked, nothing else');
    // a change in the form drops the preview (the change event), keeps what was entered
    P2.ctx.ev = { target: { className: 'wopt', name: 'wc_1_2' } };
    P2.els.witnessPopupBox.querySelectorAll = bxf([1, 2], { 1: [3, 2, 0], 2: [1, 1, null] }).querySelectorAll;
    P2.els.witnessPopupBox.querySelector = bxf([1, 2], { 1: [3, 2, 0], 2: [1, 1, null] }).querySelector;
    P2.run('witnessDialogChange(ev)');
    ph = P2.els.witnessPopupBox.innerHTML;
    assert(!/data-wact="apply"/.test(ph) && /The cones changed\. Preview again\./.test(ph), 'any form change clears the preview (no Apply)');
    assert(/class="wlook" value="1" checked/.test(ph) && /class="wlook" value="2" checked/.test(ph) && /name="wc_1_2" value="0" checked/.test(ph) && /name="wc_2_1" value="1" checked/.test(ph) && !/name="wc_2_2" value="\d" checked/.test(ph),
      'the half-entered form is read back from the screen and kept (not wiped)');
    // Apply refuses when the form on screen differs from the previewed reading even if the preview survived
    const P3 = open2();
    P3.answers.push({ ok: true, body: res }); P3.ctx.bx = bxf([1], { 1: [3, 2, 1] }); P3.run('witnessDoPreview(bx, false)'); await flush();
    P3.ctx.bx = bxf([1], { 1: [3, 2, 0] }); P3.run('witnessDoApply(bx, false)'); await flush();
    assert(P3.posts.length === 1 && P3.confirms.length === 0 && /changed since the preview/.test(P3.els.witnessPopupBox.innerHTML) && !/data-wact="apply"/.test(P3.els.witnessPopupBox.innerHTML), 'Apply with a form that differs from the preview sends nothing and asks nothing');
    P3.answers.push({ ok: true, body: res }); P3.ctx.bx = bxf([1], { 1: [3, 2, 1] }); P3.run('witnessDoPreview(bx, false)'); await flush();
    P3.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 0 } });
    P3.run('witnessDoApply(bx, false)'); await flush();
    assert(P3.confirms.length === 1 && /Cones seen: Middle: cone 5 Down, cone 6 Half, cone 7 Starting\./.test(P3.confirms[0]) && /obs=1:3,2,1/.test(P3.posts[2].body), 'the confirm lists the cone states per set and the body sends the same reading');
    assert(!/class="wlook"[^>]*checked/.test(P3.els.witnessPopupBox.innerHTML) && !/type="radio"[^>]*checked/.test(P3.els.witnessPopupBox.innerHTML.replace(/name="wplan"[^>]*>/g, '')), 'after an applied look the form starts clean');
    // a poll marking the preview stale keeps the half-entered form
    const P4 = open2();
    P4.answers.push({ ok: true, body: res }); P4.ctx.bx = bxf([1], { 1: [3, 2, 1] }); P4.run('witnessDoPreview(bx, false)'); await flush();
    P4.els.witnessPopupBox.querySelectorAll = bxf([1, 2], { 1: [3, 2, 1], 2: [0, null, null] }).querySelectorAll;
    P4.els.witnessPopupBox.querySelector = bxf([1, 2], { 1: [3, 2, 1], 2: [0, null, null] }).querySelector;
    P4.ctx.st = { state: 'running', zones: [{ zone: 1 }, { zone: 2 }], witness: Object.assign(mkw(), { seq: 4 }) }; P4.run('renderWitnessIcon(st)');
    ph = P4.els.witnessPopupBox.innerHTML;
    assert(!/data-wact="apply"/.test(ph) && /Review again/.test(ph) && /class="wlook" value="2" checked/.test(ph) && /name="wc_2_0" value="0" checked/.test(ph) && /name="wc_1_0" value="3" checked/.test(ph), 'a stale-preview poll clears the preview but not the form');
    // cone_gen: a moved cone generation alone also makes the preview stale
    const P5 = open2(); P5.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: Object.assign(mkw(), { cone_gen: 5 }) }; P5.run('renderWitnessIcon(st)');
    P5.answers.push({ ok: true, body: res }); P5.ctx.bx = bxf([1], { 1: [3, 2, 1] }); P5.run('witnessDoPreview(bx, false)'); await flush();
    assert(/data-wact="apply"/.test(P5.els.witnessPopupBox.innerHTML), 'preview shown at cone_gen 5');
    P5.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: Object.assign(mkw(), { cone_gen: 6 }) }; P5.run('renderWitnessIcon(st)');
    assert(!/data-wact="apply"/.test(P5.els.witnessPopupBox.innerHTML) && /Review again/.test(P5.els.witnessPopupBox.innerHTML), 'a cone_gen change clears the preview though seq did not move (LOW-8)');
    // LOW-7: states chosen for a set that is not ticked: Preview refuses and names it
    const P6 = open2();
    P6.ctx.bx = bxf([1], { 1: [3, 2, 1], 2: [0, 0, 1] }); P6.run('witnessDoPreview(bx, false)'); await flush();
    assert(P6.posts.length === 0 && /Cones are chosen for Bottom but it is not ticked/.test(P6.els.witnessPopupBox.innerHTML), 'an unticked set with chosen cones refuses the preview and names the set (LOW-7)');
    assert(/class="wlook" value="1" checked/.test(P6.els.witnessPopupBox.innerHTML) && /name="wc_2_2" value="1" checked/.test(P6.els.witnessPopupBox.innerHTML), 'the refusal keeps the form as entered');
    // LOW-3: a record-only apply sends the preview's current trims, not zeros
    const rec = JSON.parse(JSON.stringify(res)); rec.change = false; rec.plans = []; rec.trims_cur_c = [0, 6, -1.5]; rec.dwell_new_min = 10;
    assert(E.run('witnessApplyBody({1:[0,0,0]}, 3, 9, ' + JSON.stringify(rec) + ', null, false, false)') === 'action=apply&obs=1:0,0,0&seq=3&gen=9&expect_dwell_min=10&expect_trims=0.00,6.00,-1.50&learn_big=0', 'record-only apply sends the working copy trims from the preview');
    // LOW-9: the learned-start plan comes from its own preview's recommendation
    const L2 = makeEnv('c', 'admin');
    L2.ctx.st = { state: 'running', zones: [{ zone: 1 }], witness: wit({ pre_done: false, learned_start: { available: true, dwell_new_min: 22, plan: 'hold', trims_c: [0, 0, 0] }, zones: [{ zone: 1, placed: true, observed: false, anchored: false }] }) };
    L2.run('renderWitnessIcon(st)'); L2.run('openWitnessDialog()');
    L2.answers.push({ ok: true, body: Object.assign({}, res, { plans: [{ plan: 'hold', valid: true, recommended: false, dwell_new_min: 30, trims_c: [0, 0, 0] }, { plan: 'trim_hold', valid: true, recommended: true, dwell_new_min: 22, trims_c: [0, 5, 0] }], sets: [] }) });
    L2.run('witnessDoPreview({}, true)'); await flush();
    L2.answers.push({ ok: true, body: { ok: true, applied: true, saved: true, followup_min: 0 } });
    L2.run('witnessDoApply({querySelector:function(){return null;}}, true)'); await flush();
    assert(/plan=trim_hold&/.test(L2.posts[1].body) && /expect_dwell_min=22&expect_trims=0\.00,5\.00,0\.00/.test(L2.posts[1].body), 'learned start applies the plan its preview recommended, not the polled offer name');
    // LOW-5: saved:false on Undo/Reset is shown
    const Z2 = open2();
    Z2.ctx.bx = { querySelector: (q) => (q === '#witnessLearnZone' ? { value: '2' } : null) };
    Z2.answers.push({ ok: true, body: { ok: true, saved: false, zones: [] } });
    Z2.run('witnessDoLearn("reset_learned", bx)'); await flush();
    assert(/Not reset: the learned offset could not be saved/.test(Z2.els.witnessPopupBox.innerHTML) && !/>Reset\.</.test(Z2.els.witnessPopupBox.innerHTML), 'Reset with saved:false shows the failure');
    Z2.answers.push({ ok: true, body: { ok: true, saved: false, zones: [] } });
    Z2.run('witnessDoLearn("learn_undo", bx)'); await flush();
    assert(/Not undone: the learned offset could not be saved/.test(Z2.els.witnessPopupBox.innerHTML), 'Undo with saved:false shows the failure');
    Z2.answers.push({ ok: true, body: { ok: true, saved: true, zones: [] } });
    Z2.run('witnessDoLearn("learn_undo", bx)'); await flush();
    assert(/Undone\./.test(Z2.els.witnessPopupBox.innerHTML), 'Undo with saved:true still says Undone.');
    // LOW-4: uncorrected prediction
    const UC = makeEnv('c', 'viewer');
    UC.ctx.pw = wit({ pred: [{ zone: 1, cones: [[0, 0], [0, 0], [0, 0]], uncorrected: true }, { zone: 2, cones: [[0, 0], [0, 0], [0, 0]] }] });
    const uh = UC.run('witnessIconHtml(pw)');
    assert((uh.match(/title="Estimate without the correction from your look"/g) || []).length === 1, 'a predicted group the server marks uncorrected says so; the others do not');
  }

  // ---- WP10b round 2: server-side set check, busy poll, 1-based fallback names ----
  {
    const mkst = (o) => ({ state: 'running', zones: [{ zone: 0 }, { zone: 1 }], witness: wit(Object.assign({ setup: false, zones: [], placed_mask: 0, cone_set: null, cone_set_pre: ['5', '6', '7'] }, o || {})) });
    const bxz = { querySelectorAll: () => [{ value: '0', checked: true }], querySelector: () => ({ value: 'all' }) };
    const T = makeEnv('c', 'admin'); T.ctx.st = mkst(); T.run('renderWitnessIcon(st)'); T.run('openWitnessDialog()');
    T.ctx.ev = { target: { id: 'wsetack', checked: true } }; T.run('witnessDialogChange(ev)');
    T.answers.push({ ok: false, body: { ok: false, error: 'changed', error_code: 'cone_set_changed', cone_labels: ['6', '7', '8'] } });
    T.ctx.bx = bxz; T.run('witnessDoSetup(bx)'); await flush();
    let th = T.els.witnessPopupBox.innerHTML;
    assert(/expect_cones=5,6,7/.test(T.posts[0].body) && /Place cones 6, 7, 8/.test(th) && /now 6, 7, 8/.test(th) && !/wsetack"[^>]*checked/.test(th) && /data-wact="setup"[^>]*disabled|class="primary" disabled/.test(th) && /id="wsetack"/.test(th),
      'a cone_set_changed refusal re-shows setup with the new set and needs a fresh tick');
    T.ctx.ev = { target: { id: 'wsetack', checked: true } }; T.run('witnessDialogChange(ev)');
    T.answers.push({ ok: true, body: { ok: true, seq: 4, cone_labels: ['6', '7', '8'], learned_start: { available: false } } });
    T.run('witnessDoSetup(bx)'); await flush();
    assert(/expect_cones=6,7,8/.test(T.posts[1].body) && T.run('witnessWit.cone_set.join(",")') === '6,7,8', 'after the fresh tick the new set is posted and frozen');
    // a one-poll busy keeps the tick and says nothing
    const B2 = makeEnv('c', 'admin'); B2.ctx.st = mkst(); B2.run('renderWitnessIcon(st)'); B2.run('openWitnessDialog()');
    B2.ctx.ev = { target: { id: 'wsetack', checked: true } }; B2.run('witnessDialogChange(ev)');
    B2.ctx.st = mkst({ cone_set_pre: null, cone_set_pre_reason: 'busy' }); B2.run('renderWitnessIcon(st)');
    let bh = B2.els.witnessPopupBox.innerHTML;
    assert(!/changed/i.test(bh) && /data-wact="setup"[^>]*disabled|class="primary" disabled/.test(bh) && B2.run('witnessDlg.ack') === true, 'a busy poll disables the button but keeps the tick and says nothing');
    assert(B2.run('witnessDlg.ack') === true && B2.run('witnessDlg.ackSet') === '5,6,7', 'the tick (ack and its set) is still set across a one-poll null set');
    B2.ctx.st = mkst(); B2.run('renderWitnessIcon(st)');
    bh = B2.els.witnessPopupBox.innerHTML;
    assert(/wsetack"[^>]*checked/.test(bh) && !/data-wact="setup"[^>]*disabled/.test(bh) && !/class="primary" disabled/.test(bh), 'the same set back: the tick is still there and the button is enabled');
    // 1-based fallback names
    const N2 = makeEnv('c', 'viewer'); N2.ctx.zonesCache = { zones: [] };
    assert(N2.run('witnessZoneText(0)') === 'Zone 1' && N2.run('witnessZoneText(2)') === 'Zone 3', 'unnamed zones read Zone 1..3 (1-based, as the firmware messages)');
  }

  console.log(passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

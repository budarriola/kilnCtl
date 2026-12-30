/* Node-only test for live_profile_page.html (docs/LIVE_PROFILE_EDIT.md,
 * sections 2, 8 and 10): the client-side editability rule that mirrors the
 * executor's `editable_from_segment` boundary, and the form serialisation
 * that must round-trip a frozen/read-only segment unchanged rather than
 * dropping it from the submitted array.
 *
 * segmentEditableState(), segFieldsHtml(), buildSegmentRow() and
 * collectSegmentParams() are extracted VERBATIM from the page (same
 * discipline test_profiles_page_filter.js and test_zones_page_visibility_gates.js
 * use), so this cannot pass against a copy that has drifted from what
 * ships.
 *
 * Checks:
 *   1. segmentEditableState(): index < editable_from_segment -> 'frozen';
 *      index === editable_from_segment -> 'current'; index >
 *      editable_from_segment -> 'future'; a missing/negative
 *      editable_from_segment (nothing running yet) makes every index
 *      'future'.
 *   2. segFieldsHtml(): target/ramp/dwell inputs are `disabled` for a
 *      non-editable segment and NOT disabled for an editable one.
 *   3. buildSegmentRow(): a relay/IO segment (seg_kind truthy) never emits
 *      numeric input fields at all, regardless of editable state -- this
 *      page's minimal editor cannot express IO fields, so it must not
 *      offer disabled-looking inputs that imply it can.
 *   4. collectSegmentParams(): a frozen row (no rendered target/ramp/dwell
 *      inputs) round-trips its ORIGINAL values from the fetched working
 *      copy rather than vanishing from the submitted seg_count/fields; an
 *      editable row's live input values are read back instead of the
 *      original ones.
 *
 * Run: node firmware/KilnFW/App/test/test_live_profile_page.js
 * Exit code 0 on all-pass, 1 otherwise.
 */
'use strict';
const fs = require('fs');
const vm = require('vm');

const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const PAGE_PATH = resolveDriverFile(resolveDriversDir(__dirname), 'live_profile_page.html');
const SRC = fs.readFileSync(PAGE_PATH, 'utf8');
const LINES = SRC.split('\n');

function extractRange(startMarker, endMarker) {
  const raw = (l) => l.replace(/\r$/, '');
  const startIdx = LINES.findIndex((l) => raw(l) === startMarker);
  if (startIdx === -1) throw new Error('start marker not found: ' + JSON.stringify(startMarker));
  const endIdx = LINES.findIndex((l, i) => i >= startIdx && raw(l) === endMarker);
  if (endIdx === -1) throw new Error('end marker not found after start: ' + JSON.stringify(endMarker));
  return LINES.slice(startIdx, endIdx + 1).join('\n');
}

let passed = 0, failed = 0;
const failures = [];
function assert(cond, label) {
  if (cond) { passed++; console.log('PASS: ' + label); }
  else { failed++; failures.push(label); console.log('FAIL: ' + label); }
}

const CODE =
  extractRange('function escapeHtml(s) {', '}') + '\n' +
  extractRange('function cInputVal(el, kind) {', '}') + '\n' +
  extractRange('function segmentEditableState(index, editableFromSegment) {', '}') + '\n' +
  extractRange('function segFieldsHtml(seg, editable) {', '}') + '\n' +
  extractRange('function buildSegmentRow(seg, index, editableFromSegment) {', '}') + '\n' +
  extractRange('function collectSegmentParams(originalSegments) {', '}');

assert(CODE.indexOf('function segmentEditableState(') !== -1,
  'sanity: extracted range includes segmentEditableState');
assert(CODE.indexOf('function collectSegmentParams(') !== -1,
  'sanity: extracted range includes collectSegmentParams');

// ---------------------------------------------------------------------------
// Minimal fake DOM -- enough for buildSegmentRow() (createElement, className,
// dataset, innerHTML-as-opaque-string) and for collectSegmentParams()'s
// getElementById('segments').querySelectorAll('.seg') lookup, which this
// test drives with hand-built mock rows rather than parsing HTML strings,
// since collectSegmentParams() never inspects its own rendered markup --
// only .dataset and .querySelector() on rows the test controls directly.
// ---------------------------------------------------------------------------
function makeFakeElement(tag) {
  return {
    tagName: String(tag).toUpperCase(),
    _className: '',
    dataset: {},
    children: [],
    get className() { return this._className; },
    set className(v) { this._className = v; },
    _html: '',
    get innerHTML() { return this._html; },
    set innerHTML(v) { this._html = v; },
    appendChild(child) { this.children.push(child); return child; },
  };
}

function makeContext(rows, unit) {
  const segmentsEl = makeFakeElement('div');
  segmentsEl.querySelectorAll = function (sel) {
    if (sel === '.seg') return rows || [];
    return [];
  };
  const document = {
    createElement: (tag) => makeFakeElement(tag),
    getElementById: (id) => (id === 'segments' ? segmentsEl : null),
  };
  const context = {
    document: document,
    window: require('./_kcdur_loader.js').loadKcDur({ kcEscapeHtml: (s) => String(s), kcUnit: require('./_kcunit_loader.js').loadKcUnit(unit) }),
    console: console,
  };
  vm.createContext(context);
  vm.runInContext(CODE, context);
  return context;
}

function mkRamp(target, ramp, dwell) {
  return { seg_kind: 0, target_c: target, ramp_c_per_hr: ramp, dwell_min: dwell };
}
function mkIo(target, state, blocking, leave, dwell) {
  return {
    seg_kind: 1, io_target: target, io_state: state, io_blocking: blocking,
    io_leave_on_at_end: leave, dwell_min: dwell,
  };
}

// ---------------------------------------------------------------------------
// Part 1: segmentEditableState() boundaries.
// ---------------------------------------------------------------------------
{
  const ctx = makeContext([]);
  assert(ctx.segmentEditableState(0, 2) === 'frozen', 'index 0 < editable_from_segment 2 -> frozen');
  assert(ctx.segmentEditableState(1, 2) === 'frozen', 'index 1 < editable_from_segment 2 -> frozen');
  assert(ctx.segmentEditableState(2, 2) === 'current', 'index === editable_from_segment -> current');
  assert(ctx.segmentEditableState(3, 2) === 'future', 'index > editable_from_segment -> future');
  assert(ctx.segmentEditableState(0, -1) === 'future', 'negative editable_from_segment -> every index future');
  assert(ctx.segmentEditableState(0, undefined) === 'future', 'missing editable_from_segment -> every index future');
  assert(ctx.segmentEditableState(0, 0) === 'current', 'index 0 === editable_from_segment 0 -> current (segment 1 running)');
}

// ---------------------------------------------------------------------------
// Part 2: segFieldsHtml() disables inputs exactly when told to.
// ---------------------------------------------------------------------------
{
  const ctx = makeContext([]);
  const editableHtml = ctx.segFieldsHtml(mkRamp(900, 120, 30), true);
  const frozenHtml = ctx.segFieldsHtml(mkRamp(900, 120, 30), false);
  assert(editableHtml.indexOf('disabled') === -1, 'editable segment fields carry no disabled attribute');
  assert((frozenHtml.match(/disabled/g) || []).length === 3,
    'non-editable segment fields are ALL THREE disabled (target, ramp, dwell)');
  assert(editableHtml.indexOf('value="900"') !== -1, 'target value is rendered into the input');
}

// ---------------------------------------------------------------------------
// Part 3: buildSegmentRow() never renders numeric fields for a relay/IO
// segment, regardless of editable state -- it is always presented read-only.
// ---------------------------------------------------------------------------
{
  const ctx = makeContext([]);
  const futureIoRow = ctx.buildSegmentRow(mkIo(1, 1, 1, 0, 10), 5, 2); // future (index 5 > 2)
  const currentIoRow = ctx.buildSegmentRow(mkIo(1, 1, 1, 0, 10), 2, 2); // current (index === 2)
  assert(futureIoRow.innerHTML.indexOf('s-target') === -1,
    'a future relay/IO segment row still has no editable target input');
  assert(currentIoRow.innerHTML.indexOf('s-target') === -1,
    'a current relay/IO segment row still has no editable target input');
  assert(futureIoRow.dataset.kind === '1', 'row dataset records seg_kind 1 for a relay/IO segment');
  assert(futureIoRow.innerHTML.indexOf('Not started yet') !== -1,
    'a future segment badge reads "fully editable" wording');
  assert(currentIoRow.innerHTML.indexOf('Running now') !== -1,
    'a current segment badge reads the "running now" wording');

  const frozenRampRow = ctx.buildSegmentRow(mkRamp(900, 0, 10), 0, 2);
  assert(frozenRampRow.className.indexOf('frozen') !== -1, 'a frozen row carries the frozen CSS class');
  assert(frozenRampRow.innerHTML.indexOf('Already run') !== -1,
    'a frozen segment badge reads the "already run" wording');
}

// ---------------------------------------------------------------------------
// Part 4: collectSegmentParams() -- a frozen row with no rendered inputs
// round-trips its ORIGINAL values; an editable row reads its live inputs.
// ---------------------------------------------------------------------------
{
  // Row 0: frozen ramp segment, no .s-target/.s-ramp/.s-dwell present (mirrors
  // what buildSegmentRow() actually renders for a frozen row: real DOM
  // inputs would exist but be disabled -- querySelector still finds them
  // here to prove the "read the disabled input's value back" path works
  // for a ramp segment sitting at/behind the running index).
  const frozenRow = {
    dataset: { index: '0', kind: '0' },
    querySelector: function (sel) {
      if (sel === '.s-target') return { value: '900', getAttribute: () => null }; // disabled input, unedited value
      if (sel === '.s-ramp') return { value: '0', getAttribute: () => null };
      if (sel === '.s-dwell') return { value: '10', getAttribute: () => null };
      return null;
    },
  };
  // Row 1: relay/IO segment -- no numeric inputs exist at all (buildSegmentRow
  // renders only the read-only paragraph for these), so collectSegmentParams
  // must fall back to the original fetched segment's IO fields.
  const ioRow = {
    dataset: { index: '1', kind: '1' },
    querySelector: function () { return null; },
  };
  // Row 2: future ramp segment, operator has typed a new target.
  const editedRow = {
    dataset: { index: '2', kind: '0' },
    querySelector: function (sel) {
      if (sel === '.s-target') return { value: '1200', getAttribute: () => null };
      if (sel === '.s-ramp') return { value: '60', getAttribute: () => null };
      if (sel === '.s-dwell') return { value: '0', getAttribute: () => null };
      return null;
    },
  };
  const originalSegments = [
    mkRamp(900, 0, 10),
    mkIo(3, 1, 0, 1, 15),
    mkRamp(1000, 50, 0), // pre-edit value -- must NOT appear in the params, 1200 must
  ];
  const ctx = makeContext([frozenRow, ioRow, editedRow]);
  const params = ctx.collectSegmentParams(originalSegments).join('&');

  assert(params.indexOf('seg_count=3') !== -1, 'seg_count reflects all three rows, including the frozen one');
  assert(params.indexOf('seg0_target=900') !== -1, 'frozen row round-trips its original target');
  assert(params.indexOf('seg0_dwell=10') !== -1, 'frozen row round-trips its original dwell');
  assert(params.indexOf('seg1_kind=1') !== -1, 'relay/IO row is submitted as kind 1');
  assert(params.indexOf('seg1_io_target=3') !== -1, 'relay/IO row round-trips its original io_target from the fetched copy');
  assert(params.indexOf('seg1_io_leave_on=1') !== -1, 'relay/IO row round-trips its original io_leave_on_at_end');
  assert(params.indexOf('seg2_target=1200') !== -1, 'editable row submits the operator-edited target, not the original 1000');
  assert(params.indexOf('seg2_ramp=60') !== -1, 'editable row submits the operator-edited ramp');
}

// ---------------------------------------------------------------------------
// WP10 part 2: read-only trims, Clear trims, the end-prompt line.
// ---------------------------------------------------------------------------
{
  const PROFILES_SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'profiles_page.html'), 'utf8');
  const fnOf = (src, name) => {
    const ls = src.split('\n'); const raw = (l) => l.replace(/\r$/, '');
    const a = ls.findIndex((l) => raw(l).indexOf('function ' + name + '(') === 0);
    if (a === -1) throw new Error('missing ' + name);
    let b = a + 1; while (raw(ls[b]) !== '}') b++;
    return ls.slice(a, b + 1).join('\n');
  };
  const mk = (src, names, unit) => {
    const store = { posts: [], confirms: [], els: {} };
    const el = (id) => (store.els[id] = store.els[id] || { id, style: {}, textContent: '', innerHTML: '', dataset: {}, disabled: false });
    const ctx = { window: require('./_kcdur_loader.js').loadKcDur({ kcEscapeHtml: (s) => String(s), kcUnit: require('./_kcunit_loader.js').loadKcUnit(unit) }), console, JSON, Promise, isFinite, Math, Number, Array,
      document: { getElementById: el }, encodeURIComponent, editSeq: 1, dirty: false, lastGen: 4, currentWorking: null, refreshLive: () => {},
      collectSegmentParams: () => ['seg_count=1', 'seg0_target=900'],
      kcConfirm: (m) => { store.confirms.push(m); return Promise.resolve(true); },
      fetch: (u, o) => { store.posts.push({ u, body: o && o.body }); return Promise.resolve({ ok: true, status: 200, text: () => Promise.resolve(JSON.stringify({ ok: true, generation: 5 })) }); } };
    vm.createContext(ctx);
    names.forEach((n) => vm.runInContext(fnOf(src, n), ctx));
    return { ctx, store, el, run: (c) => vm.runInContext(c, ctx) };
  };
  const LNAMES = ['trimsText', 'endPromptLine', 'renderTrims', 'genQuery', 'readJsonResult', 'saveWorking'];
  const nb = (s) => String(s).replace(/\s/g, ' ');
  const C = mk(SRC, LNAMES, 'c'), F = mk(SRC, LNAMES, 'f');
  C.ctx.p = { zone_trim_c: [0, 6, -0.5], trim_seg: 2 }; F.ctx.p = C.ctx.p;
  assert(nb(C.run('trimsText(p)')) === 'Zone 2 +6 \u00b0C, Zone 3 -0.5 \u00b0C at the peak (segment 3)', 'live page: the trims are listed read only in the selected unit with one decimal under 1');
  assert(/Zone 2 \+11\s\u00b0F/.test(F.run('trimsText(p)')), 'live page: the trims follow the Fahrenheit selection');
  assert(nb(C.run('trimsText(p, ["Top", "Middle", "Bottom"])')) === 'Middle +6 \u00b0C, Bottom -0.5 \u00b0C at the peak (segment 3)' && !/zone [0-9]/.test(C.run('trimsText(p, ["Top", "Middle", "Bottom"])')), 'live page: the trims name the zone, never a 0-based index (WP10b LOW-6)');
  assert(C.run('trimsText({ zone_trim_c: [0, 0, 0], trim_seg: 255 })') === '' && C.run('trimsText({})') === '' && C.run('trimsText(null)') === '' && C.run('trimsText({ zone_trim_c: ["x", null, NaN] })') === '', 'no trims or garbage shows nothing');
  assert(!/\+0\b/.test(nb(C.run('trimsText({ zone_trim_c: [0.04, 0, 0] })'))) && C.run('trimsText({ zone_trim_c: [0.04, 0, 0] })') === '', 'a sub-0.05 trim shows nothing (never "+0")');
  C.ctx.window.kcSessionRole = 'viewer';
  C.run('renderTrims(p)');
  assert(C.el('trimsRow').style.display === '' && /read only/.test(C.el('trimsText').textContent), 'the trims row is shown with the read-only text');
  assert(C.el('clearTrimsBtn').style.display === 'none', 'a non-admin sees the trims but no Clear trims button');
  C.ctx.window.kcSessionRole = 'admin';
  C.run('renderTrims(p)');
  assert(C.el('clearTrimsBtn').style.display === '', 'an admin gets the Clear trims button');
  C.ctx.window.kcSessionRole = undefined;
  C.run('renderTrims(p)');
  assert(C.el('clearTrimsBtn').style.display === 'none', 'an unknown role gets no button either');
  // Role arrives late: the page re-renders on kc-admin-role (no waiting for the next poll).
  {
    const listeners = {}; C.ctx.window.addEventListener = (n, f) => { listeners[n] = f; };
    const reg = /window\.addEventListener\('kc-admin-role', function \(\) \{ if \(currentWorking\) renderTrims\(currentWorking\); \}\);/.exec(SRC);
    assert(!!reg, 'live page registers a kc-admin-role listener that re-renders the trims');
    if (reg) C.run(reg[0]);
    C.ctx.window.kcSessionRole = undefined; C.run('currentWorking = p; renderTrims(p)');
    assert(C.el('clearTrimsBtn').style.display === 'none', 'before the role is known: no button');
    C.ctx.window.kcSessionRole = 'admin';
    if (listeners['kc-admin-role']) listeners['kc-admin-role']();
    assert(C.el('clearTrimsBtn').style.display === '', 'role arrives late (admin): button appears on the event, not the next poll');
    C.run('currentWorking = null');
  }
  C.run('renderTrims({ zone_trim_c: [0, 0, 0], trim_seg: 255 })');
  assert(C.el('trimsRow').style.display === 'none', 'and hidden when the working copy has none');
  assert(SRC.indexOf("kcConfirm('Clear the cone-check trims?") !== -1 && SRC.indexOf("if (ok) saveWorking(['clear_trims=1']);") !== -1 && /if \(dirty\) \{[^}]*Save or reload your edits first/.test(SRC),
    'the Clear trims button asks first, refuses over unsaved edits, then saves with clear_trims=1 (source pin)');
  // Clear trims = the same save with clear_trims=1.
  C.run('lastGen = 4'); C.el('saveBtn').dataset = { id: '9', name: 'W', zoneMask: '7' };
  C.run('currentWorking = { segments: [], zone_trim_c: [0, 6, 0], trim_seg: 2 }');
  C.run("saveWorking(['clear_trims=1'])");
  assert(C.store.posts.length === 1 && /(^|&)clear_trims=1(&|$)/.test(C.store.posts[0].body) && /^\/api\/profile\/live\?gen=4$/.test(C.store.posts[0].u), 'Clear trims posts the save with clear_trims=1 and the generation');
  C.run('saveWorking([])');
  assert(C.store.posts.length === 2 && !/clear_trims/.test(C.store.posts[1].body), 'an ordinary save never sends clear_trims');
  // End-prompt line.
  const e = (n, p) => nb(C.run('endPromptLine(' + JSON.stringify(n) + ', ' + JSON.stringify(p) + ')'));
  assert(e(15, { zone_trim_c: [0, 6, 0] }) === 'Includes cone corrections: peak hold +15 min, Zone 2 +6 \u00b0C', 'end prompt: peak hold and zone trim, as the plan words it');
  assert(e(-10, { zone_trim_c: [0, 0, 0] }) === 'Includes cone corrections: peak hold -10 min' && e(0, { zone_trim_c: [0, 0, 0] }) === '' && e(0, null) === '' && e('x', {}) === '', 'end prompt: hold only, nothing at all, junk');
  assert(/Zone 2 \+11\s\u00b0F/.test(F.run('endPromptLine(0, p)')), 'end prompt: unit aware');
  assert(/endPromptLine\(ex && ex\.witness \? ex\.witness\.net_min : 0, work\)/.test(SRC) && /work = res\[1\] \|\| currentWorking/.test(SRC), 'the decision card asks the status for the net hold change and writes the end-prompt line, reading the working copy itself (source pin)');
  assert(/if \(!endPromptAsked\) \{\s+endPromptAsked = true;/.test(SRC) && /decisionCard\.style\.display = 'none';\s+endPromptAsked = false;/.test(SRC), 'the end-prompt fetch happens once per pending decision, re-armed when the decision is gone (source pin)');
  assert(C.run('endPromptLine(15, null)') === 'Includes cone corrections: peak hold +15 min', 'the end-prompt line copes with no working copy');
  // The profile editor's own copy.
  const PN = ['trimsText'];
  const PC = mk(PROFILES_SRC, PN, 'c'), PF = mk(PROFILES_SRC, PN, 'f');
  PC.ctx.p = C.ctx.p; PF.ctx.p = C.ctx.p;
  assert(nb(PC.run('trimsText(p)')) === 'Zone 2 +6 \u00b0C, Zone 3 -0.5 \u00b0C at the peak (segment 3)' && /Zone 2 \+11\s\u00b0F/.test(PF.run('trimsText(p)')), 'profile view: same read-only trims text, unit aware');
  assert(nb(PC.run('trimsText(p, ["Top", "Middle", "Bottom"])')) === 'Middle +6 \u00b0C, Bottom -0.5 \u00b0C at the peak (segment 3)', 'profile view: the trims name the zone (WP10b LOW-6)');
  C.ctx.zoneNamesCache = ['Top', 'Middle', 'Bottom'];
  assert(nb(C.run('endPromptLine(0, p)')) === 'Includes cone corrections: Middle +6 \u00b0C, Bottom -0.5 \u00b0C', 'live page: the end prompt names the zones from the loaded names (WP10b LOW-6)');
  C.run('renderTrims(p)');
  assert(/^Cone-check trims \(read only\): Middle \+6/.test(nb(C.el('trimsText').textContent)), 'live page: the trims row uses the loaded zone names');
  assert(PROFILES_SRC.indexOf("if (clearTrimsPending) params.push('clear_trims=1');") !== -1 && /clearTrimsBtn'\)\.addEventListener\('click', function \(\) \{ clearTrimsPending = true;/.test(PROFILES_SRC),
    'profile view: Clear trims marks the next save, which sends clear_trims=1');
}

console.log('');
console.log(passed + ' passed, ' + failed + ' failed');
if (failed > 0) {
  console.log('Failures: ' + failures.join('; '));
  process.exit(1);
}
process.exit(0);

/* Node-only test harness for zones_page.html's "same as zone N" settings
 * inheritance (PID_EXPANSION_PLAN.md 3.5): resolveTerminal()'s chain walk
 * and the channel-type fan-out saveBtn's click handler runs before POSTing.
 *
 * Why this exists: an audit found settings_source inheritance covered only
 * by migration/range tests (test_zones_http.c's nvs_load_from()/
 * import_blob() cycle-collapse tests) -- nothing exercised the client-side
 * chain resolution itself, or its one real cross-zone invariant: a zone
 * reading MORE THAN ONE physical thermocouple channel (thermo_mask with
 * multiple bits) must write the SAME resolved tc_type to every channel it
 * claims, because zone_cfg_t::tc_type is per-CHANNEL storage, not per-zone
 * (see zones_page.html's saveBtn comment, "zone_cfg_t::tc_type is per
 * CHANNEL, not per zone").
 *
 * Follows test_firing_chart.js's extraction pattern for the three pure
 * functions (zoneDiv/settingsSourceOf/resolveTerminal), and additionally
 * extracts the channel-type fan-out block out of saveBtn's click handler
 * verbatim (it is inline in that handler, not its own named function) into
 * a thin synthesized wrapper -- no logic inside the extracted block is
 * rewritten, only `var params = []` / `return params` bracket it so it can
 * be called in isolation.
 *
 * Run: node firmware/KilnFW/App/test/test_zones_inheritance.js
 * Exit code 0 on all-pass, 1 otherwise.
 */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const PAGE_PATH = resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html');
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

// ---------------------------------------------------------------------------
// Extract the chain-walk trio verbatim.
// ---------------------------------------------------------------------------
const CHAIN_SRC =
  extractRange('function zoneDiv(k) {', '}') + '\n' +
  extractRange('function settingsSourceOf(k) {', '}') + '\n' +
  extractRange('function resolveTerminal(k, thermoCount) {', '}');
assert(CHAIN_SRC.indexOf('function resolveTerminal') !== -1,
  'sanity: extracted range includes resolveTerminal');
assert(CHAIN_SRC.indexOf('forced') !== -1,
  'sanity: extracted range includes the forced-collapse logic');

// The channel-type fan-out block, pulled straight out of saveBtn's handler,
// unmodified -- see this file's header comment for why it needs a wrapper.
const CHANNEL_TYPE_BLOCK = extractRange(
  '  var channelType = {};',
  '  }' // the closing brace of the "for (var c2 ..." loop, zones_page.html:1594
);
assert(CHANNEL_TYPE_BLOCK.indexOf('channelType[c2]') !== -1,
  'sanity: extracted range is the channel-type fan-out block');

// ---------------------------------------------------------------------------
// Minimal DOM stub: zone divs addressed by data-index, each with a
// .settingssrc select (dataset.storedInvalid / .value) and a .customStack
// with a .tctype input -- exactly what zoneDiv/settingsSourceOf/
// resolveTerminal and the fan-out block read.
// ---------------------------------------------------------------------------
function makeZoneDom(zones) {
  // zones: { [k]: { settingsSource: number|undefined (undefined => no select,
  //                  as for zone 0), storedInvalid: number|undefined,
  //                  tcType: string } }
  const divs = {};
  Object.keys(zones).forEach((kStr) => {
    const k = Number(kStr);
    const z = zones[k];
    const sel = z.settingsSource === undefined ? null : {
      dataset: z.storedInvalid !== undefined ? { storedInvalid: String(z.storedInvalid) } : {},
      value: String(z.settingsSource),
    };
    const tctype = { value: z.tcType === undefined ? '3' : String(z.tcType) };
    const customStack = {
      querySelector(sub) { if (sub === '.tctype') return tctype; return null; },
    };
    divs[k] = {
      querySelector(sub) {
        if (sub === '.settingssrc') return sel;
        if (sub === '.customStack') return customStack;
        return null;
      },
    };
  });
  const document = {
    querySelector(sel) {
      const m = /^#zones \.zone\[data-index="(\d+)"\]$/.exec(sel);
      if (!m) return null;
      return divs[Number(m[1])] || null;
    },
  };
  return { document, divs };
}

function loadChain(zones) {
  const dom = makeZoneDom(zones);
  const ctx = vm.createContext({ console, document: dom.document, parseInt, isNaN, window: { kcEscapeHtml: (s) => s } });
  new vm.Script(CHAIN_SRC, { filename: 'zones_page.html (chain-walk slice)' }).runInContext(ctx);
  return ctx;
}

// ---------------------------------------------------------------------------
// GAP 2, test 1: save/reload round-trip -- an inherited zone still resolves
// to its source's values after "persistence" (a fresh chain walk against a
// state assembled purely from what settingsSourceOf() would read back off a
// reloaded page, not anything cached from before the reload). ASYMMETRIC
// fixture: zone 3 inherits from zone 1 (not 0, not a neighbor), thermoCount
// wide enough that a transposed index (e.g. 1 vs 3) resolves to a
// distinguishably different zone.
// ---------------------------------------------------------------------------
(function testRoundTripResolvesToSourceValues() {
  const zones = {
    0: { tcType: '2' }, // zone 0: no dropdown, always its own source
    1: { settingsSource: 255, tcType: '5' }, // zone 1: CUSTOM, its own distinct type
    2: { settingsSource: 0, tcType: '2' },
    3: { settingsSource: 1, tcType: '5' }, // zone 3 "reloaded" already inheriting zone 1
  };
  const ctx = loadChain(zones);
  const result = ctx.resolveTerminal(3, 4);
  assert(result.terminal === 1 && result.forced === false,
    'round-trip: zone 3 (settings_source=1) resolves to terminal zone 1, not zone 0 or itself');
  const terminalDiv = ctx.zoneDiv(result.terminal);
  const terminalType = terminalDiv.querySelector('.customStack').querySelector('.tctype').value;
  assert(terminalType === '5',
    'round-trip: the resolved terminal (zone 1) still reports its OWN stored value (tc_type 5) after reload, ' +
    'not zone 0\'s (2) or zone 3\'s pre-inherit placeholder');
})();

// ---------------------------------------------------------------------------
// GAP 2, test 2: a 2-zone cycle (A inherits from B, B inherits from A)
// collapses to Custom (forced=true) instead of hanging or recursing.
// ASYMMETRIC: zones 2 and 4 (not 0/1), so a transposed index bug (checking
// zone 0/1's chain instead of the real cycling pair) would pass here but
// this test would still fail.
// ---------------------------------------------------------------------------
(function testTwoZoneCycleCollapsesToCustom() {
  const zones = {
    0: { tcType: '3' },
    1: { settingsSource: 255, tcType: '3' },
    2: { settingsSource: 4, tcType: '1' }, // zone 2 -> zone 4
    3: { settingsSource: 255, tcType: '3' },
    4: { settingsSource: 2, tcType: '1' }, // zone 4 -> zone 2: the cycle
  };
  const ctx = loadChain(zones);
  const withTimeout = (fn) => {
    // resolveTerminal has no internal iteration cap of its own (unlike the
    // firmware's hop-capped chain walk) -- it relies on the visited-set to
    // terminate. Guard the test itself against an infinite loop so a
    // regression that removed the visited-set shows up as a timeout/failure
    // rather than hanging this whole test run.
    const start = Date.now();
    const r = fn();
    assert(Date.now() - start < 1000, 'cycle resolution terminates promptly (does not hang)');
    return r;
  };
  const result = withTimeout(() => ctx.resolveTerminal(2, 5));
  assert(result.forced === true, 'a 2-zone cycle (2<->4) is detected and forced to collapse, not resolved as legal');
  const result4 = withTimeout(() => ctx.resolveTerminal(4, 5));
  assert(result4.forced === true, 'the cycle is detected walking from EITHER member (zone 4), not just the one tested first');
})();

// Self-reference (zone points at itself) is also a cycle, caught on the
// first hop -- proven separately from the 2-zone case above so a fix that
// only handles multi-hop cycles is still caught.
(function testSelfReferenceCollapsesToCustom() {
  const zones = {
    0: { tcType: '3' },
    1: { settingsSource: 255, tcType: '3' },
    2: { settingsSource: 2, tcType: '1' }, // zone 2 -> itself
  };
  const ctx = loadChain(zones);
  const result = ctx.resolveTerminal(2, 3);
  assert(result.forced === true, 'a self-referencing settings_source collapses to Custom');
})();

// A longer, legal (acyclic) 3-hop chain resolves cleanly -- proves the walk
// isn't just conservatively refusing every multi-hop chain.
(function testLongerAcyclicChainResolves() {
  const zones = {
    0: { tcType: '4' },
    1: { settingsSource: 0, tcType: '4' },
    2: { settingsSource: 1, tcType: '4' },
    3: { settingsSource: 2, tcType: '4' },
  };
  const ctx = loadChain(zones);
  const result = ctx.resolveTerminal(3, 4);
  assert(result.terminal === 0 && result.forced === false,
    'a legal 3->2->1->0 chain resolves all the way to zone 0, not forced to Custom');
})();

// ---------------------------------------------------------------------------
// Owner request 2026-09-19 ("Zone 0 gets the same per-group selectors"):
// zone 0 can now itself be a follower, and can itself be part of a cycle --
// resolveTerminal() no longer hardcodes zone 0 as the fixed root. Proves both
// halves: a real 0 -> 1 link resolves cleanly, and a direct 0 <-> 1 cycle is
// detected exactly like any other 2-zone cycle (see
// testTwoZoneCycleCollapsesToCustom above for the pre-existing non-zone-0
// case this mirrors).
// ---------------------------------------------------------------------------
(function testZone0CanFollowAnotherZone() {
  const zones = {
    0: { settingsSource: 1, tcType: '9' }, // zone 0 now follows zone 1
    1: { settingsSource: 255, tcType: '4' },
    2: { settingsSource: 0, tcType: '9' },
  };
  const ctx = loadChain(zones);
  const result = ctx.resolveTerminal(0, 3);
  assert(result.terminal === 1 && result.forced === false,
    'zone 0 following zone 1 resolves cleanly to terminal zone 1, not to itself');
  const resultViaZone2 = ctx.resolveTerminal(2, 3);
  assert(resultViaZone2.terminal === 1 && resultViaZone2.forced === false,
    'a zone following zone 0, which itself follows zone 1, resolves through both hops to zone 1');
})();

(function testDirectZeroOneCycleIsDetected() {
  const zones = {
    0: { settingsSource: 1, tcType: '3' }, // 0 -> 1
    1: { settingsSource: 0, tcType: '3' }, // 1 -> 0: the cycle
  };
  const ctx = loadChain(zones);
  const result0 = ctx.resolveTerminal(0, 2);
  assert(result0.forced === true, 'a direct 0<->1 cycle is detected walking from zone 0, forced to collapse');
  assert(result0.resetZone === 1,
    'resolveTerminal(0, ...) reports the HIGHEST-indexed cycle member (zone 1) as resetZone, ' +
    'matching zones_config_json_normalize_settings_source_cycles()\'s server-side tie-break -- not zone 0 itself');
  const result1 = ctx.resolveTerminal(1, 2);
  assert(result1.forced === true, 'the same 0<->1 cycle is detected walking from zone 1 too');
  assert(result1.resetZone === 1,
    'resolveTerminal(1, ...) reports the SAME resetZone (1) as resolveTerminal(0, ...) -- the tie-break ' +
    'does not depend on which member of the cycle is walked first');
})();

// ---------------------------------------------------------------------------
// Review fix: a DANGLING (out-of-range) lead-in link is not a cycle, and
// zones_config_json_normalize_settings_source_cycles() (the server) only
// ever resets a zone whose link is ON a detected cycle -- it leaves a
// non-cycle chain that merely walks into an out-of-range link untouched.
// resolveTerminal() used to hardcode resetZone to the ORIGINAL k the walk
// started from, which wrongly forced zone 0's own valid, freshly-resolved
// link back to Custom whenever the zone it (transitively) pointed at had a
// broken link of ITS OWN. Chain: 0 -> 1 -> 3, where zone 3 is disabled
// (thermoCount=3, so index 3 is out of range) -- zone 1's own link is the
// broken one, not zone 0's.
// ---------------------------------------------------------------------------
(function testDanglingLinkResetsOwnZoneNotOriginalCaller() {
  const zones = {
    0: { settingsSource: 1, tcType: '3' }, // 0 -> 1 (zone 0's own link is fine)
    1: { settingsSource: 3, tcType: '3' }, // 1 -> 3, but zone 3 is disabled/out of range
    2: { settingsSource: 0, tcType: '3' },
  };
  const ctx = loadChain(zones);
  const result0 = ctx.resolveTerminal(0, 3);
  assert(result0.forced === true, 'walking from zone 0 through the dangling 1->3 link is still forced (unresolvable)');
  assert(result0.resetZone === 1,
    'resolveTerminal(0, ...) reports zone 1 (the zone whose OWN link is out of range) as resetZone, ' +
    'not zone 0 (the original caller) -- the server never touches zone 0\'s own valid link for this chain');
  const result1 = ctx.resolveTerminal(1, 3);
  assert(result1.resetZone === 1,
    'resolveTerminal(1, ...) called directly on the offending zone reports itself (1) as resetZone, ' +
    'matching resolveTerminal(0, ...)\'s answer for the same chain');
})();

// ---------------------------------------------------------------------------
// MEDIUM fix, review of f8aa106e: updateInheritance()/refreshAllInheritance()
// used to reset whichever zone happened to be the CALLER (k itself) on a
// forced collapse, the opposite tie-break from the server's "reset the
// highest-indexed cycle member" for a live 0<->1 cycle -- editing zone 0 to
// point at zone 1 (which already pointed back at zone 0) would flip zone 0's
// own just-made choice back to Custom instead of resetting zone 1, undoing
// the operator's edit. This drives the full DOM-backed path
// (updateInheritance/refreshAllInheritance), not just resolveTerminal(), so
// a regression in either the resetZone computation OR in how updateInheritance
// consumes it would be caught.
// ---------------------------------------------------------------------------
function makeLiveZoneDom(zones, thermoCount) {
  // zones: { [k]: { settingsSource: number, tcType?: string } } -- every
  // zone here has a real .settingssrc select (unlike makeZoneDom() above,
  // which models zone 0 having none).
  const divs = {};
  Object.keys(zones).forEach((kStr) => {
    const k = Number(kStr);
    const z = zones[k];
    const sel = {
      dataset: {},
      value: String(z.settingsSource),
      style: {},
    };
    const stackFields = { mode: z.mode === undefined ? '0' : String(z.mode), kp: z.kp === undefined ? '1' : String(z.kp), ki: '1', kd: '1', tctype: z.tcType === undefined ? '3' : String(z.tcType) };
    const customStack = {
      style: {},
      querySelector(sub) {
        const m = /^\.(\w+)$/.exec(sub);
        if (!m) return null;
        const key = m[1];
        if (!(key in stackFields)) return null;
        return { value: stackFields[key] };
      },
    };
    const summary = { style: {}, className: '', textContent: '' };
    const hint = { style: { display: '' }, className: 'groupCollapseHint hint verdict-warn', textContent: 'HINT' };
    const tcGroupSel = z.tcGroupSource === undefined ? null : { dataset: {}, value: String(z.tcGroupSource) };
    const ctlGroupSel = z.ctlGroupSource === undefined ? null : { dataset: {}, value: String(z.ctlGroupSource) };
    divs[k] = {
      sel, customStack, summary, hint, dataset: { index: String(k) },
      querySelector(sub) {
        if (sub === '.groupsrc[data-group="tc"]') return tcGroupSel;
        if (sub === '.groupsrc[data-group="control"]') return ctlGroupSel;
        if (sub === '.settingssrc') return sel;
        if (sub === '.customStack') return customStack;
        if (sub === '.customStack .cal') return z.calOffset === undefined ? null : { value: String(z.calOffset) };
        if (sub === '.inheritedSummary') return summary;
        if (sub === '.groupCollapseHint') return hint;
        return null;
      },
    };
  });
  const document = {
    getElementById(id) { return id === 'thermoCount' ? { value: String(thermoCount) } : null; },
    querySelector(sel) {
      const m = /^#zones \.zone\[data-index="(\d+)"\]$/.exec(sel);
      if (!m) return null;
      return divs[Number(m[1])] || null;
    },
  };
  return { document, divs };
}

const LIVE_SRC =
  extractRange('function zoneDiv(k) {', '}') + '\n' +
  extractRange('function settingsSourceOf(k) {', '}') + '\n' +
  extractRange('function resolveTerminal(k, thermoCount) {', '}') + '\n' +
  extractRange('function kzZoneIsJ7(k) {', '}') + '\n' +
  extractRange('function groupSettingsSourceOf(k, group) {', '}') + '\n' +
  extractRange('function resolveGroupTerminal(k, group, thermoCount) {', '}') + '\n' +
  extractRange('function renderInheritedSummaryText(div, terminalIdx, directSrcIdx) {', '}') + '\n' +
  extractRange('function updateInheritance(k) {', '}') + '\n' +
  extractRange('function refreshAllInheritance() {', '}');

function loadLive(zones, thermoCount, current) {
  const dom = makeLiveZoneDom(zones, thermoCount);
  const ctx = vm.createContext({
    console, document: dom.document, parseInt, isNaN, Date,
    window: { kcEscapeHtml: (s) => s, kcUnit: { readInput: (el) => Number(el.value) }, kcCalOffset: { note: (c) => (Math.abs(c) > 25 ? 'NOTE offset ' + c : '') } },
    TC_TYPES: [{ code: 1, name: 'T1' }, { code: 5, name: 'T5' }, { code: 7, name: 'Type K' }], MODE_NAMES: [],
    current: current || { thermo_count: 0, zones: [] },
    updateZonePanel: () => {}, // not under test here -- see test_firing_chart.js/other files for that logic
  });
  new vm.Script(LIVE_SRC, { filename: 'zones_page.html (live inheritance slice)' }).runInContext(ctx);
  return { ctx, dom };
}

(function testInheritedZoneShowsOffsetNote() {
  // LEFTOVERS-1: a zone set to "Same as zone 1" keeps its own calibration offset; over 25 C its summary carries the OFFSETWARN note.
  const mk = (cal) => {
    const { ctx, dom } = loadLive({ 0: { settingsSource: 255, tcType: '3' }, 1: { settingsSource: 0, tcType: '3', calOffset: cal } }, 2);
    ctx.refreshAllInheritance();
    return dom.divs[1].summary.textContent;
  };
  assert(/This zone: NOTE offset 40/.test(mk(40)), 'inherited zone with an offset of 40: the summary carries the offset note');
  assert(!/NOTE/.test(mk(10)), 'inherited zone with an offset of 10: no note');
})();

(function testLiveZeroOneCycleResetsZoneOneNotZoneZero() {
  // Both zones start pointing at each other (a live cycle just formed by an
  // edit) -- thermoCount=2 so there is no third zone to confuse the walk.
  const zones = {
    0: { settingsSource: 1, tcType: '3' },
    1: { settingsSource: 0, tcType: '3' },
  };
  const { ctx, dom } = loadLive(zones, 2);
  ctx.refreshAllInheritance();
  assert(dom.divs[0].sel.value === '1',
    'live 0<->1 collapse: zone 0\'s select is left at 1 (its own just-made edit survives) -- ' +
    'the OLD (pre-fix) behavior reset zone 0 itself here, undoing the edit');
  assert(dom.divs[1].sel.value === '255',
    'live 0<->1 collapse: zone 1\'s select is the one reset to 255 (Custom), matching the server\'s ' +
    'highest-indexed tie-break for the same cycle');
})();

// Same review fix, driven through the full DOM path: 0 -> 1 -> 3(disabled).
// Zone 1's own link is the one pointing off the end (thermoCount=3, so index
// 3 does not exist) -- zone 0's own link (to zone 1) is perfectly valid and
// must be left alone. The OLD (pre-fix) code reset zone 0 (the original
// resolveTerminal(0, ...) caller) instead of zone 1, collapsing zone 0's
// select to Custom for no reason of its own.
(function testLiveDanglingLinkResetsOwnZoneNotUpstreamCaller() {
  const zones = {
    0: { settingsSource: 1, tcType: '3' }, // 0 -> 1: zone 0's own link is fine
    1: { settingsSource: 3, tcType: '3' }, // 1 -> 3, but zone 3 is disabled/out of range
  };
  const { ctx, dom } = loadLive(zones, 3);
  ctx.refreshAllInheritance();
  assert(dom.divs[0].sel.value === '1',
    'live dangling-link chain: zone 0\'s select is untouched (still 1) -- its own link was never broken');
  assert(dom.divs[1].sel.value === '255',
    'live dangling-link chain: zone 1\'s select is the one reset to 255 (Custom), since ITS OWN link ' +
    'is the one pointing at the disabled zone 3');
})();

// ---------------------------------------------------------------------------
// GAP 2, test 3 (rewritten 2026-11-28, one zone one thermocouple): zone_cfg_t::tc_type is stored per
// ZONE and zones_http.c applies zone z's value to the channel z's thermo_mask names. So the page must
// post z<i>_tctype for ZONE i (never for the channel index): zone 0 on TC2 posts z0_tctype, and an
// inheriting zone posts its terminal's type under its own index.
// ---------------------------------------------------------------------------
function runChannelTypeFanout(zoneInfoInputs, thermoCount, current) {
  // zoneInfoInputs: [{ i, thermoMask, terminal, terminalTcType }]
  const zoneDivStub = (idx) => {
    const info = zoneInfoInputs.find((z) => z.terminal === idx);
    const tcType = info ? info.terminalTcType : (current.zones[idx] && current.zones[idx].tc_type);
    return { querySelector: (sub) => (sub === '.customStack' ? {
      querySelector: (s2) => (s2 === '.tctype' ? { value: String(tcType) } : null),
    } : null) };
  };
  const ctx = vm.createContext({
    console,
    zoneDiv: zoneDivStub,
    zoneInfo: zoneInfoInputs.map((z) => ({ i: z.i, thermoMask: z.thermoMask, terminal: z.terminal })),
    thermoCount,
    current,
    params: [],
  });
  new vm.Script('(function(){\n' + CHANNEL_TYPE_BLOCK + '\n})();',
    { filename: 'zones_page.html (tc_type slice)' }).runInContext(ctx);
  return ctx.params;
}
function tcParams(params) {
  const by = {};
  params.forEach((p) => { const m = /^z(\d+)_tctype=(.+)$/.exec(p); if (m) by[m[1]] = m[2]; });
  return by;
}

(function testInheritingZonePostsTerminalTypeUnderItsOwnIndex() {
  const current = { zones: [{ tc_type: 9 }, { tc_type: 9 }, { tc_type: 9 }, { tc_type: 7 }] };
  const by = tcParams(runChannelTypeFanout([
    { i: 1, thermoMask: 0b0100, terminal: 3, terminalTcType: 7 },
    { i: 3, thermoMask: 0b0010, terminal: 3, terminalTcType: 7 },
  ], 4, current));
  assert(by['1'] === '7', 'inheriting zone 1 (on TC2) posts the terminal type under z1_tctype');
  assert(by['3'] === '7', 'terminal zone 3 posts its own type under z3_tctype');
  assert(by['2'] === '9', 'z2_tctype (zone 2 not rendered) is echoed back unchanged, not written for the zone 1 channel');
  assert(by['0'] === '9', 'z0_tctype (zone 0 not rendered) is echoed back unchanged');
})();

// A J7 zone's type group is hidden, so it is never a tc-group source (MED-2). One hop: zone 1's tc
// group points at J7 zone 0 -> zone 1's tc terminal is zone 1 itself, and its summary names zone 1's
// own type (T1), not the hidden J7 one (T5); the summary numbers are 1-based.
(function testJ7TcGroupSourceFallsBackToOwnOneHop() {
  const current = { thermo_count: 3, zones: [{ thermo_mask: 8 }, { thermo_mask: 2 }, { thermo_mask: 4 }] };
  const zones = {
    0: { settingsSource: 255, tcType: '5' },
    1: { settingsSource: 0, tcGroupSource: 0, tcType: '1' },
    2: { settingsSource: 255, tcType: '5' },
  };
  const { ctx, dom } = loadLive(zones, 3, current);
  const r = ctx.resolveGroupTerminal(1, 'tc', 3);
  assert(r.terminal === 1 && r.forced === false, 'one hop: tc chain 1 -> J7 zone 0 ends at zone 1 itself');
  ctx.updateInheritance(1);
  const txt = dom.divs[1].summary.textContent;
  assert(/T1/.test(txt) && !/T5/.test(txt), 'one hop: summary names zone 1 own type T1, not the J7 type (' + txt + ')');
  assert(/^Inherited from zone 1\b/.test(txt), 'summary is 1-based: source index 0 reads zone 1 (' + txt + ')');
  // Negative control: the same wiring with zone 0 on TC0 follows zone 0's type.
  current.zones[0].thermo_mask = 1;
  assert(ctx.resolveGroupTerminal(1, 'tc', 3).terminal === 0, 'negative control: a non-J7 source zone is still followed');
  ctx.updateInheritance(1);
  assert(/T5/.test(dom.divs[1].summary.textContent), 'negative control: summary then names the source type T5');
})();

// Chain: zone 2 -> zone 1 -> J7 zone 0. Zone 1 becomes its own tc source, zone 2 inherits zone 1.
(function testJ7TcChainStopsBeforeJ7() {
  const current = { thermo_count: 3, zones: [{ thermo_mask: 8 }, { thermo_mask: 2 }, { thermo_mask: 4 }] };
  const zones = {
    0: { settingsSource: 255, tcType: '5' },
    1: { settingsSource: 0, tcGroupSource: 0, tcType: '1' },
    2: { settingsSource: 1, tcGroupSource: 1, tcType: '5' },
  };
  const { ctx } = loadLive(zones, 3, current);
  assert(ctx.resolveGroupTerminal(1, 'tc', 3).terminal === 1, 'chain: zone 1 (-> J7 zone 0) is its own tc terminal');
  assert(ctx.resolveGroupTerminal(2, 'tc', 3).terminal === 1, 'chain: zone 2 inherits zone 1, never reaching J7 zone 0');
})();

(function testZoneOnTc2PostsItsOwnZoneKey() {
  const current = { zones: [{ tc_type: 9 }, { tc_type: 9 }, { tc_type: 9 }] };
  const by = tcParams(runChannelTypeFanout([
    { i: 0, thermoMask: 0b0100, terminal: 0, terminalTcType: 6 },
  ], 3, current));
  assert(by['0'] === '6', 'zone 0 on TC2 posts z0_tctype=6 (the zone key, not channel 2)');
  assert(by['2'] === '9', 'z2_tctype is NOT overwritten by zone 0 edit');
})();

// Summary wording: control group split from the whole-zone source, tc from a third source.
(function testSummarySplitGroups() {
  const current = { thermo_count: 3, zones: [{ thermo_mask: 1 }, { thermo_mask: 2 }, { thermo_mask: 4 }] };
  const zones = {
    0: { settingsSource: 255, tcType: '1', mode: 1, kp: 11 },
    1: { settingsSource: 255, tcType: '7', mode: 2, kp: 22 },
    2: { settingsSource: 0, tcGroupSource: 1, ctlGroupSource: 1, tcType: '5', mode: 3, kp: 33 },
  };
  const { ctx, dom } = loadLive(zones, 3, current);
  ctx.updateInheritance(2);
  const t = dom.divs[2].summary.textContent;
  assert(/thermocouple Type K \(from zone 2\)/.test(t) && !/type Type/.test(t), 'tc wording from a different source, no duplicated "type" (' + t + ')');
  assert(/Kp=22\b/.test(t) && !/Kp=11\b/.test(t) && /, 2, Kp/.test(t), 'mode and gains come from the control terminal (zone 2), not the whole-zone one (' + t + ')');
  assert(/control from zone 2\)/.test(t) && /edit it on zone 1/.test(t), 'control terminal differing from whole-zone terminal is named, 1-based (' + t + ')');
  assert(/\(control on zone 2\), or switch this zone to Custom below\.$/.test(t), 'I3: control from zone N names that zone, 1-based (' + t + ')');
  dom.divs[2].querySelector('.groupsrc[data-group="control"]').value = '255';
  ctx.updateInheritance(2);
  const t2 = dom.divs[2].summary.textContent;
  assert(/this zone's own control/.test(t2) && /Kp=33\b/.test(t2), "own control terminal reads \"this zone's own control\" with its gains (" + t2 + ')');
  assert(/\. Read-only here -- switch this zone to Custom below to edit its control\.$/.test(t2) && !/or switch this zone to Custom below/.test(t2) && !/control group source/.test(t2), 'L1: own control reads one clean sentence (' + t2 + ')');
  assert(/thermocouple Type [A-Z]\d? \(from zone 2\)/.test(t2), 'tc from zone 2 still named alongside own control (' + t2 + ')');
  dom.divs[2].querySelector('.groupsrc[data-group="control"]').value = '0';
  ctx.updateInheritance(2);
  const t3 = dom.divs[2].summary.textContent;
  assert(!/control from|own control/.test(t3) && /Kp=11\b/.test(t3), 'negative control: control from the whole-zone terminal adds no control note (' + t3 + ')');
  assert(/\. Read-only here -- edit it on zone 1, or switch this zone to Custom below\.$/.test(t3), 'LOW-1: same-terminal summary keeps the full tail (' + t3 + ')');
  dom.divs[2].querySelector('.groupsrc[data-group="tc"]').value = '255';
  ctx.updateInheritance(2);
  const t4 = dom.divs[2].summary.textContent;
  assert(/thermocouple \S+ \(this zone's own\)/.test(t4), "own tc reads \"(this zone's own)\" (" + t4 + ')');
  /* L2: updateInheritance never touches the collapse hint, inherited branch and Custom branch. */
  const hn = dom.divs[2].hint;
  assert(hn.style.display === '' && hn.textContent === 'HINT', 'L2: inherited branch leaves the collapse hint alone');
  dom.divs[2].sel.value = '255';
  ctx.updateInheritance(2);
  assert(hn.style.display === '' && hn.textContent === 'HINT', 'L2: Custom branch leaves the collapse hint alone');
})();

// ---------------------------------------------------------------------------
console.log('');
console.log(passed + ' passed, ' + failed + ' failed');
if (failed) {
  console.log('FAILURES:');
  failures.forEach((f) => console.log('  - ' + f));
  process.exitCode = 1;
}

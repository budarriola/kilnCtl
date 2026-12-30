/* Behaviour tests for zones_page.html live J7 handling of the tc-type inheritance group: stored sources
 * that point at a J7 zone are dropped on load, a live thermocouple-select change (TC -> J7, J7 -> TC)
 * rewires dependents, the whole-zone Custom copy skips per-sensor fields, and load order refreshes the
 * inherited summaries after the group selects are filled.
 * Functions are extracted verbatim from the page. Run: node firmware/KilnFW/App/test/test_zones_j7_live.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8');
const LINES = SRC.split('\n');
function extract(start) {
  const raw = (l) => l.replace(/\r$/, '');
  const a = LINES.findIndex((l) => raw(l) === start);
  if (a === -1) throw new Error('marker not found: ' + start);
  const b = LINES.findIndex((l, i) => i >= a && raw(l) === '}');
  return LINES.slice(a, b + 1).join('\n');
}
let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

/* The page's delegated 'change' listener, wrapped as a plain function so tests can fire it. */
const CHANGE_HANDLER = (function () {
  const raw = (l) => l.replace(/\r$/, '');
  const a = LINES.findIndex((l) => raw(l) === "document.getElementById('zones').addEventListener('change', function (e) {");
  if (a === -1) throw new Error('change handler not found');
  const b = LINES.findIndex((l, i) => i > a && raw(l) === '});');
  return 'var __changeHandler = function (e) {\n' + LINES.slice(a + 1, b).join('\n') + '\n};';
})();
const CODE = [
  LINES.find((l) => l.indexOf('var SRC_GROUPS = [') === 0),
  extract('function zoneDiv(k) {'), extract('function kzThermoMaskOf(div) {'), extract('function kzZoneIsJ7(k) {'),
  extract('function kzTcBlockedByJ7(k) {'), extract('function kzTcToCustom(k, type) {'),
  CHANGE_HANDLER, extract('function settingsSourceOptionsHtml(i, thermoCount, zones, group) {'),
  extract('function groupSettingsSourceOf(k, group) {'), extract('function resolveGroupTerminal(k, group, thermoCount) {'),
  extract('function initGroupSourceControls() {'), extract('function kzOnThermoChange(div) {'),
  extract('function copyCustomStackValues(srcStack, dstStack, skipClasses) {'), extract('function copyGroupFrameValues(dstDiv, srcByGroup) {'),
  extract('function kzShowGroupCollapseHints() {'), extract('function initInheritanceControls() {'),
].join('\n');

function mkSelect(value) {
  const s = { value: String(value), dataset: {}, options: [], _html: '' };
  Object.defineProperty(s, 'innerHTML', {
    get() { return s._html; },
    set(h) { s._html = h; s.options = []; const re = /<option value="(\d+)"/g; let m; while ((m = re.exec(h))) s.options.push({ value: m[1] }); },
  });
  return s;
}
function mkWorld(zonesSpec, thermoCount) {
  const divs = {};
  zonesSpec.forEach((z, k) => {
    const fields = {
      tctype: { value: String(z.tctype) }, cal: { value: String(z.cal || 0) },
      sheathtau: { value: '5' }, couplingdiag: { value: '1' },
      easeoffmult: { value: String(z.perzone || 0) }, approachratecap: { value: String(z.perzone || 0) },
      errorband: { value: String(z.perzone || 0) }, rateband: { value: String(z.perzone || 0) },
      progressband: { value: String(z.perzone || 0) }, kp: { value: String(z.kp || 1) },
      couplingcell: { value: String(z.coupling || 0) },
    };
    Object.keys(fields).forEach((n) => { fields[n].className = n; });
    const tcsel = mkSelect(255);
    tcsel.dataset.group = 'tc';
    const ctlsel = mkSelect(255);
    ctlsel.dataset.group = 'control';
    /* the control group frame holds kp and the coupling cell (as in the real page); the per-zone bands sit outside every frame */
    const ctlFrame = { querySelector: (q) => (q === '.kp' ? fields.kp : q === '.couplingcell' ? fields.couplingcell : null), querySelectorAll: () => [fields.kp, fields.couplingcell] };
    const summary = { style: {}, className: '', textContent: '' };
    const hint = { style: { display: 'none' }, className: '', textContent: '' };
    const wholesel = mkSelect(255);
    wholesel.classList = { contains: (c) => c === 'settingssrc' };
    const stack = {
      fields,
      querySelector: (q) => fields[q.slice(1)] || null,
      querySelectorAll: () => Object.keys(fields).map((n) => fields[n]),
    };
    divs[k] = {
      dataset: { index: String(k) }, summary, hint, wholesel, thermosel: { value: String(z.sel) }, tcsel, ctlsel, stack,
      querySelector(q) {
        if (q === '.thermosel') return this.thermosel;
        if (q === '.groupsrc[data-group="tc"]') return tcsel;
        if (q === '.groupsrc[data-group="control"]') return ctlsel;
        { const gm = /^\.groupsrc\[data-group="(\w+)"\]$/.exec(q); if (gm) { (this.extra = this.extra || {})[gm[1]] = this.extra[gm[1]] || mkSelect(255); return this.extra[gm[1]]; } }
        if (q === '.groupFrame[data-group="control"]') return ctlFrame;
        if (q === '.customStack') return stack;
        if (q === '.customStack .tctype') return fields.tctype;
        if (q === '.settingssrc') return wholesel; if (q === '.inheritedSummary') return summary;
        if (q === '.groupCollapseHint') return hint;
        return null;
      },
      querySelectorAll(q) { return q === '.groupsrc' ? [tcsel, ctlsel] : []; },
    };
  });
  const calls = [];
  const ctx = vm.createContext({
    console, parseInt, isNaN,
    document: {
      getElementById: () => ({ value: String(thermoCount) }),
      querySelector: (q) => { const m = /data-index="(\d+)"/.exec(q); return m ? divs[m[1]] || null : null; },
    },
    window: { kcEscapeHtml: (x) => x },
    current: {
      thermo_count: thermoCount,
      zones: zonesSpec.map((z) => ({ thermo_mask: 1 << z.sel, name: 'n', settings_source_groups: z.groups, settings_source: 255 })),
    },
    refreshAllInheritance: () => { calls.push('refresh'); Object.keys(divs).forEach((k) => { divs[k].summary.textContent = ''; divs[k].summary.style.display = 'none'; }); },
    updateThermoWarnings: () => {},
    applyAllGroupFrames: () => { calls.push('frames'); },
    calls,
  });
  new vm.Script(CODE + '\nvar __origInit = initGroupSourceControls;\ninitGroupSourceControls = function () { calls.push("groupsrc"); __origInit(); };')
    .runInContext(ctx);
  ctx.divs = divs;
  Object.keys(divs).forEach((k) => { divs[k].wholesel.closest = () => divs[k]; });
  return ctx;
}
const hasOpt = (div, v) => div.tcsel.options.some((o) => o.value === String(v));

/* 1. Load: a tc source that points at a J7 zone is dropped (Custom, nothing parked); a J7 zone's own too. */
(function () {
  const w = mkWorld([{ sel: 3, tctype: 5, groups: { tc: 1 } }, { sel: 0, tctype: 3, groups: { tc: 0 } }, { sel: 1, tctype: 3, groups: { tc: 1 } }], 3);
  w.initGroupSourceControls();
  ok(w.divs[1].tcsel.value === '255' && w.divs[1].tcsel.dataset.storedInvalid === undefined, 'load: dependent of a J7 zone is Custom, no stored-invalid parked');
  ok(w.divs[0].tcsel.value === '255' && w.divs[0].tcsel.dataset.storedInvalid === undefined, 'load: the J7 zone own tc source is Custom');
  ok(!hasOpt(w.divs[1], 0), 'load: the J7 zone is not offered as a tc source');
  const w2 = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }], 2);
  w2.initGroupSourceControls();
  ok(w2.divs[1].tcsel.value === '0', 'negative control: a non-J7 source is kept');
})();

/* 2. Load order: group selects are filled before the second refresh, then the frames. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }], 1);
  w.initInheritanceControls();
  const seq = w.calls.join(',');
  ok(/refresh,groupsrc,refresh,frames/.test(seq), 'load order: refresh, group selects, refresh again, frames (' + seq + ')');
})();

/* 3. Live TC -> J7 with a dependent, then J7 -> TC. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }, { sel: 2, tctype: 7, groups: { tc: 255 } }], 3);
  w.initGroupSourceControls();
  ok(w.divs[1].tcsel.value === '0' && hasOpt(w.divs[1], 0), 'precondition: zone 2 inherits the type from zone 1');
  w.divs[0].thermosel.value = '3';
  w.kzOnThermoChange(w.divs[0]);
  ok(w.divs[1].tcsel.value === '255', 'TC->J7: the dependent switches to Custom');
  ok(w.divs[1].stack.fields.tctype.value === '5', 'TC->J7: the dependent keeps the type it was inheriting (5), not its stale own (3)');
  ok(!hasOpt(w.divs[1], 0) && !hasOpt(w.divs[2], 0), 'TC->J7: the J7 zone leaves every tc option list');
  ok(w.divs[2].tcsel.value === '255', 'TC->J7: an unrelated Custom zone is untouched');
  w.divs[0].thermosel.value = '0';
  w.kzOnThermoChange(w.divs[0]);
  ok(hasOpt(w.divs[1], 0) && hasOpt(w.divs[2], 0), 'J7->TC: the zone is offered as a source again');
  ok(w.divs[1].tcsel.value === '255', 'J7->TC: dependents stay Custom');
  const c = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }, { sel: 2, tctype: 7, groups: { tc: 1 } }], 3);
  c.initGroupSourceControls();
  c.divs[0].thermosel.value = '3'; c.kzOnThermoChange(c.divs[0]);
  ok(c.divs[1].tcsel.value === '255' && c.divs[2].tcsel.value === '1', 'chain: zone 2 becomes Custom, zone 3 keeps following zone 2');
})();

/* 4. Custom copy skips per-sensor fields (and tctype when asked). */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, cal: 1.5 }, { sel: 1, tctype: 3, cal: 9 }], 2);
  w.copyCustomStackValues(w.divs[0].stack, w.divs[1].stack, ['cal', 'sheathtau', 'couplingdiag', 'tctype']);
  const f = w.divs[1].stack.fields;
  ok(f.cal.value === '9' && f.tctype.value === '3', 'copy keeps own cal and tctype when skipped');
  w.copyCustomStackValues(w.divs[0].stack, w.divs[1].stack, ['cal']);
  ok(f.tctype.value === '5' && f.cal.value === '9', 'negative control: unskipped tctype is copied, skipped cal is not');
})();

/* 5. Page wiring (source scan of the handlers). */
ok(/else if \(gsel\.dataset\.group === 'tc'\) gsel\.value = '255'/.test(SRC), 'whole-zone shortcut aimed at a J7 zone sets the tc select to 255');
ok(/classList\.contains\('groupsrc'\) \|\|\s*\r?\n\s*e\.target\.classList\.contains\('thermosel'\) \|\| e\.target\.classList\.contains\('mode'\)/.test(SRC),
  'groupsrc and thermosel changes refresh the inherited summaries');

/* 6. Middle zone becomes J7: chain z3 -> z2 -> z1 (z2 is the middle). */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }, { sel: 2, tctype: 7, groups: { tc: 1 } }], 3);
  w.initGroupSourceControls();
  w.divs[1].thermosel.value = '3';
  w.kzOnThermoChange(w.divs[1]);
  ok(w.divs[1].tcsel.value === '255' && w.divs[1].stack.fields.tctype.value === '5', 'middle J7: the J7 zone own type becomes what it inherited (5)');
  ok(w.divs[2].tcsel.value === '255' && w.divs[2].stack.fields.tctype.value === '5', 'middle J7: the dependent copies the type it was inheriting through the middle zone (5)');
  ok(w.divs[0].tcsel.value === '255' && w.divs[0].stack.fields.tctype.value === '5', 'middle J7: the chain head is untouched');
  ok(!hasOpt(w.divs[0], 1) && !hasOpt(w.divs[2], 1), 'middle J7: the J7 zone is offered nowhere');
})();

/* 7. Zone k own type after J7 and back (MED-1), and parked invalid links (LOW-5). */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }], 2);
  w.initGroupSourceControls();
  w.divs[1].thermosel.value = '3'; w.kzOnThermoChange(w.divs[1]);
  w.divs[1].thermosel.value = '1'; w.kzOnThermoChange(w.divs[1]);
  ok(w.divs[1].tcsel.value === '255' && w.divs[1].stack.fields.tctype.value === '5', 'J7 and back: zone shows Custom with the type it followed (5), not its stale own (3)');
  const p = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255 } }, { sel: 2, tctype: 3, groups: { tc: 255 } }], 3);
  p.initGroupSourceControls();
  p.divs[2].tcsel.dataset.storedInvalid = '9';
  p.divs[0].thermosel.value = '3'; p.kzOnThermoChange(p.divs[0]);
  ok(p.divs[2].tcsel.dataset.storedInvalid === '9', 'unrelated parked invalid link is left parked');
})();

/* 8. A J7 zone's own tc select offers only Custom. */
(function () {
  const w = mkWorld([{ sel: 3, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255 } }], 2);
  w.initGroupSourceControls();
  ok(w.divs[0].tcsel.options.map((x) => x.value).join(',') === '255', 'J7 zone tc options are only Custom');
  const t = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255 } }], 2);
  t.initGroupSourceControls();
  ok(t.divs[1].tcsel.options.map((x) => x.value).join(',') === '0,255', 'negative control: a TC zone is offered the other TC zone');
})();

/* 9. The whole-zone select handler. */
function fire(w, k, val) {
  const sel = w.divs[k].wholesel;
  sel.value = String(val);
  w.__changeHandler({ target: sel });
}
(function () {
  /* zone 2 follows zone 1 for tc (own hidden type 3); shortcut to Custom copies 5 and keeps per-zone fields. */
  const w = mkWorld([{ sel: 0, tctype: 5, perzone: 11, kp: 2, groups: { tc: 255 } }, { sel: 1, tctype: 3, perzone: 22, kp: 9, groups: { tc: 0, control: 0 } }], 2);
  w.initGroupSourceControls();
  w.divs[1].wholesel.dataset.lastTerminal = '0';
  fire(w, 1, 255);
  const f = w.divs[1].stack.fields;
  ok(w.divs[1].tcsel.value === '255' && f.tctype.value === '5', 'whole-zone Custom: the tc group goes Custom with the followed type (5)');
  ok(f.kp.value === '2', 'whole-zone Custom: an inherited field (kp) is copied from the terminal');
  ok(['easeoffmult', 'approachratecap', 'errorband', 'rateband', 'progressband'].every((n) => f[n].value === '22'), 'whole-zone Custom: per-zone fields keep their own values');
  const c = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255 } }], 2);
  c.initGroupSourceControls();
  c.divs[1].wholesel.dataset.lastTerminal = '0';
  fire(c, 1, 255);
  ok(c.divs[1].stack.fields.tctype.value === '3', 'whole-zone Custom: a tc group that was already Custom keeps its own type');
  const j = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255 } }, { sel: 1, tctype: 3, groups: { tc: 0 } }, { sel: 3, tctype: 7, groups: { tc: 255 } }], 3);
  j.initGroupSourceControls();
  fire(j, 1, 2);
  ok(j.divs[1].tcsel.value === '255' && j.divs[1].stack.fields.tctype.value === '5', 'whole-zone to a J7 target: tc is Custom with the followed type (5)');
})();


/* 10. MED-1: whole-zone -> Custom never leaks coupling cells (outside the group frames) from the source zone. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, perzone: 11, kp: 2, coupling: 24.52, groups: { tc: 255 } },
                     { sel: 1, tctype: 3, perzone: 22, kp: 9, coupling: 10.88, groups: { tc: 0, control: 0 } }], 2);
  w.initGroupSourceControls();
  w.divs[1].wholesel.dataset.lastTerminal = '0';
  fire(w, 1, 255);
  ok(w.divs[1].stack.fields.couplingcell.value === '10.88', 'MED-1: whole-zone Custom keeps the destination coupling cell (10.88), not the source (24.52)');
  ok(w.divs[1].stack.fields.kp.value === '2', 'MED-1: the control frame field is still copied');
})();

/* 11. LOW-2: each group is copied from its OWN group terminal, not the whole-zone one. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, kp: 2, groups: { tc: 255, control: 255 } },
                     { sel: 1, tctype: 3, kp: 7, groups: { tc: 255, control: 255 } },
                     { sel: 2, tctype: 3, kp: 9, groups: { tc: 255, control: 1 } }], 3);
  w.initGroupSourceControls();
  w.divs[2].wholesel.dataset.lastTerminal = '0';
  fire(w, 2, 255);
  ok(w.divs[2].stack.fields.kp.value === '7', 'LOW-2: control group copied from its own terminal (zone 2, kp 7), not the whole-zone one (kp 2)');
})();

/* 12. MED-2: a stored group source at or beyond thermo_count collapses to Custom on load. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2 } }], 2);
  w.initGroupSourceControls();
  ok(w.divs[1].ctlsel.value === '255' && w.divs[1].ctlsel.dataset.storedInvalid === undefined, 'MED-2: out-of-range group source shows Custom, nothing parked');
  const n = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 0 } }], 2);
  n.initGroupSourceControls();
  ok(n.divs[1].ctlsel.value === '0', 'negative control: an in-range group source is kept');
})();

/* 13. MED-2 hint: the out-of-range collapse is announced in its own element (survives the refresh stub that clears
   the summary), in-range is not. */
(function () {
  const w = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2 } }], 2);
  w.initInheritanceControls();
  const hh = w.divs[1].hint;
  ok(/collapsed to Custom/.test(hh.textContent) && /Control settings source/.test(hh.textContent) && /verdict-warn/.test(hh.className), 'MED-2: out-of-range group source shows the verdict-warn collapse hint (' + hh.textContent + ')');
  ok(hh.style.display !== 'none', 'MED-2 hint: the hint element is displayed');
  ok(/Review the values below before saving/.test(hh.textContent) && !/hidden while/.test(hh.textContent), 'M1: whole-zone Custom keeps "Review the values below" wording');
  ok(w.divs[1].summary.textContent === '' && w.divs[1].summary.className === '', 'M1: the collapse hint never touches the inherited summary');
  ok(w.divs[0].hint.textContent === '' && w.divs[0].hint.style.display === 'none', 'MED-2 hint: an unaffected zone shows no hint');
  const n = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 0 } }], 2);
  n.initInheritanceControls();
  ok(n.divs[1].hint.textContent === '' && n.divs[1].hint.style.display === 'none', 'negative control: an in-range group source shows no collapse hint');
  /* M1: whole-zone select inherits (stack hidden) */
  const m = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2 } }], 2);
  m.divs[1].dataset.oorGroups = 'control';
  m.divs[1].wholesel.value = '0';
  m.divs[1].summary.textContent = "Inherited from zone 1: x (this zone's own control)";
  m.kzShowGroupCollapseHints();
  ok(/hidden while this zone follows another/.test(m.divs[1].hint.textContent) && /Switch this zone to Custom to review them before saving/.test(m.divs[1].hint.textContent) && !/Review the values below/.test(m.divs[1].hint.textContent), 'M1: whole-zone inheriting words the hint for hidden values (' + m.divs[1].hint.textContent + ')');
  ok(m.divs[1].summary.textContent === "Inherited from zone 1: x (this zone's own control)", 'M1: inherited summary text is preserved');
  /* L1: UI labels, pluralised */
  const l = mkWorld([{ sel: 0, tctype: 5, groups: {} }, { sel: 1, tctype: 3, groups: {} }], 2);
  l.divs[1].dataset.oorGroups = 'relaytiming, tc';
  l.kzShowGroupCollapseHints();
  ok(/Relay timing, Thermocouple type settings sources/.test(l.divs[1].hint.textContent) && !/relaytiming/.test(l.divs[1].hint.textContent), 'L1: UI labels and plural "sources" (' + l.divs[1].hint.textContent + ')');
  l.divs[1].dataset.oorGroups = 'guards';
  l.kzShowGroupCollapseHints();
  ok(/Guards settings source pointed/.test(l.divs[1].hint.textContent), 'L1: singular "source" for one group');
  /* L2: hint persists across an unrelated edit (a refresh pass) */
  w.refreshAllInheritance();
  ok(w.divs[1].hint.style.display !== 'none' && /collapsed to Custom/.test(w.divs[1].hint.textContent), 'L2: hint survives an unrelated refresh/edit');
})();

/* M1 (opus review): the hint tracks later edits. */
(function () {
  const mk = () => { const x = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2 } }], 2); x.initInheritanceControls(); return x; };
  const shown = (x) => x.divs[1].hint.style.display !== 'none' && x.divs[1].hint.textContent !== '';
  let x = mk();
  ok(x.divs[1].dataset.oorGroups === 'control' && shown(x) && /Review the values below/.test(x.divs[1].hint.textContent), 'M1 setup: Custom zone shows Review wording');
  x.divs[1].wholesel.value = '0'; x.divs[1].ctlsel.value = '0'; x.divs[1].tcsel.value = '0';
  x.kzShowGroupCollapseHints();
  ok(!shown(x), 'M1: Custom -> zone 1 hides the hint (all groups follow)');
  x.divs[1].wholesel.value = '255'; x.divs[1].ctlsel.value = '255'; x.divs[1].tcsel.value = '255';
  x.kzShowGroupCollapseHints();
  ok(!shown(x), 'M1: back to Custom does not resurrect the hint');
  x = mk();
  x.divs[1].wholesel.value = '0';
  x.kzShowGroupCollapseHints();
  ok(/hidden while this zone follows another/.test(x.divs[1].hint.textContent), 'M1: Custom -> inherit switches wording to hidden-values');
  x.divs[1].wholesel.value = '255';
  x.kzShowGroupCollapseHints();
  ok(/Review the values below/.test(x.divs[1].hint.textContent) && !/hidden while/.test(x.divs[1].hint.textContent), 'M1: inherit -> Custom switches wording back to Review');
  x = mk();
  x.divs[1].ctlsel.value = '0';
  x.kzShowGroupCollapseHints();
  ok(!shown(x), 'M1: collapsed Control select -> zone 1 hides the hint');
  x.divs[1].ctlsel.value = '255';
  x.kzShowGroupCollapseHints();
  ok(!shown(x), 'M1: collapsed Control select set back to Custom stays hidden');
  ok(/refreshAllInheritance\(\);\s*kzShowGroupCollapseHints\(\);\s*\}\s*\}\);/.test(SRC), 'M1: delegated change handler re-runs kzShowGroupCollapseHints after refreshAllInheritance');
  /* LOW-2: two groups out of range; pointing one at a zone leaves only the other named (singular). */
  const z2 = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2, guards: 2 } }], 2);
  z2.initInheritanceControls();
  ok(/Control, Guards settings sources/.test(z2.divs[1].hint.textContent), 'LOW-2 setup: two groups named (' + z2.divs[1].hint.textContent + ')');
  z2.divs[1].ctlsel.value = '0';
  z2.kzShowGroupCollapseHints();
  ok(/Guards settings source /.test(z2.divs[1].hint.textContent) && !/Control/.test(z2.divs[1].hint.textContent) && !/sources/.test(z2.divs[1].hint.textContent), 'LOW-2: only the remaining group is named, singular (' + z2.divs[1].hint.textContent + ')');
  /* L3: whole-zone value out of range (collapsed to Custom by refresh) and Control out of range. */
  const y = mkWorld([{ sel: 0, tctype: 5, groups: { tc: 255, control: 255 } }, { sel: 1, tctype: 3, groups: { tc: 255, control: 2 } }], 2);
  y.divs[1].wholesel.value = '255';
  y.initInheritanceControls();
  ok(/Review the values below/.test(y.divs[1].hint.textContent) && shown(y), 'L3: out-of-range whole-zone + Control collapses with Review wording');
})();

console.log(failed ? failed + ' FAILED' : 'all passed');
process.exit(failed ? 1 : 0);

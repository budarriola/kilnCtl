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

const CODE = [
  LINES.find((l) => l.indexOf('var SRC_GROUPS = [') === 0),
  extract('function zoneDiv(k) {'), extract('function kzThermoMaskOf(div) {'), extract('function kzZoneIsJ7(k) {'),
  extract('function kzTcBlockedByJ7(k) {'), extract('function settingsSourceOptionsHtml(i, thermoCount, zones, group) {'),
  extract('function groupSettingsSourceOf(k, group) {'), extract('function resolveGroupTerminal(k, group, thermoCount) {'),
  extract('function initGroupSourceControls() {'), extract('function kzOnThermoChange(div) {'),
  extract('function copyCustomStackValues(srcStack, dstStack, skipClasses) {'),
  extract('function initInheritanceControls() {'),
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
    };
    Object.keys(fields).forEach((n) => { fields[n].className = n; });
    const tcsel = mkSelect(255);
    const stack = {
      fields,
      querySelector: (q) => fields[q.slice(1)] || null,
      querySelectorAll: () => Object.keys(fields).map((n) => fields[n]),
    };
    divs[k] = {
      dataset: { index: String(k) }, thermosel: { value: String(z.sel) }, tcsel, stack,
      querySelector(q) {
        if (q === '.thermosel') return this.thermosel;
        if (q === '.groupsrc[data-group="tc"]') return tcsel;
        if (q === '.customStack') return stack;
        if (q === '.customStack .tctype') return fields.tctype;
        if (q === '.settingssrc') return mkSelect(255);
        return null;
      },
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
    refreshAllInheritance: () => { calls.push('refresh'); },
    applyAllGroupFrames: () => { calls.push('frames'); },
    calls,
  });
  new vm.Script(CODE + '\nvar __origInit = initGroupSourceControls;\ninitGroupSourceControls = function () { calls.push("groupsrc"); __origInit(); };')
    .runInContext(ctx);
  ctx.divs = divs;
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
ok(/qTcBlocked \|\| qTcTerm !== parseInt\(fromTerminal, 10\)\) skipCls\.push\('tctype'\)/.test(SRC) &&
   /var skipCls = \['cal', 'sheathtau', 'couplingdiag'\]/.test(SRC), 'whole-zone Custom copy skips per-sensor fields and conditionally tctype');
ok(/else if \(gsel\.dataset\.group === 'tc'\) gsel\.value = '255'/.test(SRC), 'whole-zone shortcut aimed at a J7 zone sets the tc select to 255');
ok(/classList\.contains\('groupsrc'\) \|\|\s*\r?\n\s*e\.target\.classList\.contains\('thermosel'\) \|\| e\.target\.classList\.contains\('mode'\)/.test(SRC),
  'groupsrc and thermosel changes refresh the inherited summaries');

console.log(failed ? failed + ' FAILED' : 'all passed');
process.exit(failed ? 1 : 0);

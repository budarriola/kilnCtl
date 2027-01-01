/* WEBUNIT-2: the thermocouple type lists of zones_page.html and setup_wizard_page.html show their range and notes in the
 * chosen unit (the table keeps Celsius). Runs the REAL table and helpers of both pages with kcUnit in F and in C.
 * Run: node firmware/KilnFW/App/test/test_tc_type_units.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const { makeKcUnit } = require('./_kcunit_real.js');

let failed = 0;
function ok(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

for (const page of ['zones_page.html', 'setup_wizard_page.html']) {
  const src = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), page), 'utf8').replace(/\r/g, '');
  const i = src.indexOf('var TC_TYPES = [');
  const j = src.indexOf('function tcNoteText');
  const k = src.indexOf('\n}\n', j) + 3;
  ok(i > 0 && j > i && k > j, page + ': table and helpers found');
  const chunk = src.slice(i, k);
  for (const unit of ['f', 'c']) {
    const ctx = { window: { kcUnit: makeKcUnit(unit) } };
    vm.createContext(ctx);
    vm.runInContext(chunk + '\nthis.T = TC_TYPES; this.rt = tcRangeText; this.nt = tcNoteText;', ctx);
    const b = ctx.T[0], t = ctx.T[7];
    const rb = ctx.rt(b), nb = ctx.nt(b).replace('about ', '~'), rt = ctx.rt(t), nj = ctx.nt(ctx.T[2]).replace('about ', '~');
    if (unit === 'f') {
      ok(/^32 to 3308\s*°F$/.test(rb), page + ' F: Type B range 0..1820 C reads 32 to 3308 F (' + rb + ')');
      ok(nb.indexOf('~122°F') !== -1 && nb.indexOf('°C') === -1, page + ' F: the note "~50 C" reads ~122 F (' + nb + ')');
      ok(/^-328 to 662\s*°F$/.test(rt), page + ' F: Type T range -200..350 C reads -328 to 662 F (' + rt + ')');
      ok(nj.indexOf('~932°F') !== -1, page + ' F: "~500 C" reads ~932 F (' + nj + ')');
    } else {
      ok(/^0 to 1820\s*°C$/.test(rb) && nb.indexOf('~50°C') !== -1 && nj.indexOf('~500°C') !== -1, page + ' C: as before (' + rb + ' / ' + nb + ')');
    }
    /* WEBUNIT-2 review: the page draws the list in C before /api/status answers; when the unit arrives the drawn options follow. */
    {
      const m = src.indexOf('window.addEventListener(\'kcunitchange\', tcRefreshUnits);', j);
      const o0 = src.indexOf('function tcTypeOptionsHtml');
      const o1 = src.indexOf('\n}\n', o0) + 3;
      ok(m > 0 && o0 > 0, page + ': the lists listen for the unit');
      if (m > 0 && o0 > 0) {
        const handlers = [], opts = [];
        const live = { window: { kcUnit: makeKcUnit('c'), addEventListener: (n, f) => { if (n === 'kcunitchange') handlers.push(f); } },
          document: { querySelectorAll: (q) => (q === 'option[data-tc]' ? opts : []) } };
        vm.createContext(live);
        vm.runInContext(src.slice(i, src.indexOf('\n', m) + 1) + src.slice(o0, o1) + '\nthis.html = tcTypeOptionsHtml(3);', live);
        const re = /<option value="(\d+)"( selected)? data-tc="(\d+)">([^<]*)<\/option>/g;
        let q; while ((q = re.exec(live.html)) !== null) { const code = q[3]; opts.push({ textContent: q[4], sel: !!q[2], getAttribute: (a) => (a === 'data-tc' ? code : null) }); }
        ok(opts.length === 8 && opts[3].sel && /1372\s*°C/.test(opts[3].textContent), page + ': eight options drawn in C, Type K chosen');
        live.window.kcUnit = makeKcUnit(unit);
        handlers.forEach((f) => f());
        /* ruling 3: the wizard reads the shared range table, where type K ends at 1372 C */
        const want = unit === 'f' ? /^Type K \(-328 to 2501\.6\s*°F\)/ : /^Type K \(-200 to 1372\s*°C\)/;
        ok(opts.length === 8 && want.test(opts[3].textContent) && opts.every((x) => (x.textContent.indexOf('°C') === -1) === (unit === 'f')),
          page + ' ' + unit + ': the drawn options follow the unit that arrives later (' + (opts[3] || {}).textContent + ')');
      }
    }
    ok(rb.indexOf('{') === -1 && nb.indexOf('{') === -1, page + ' ' + unit + ': no placeholder left in the text');
  }
}
{
  const z = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'zones_page.html'), 'utf8').replace(/\r/g, '');
  const a = z.indexOf('function renderSafetyTcType');
  const body = z.slice(a, z.indexOf('\n}\n', a));
  ok(a > 0 && body.indexOf('data-tc="') !== -1 && body.indexOf('tcOptionText(x)') !== -1, 'zones_page.html: the safety thermocouple list is refreshed too');
}
if (failed) { console.log(failed + ' FAILED'); process.exit(1); }
console.log('all passed');

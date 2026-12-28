/* Node-only test for main_page.html's holdHeatEndNoticeHtml (ARRGATE M2/M3: the told hold length, and one true reason). Run: node firmware/KilnFW/App/test/test_hold_heat_end_notice.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r/g, '');
const a = SRC.indexOf('function holdHeatEndNoticeHtml(st) {');
if (a < 0) throw new Error('holdHeatEndNoticeHtml not found');
const ctx = { window: { kcDur: (sec) => Math.round(sec / 60) + ' min' }, zoneName: (i) => ['Bot', 'Mid', 'Top'][i] };
vm.createContext(ctx);
vm.runInContext(SRC.slice(a, SRC.indexOf('\n}\n', a) + 2), ctx);
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
const f = ctx.holdHeatEndNoticeHtml;
const st = (state, s, fs) => ({ state, finish_short: fs, weak_release: { hold_heat_end_s: s } });
check(f(st('done', 600, false)).indexOf('Peak hold ended after 10 min: the planned heat-work was reached.') >= 0, 'a hold that ended on heat work tells its length and the reason');
check(f(st('done', 600, true)).indexOf('although a zone was behind.') >= 0 && f(st('done', 600, true)).indexOf('planned heat-work was reached.') < 0 && f(st('done', 600, true)).indexOf('other zone') < 0, 'with a zone behind the line does not claim the planned heat work was reached, and does not talk of "the other zones"');
const named = (m) => ({ state: 'done', finish_short: true, finish_short_zones: m, weak_release: { hold_heat_end_s: 600 } });
check(f(named(2)).indexOf('Peak hold ended after 10 min although Mid was behind.') >= 0 && f(named(5)).indexOf('although Bot and Top were behind.') >= 0, 'the zone that is behind is named (L4): true with two zones and with a lost thermocouple');
check(f(st('done', 1, false)).indexOf('after less than a minute:') >= 0 && f(st('done', 59, false)).indexOf('after less than a minute:') >= 0 && f(st('done', 60, false)).indexOf('after 1 min:') >= 0, 'a hold under a minute is not told as 1 min (L2)');
const nl = f(st('done', 65535, false));
check(nl.indexOf('Peak hold ended:') >= 0 && nl.indexOf('after') < 0 && nl.indexOf('1092') < 0, 'an end before the median zone arrived tells no length');
check(f(st('idle', 600, false)) === '' && f(st('done', 0, false)) === '' && f({ state: 'done' }) === '', 'nothing when idle, with no heat-work end, or on older firmware');
process.exit(failed ? 1 : 0);

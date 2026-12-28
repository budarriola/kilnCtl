/* Node-only test for main_page.html's bootFinishShortNoticeHtml (FSNOTICE-REBOOT: the finished-short line after a reboot).
 * Extracts the real function source and runs it in a vm context. Run: node firmware/KilnFW/App/test/test_boot_finish_short.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r/g, '');
const a = SRC.indexOf('function bootFinishShortNoticeHtml(st) {');
if (a < 0) throw new Error('bootFinishShortNoticeHtml not found');
const ctx = {};
vm.createContext(ctx);
vm.runInContext(SRC.slice(a, SRC.indexOf('\n}\n', a) + 2), ctx);
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
const f = ctx.bootFinishShortNoticeHtml;
const st = (state, reason, mask) => ({ state: state, weak_release: { zone: -1, mask: 0, reason: 'none', boot_fs: reason === undefined ? undefined : { reason: reason, mask: mask || 0 } } });
check(f(st('idle', 'none')).indexOf('The last firing finished short: a zone did not reach its target.') >= 0, 'a plain target miss after a reboot says finished short');
check(f(st('idle', 'plateau_end', 3)).indexOf('every zone') >= 0 && f(st('idle', 'plateau_end', 2)).indexOf('every zone') < 0 && f(st('idle', 'plateau_end', 2)).indexOf('The kiln stopped getting hotter at full power: check the elements, the relay and the thermocouple.') >= 0, 'a plateau end on several zones says every zone; on one zone it does not');
check(f(st('idle', 'drift_end', 1)).indexOf('ended early') >= 0 && f(st('idle', 'j7_end', 1)).indexOf('ended early') >= 0, 'drift and J7 ends say ended early');
check(f(st('idle', 'heatwork_end', 1)).indexOf('heat work of its cone') >= 0 && f(st('idle', 'heatwork_end', 1)).indexOf('Check the elements') < 0, 'a heat-work end says the cone was reached, no element advice');
check(/enough heat work/.test(f(st('idle', 'overfire_end', 1))) && /too slowly to finish within a day/.test(f(st('idle', 'slow_end', 1))) && ['overfire_end', 'slow_end'].every((r) => !/elements/.test(f(st('idle', r, 1))) && /thermocouple that reads low/.test(f(st('idle', r, 1)))), 'LEADBACK: the over-fire and slow ends have their own words, no element advice');
check(['none', 'equal_miss', 'backstop', 'cap', 'drift_end', 'j7_end', 'plateau_end', 'heatwork_end', 'overfire_end', 'slow_end', 'other'].every((r) => f(st('idle', r, 3)) && !/heat is off/i.test(f(st('idle', r, 3)))), 'no text says that heat is off: a relay may be on again');
check(f(st('idle', 'other', 1)).indexOf('ended early') >= 0 && f(st('idle', 'other', 1)).indexOf('did not reach') < 0, 'a reason the page does not know says the plain ended-early line');
check(f(st('idle', 'backstop', 0)).indexOf('every zone already had the heat work') >= 0 && f(st('idle', 'backstop', 4)).indexOf('did not reach') >= 0, 'HOLDCAP: after a reboot a lead-cap end with no zone short says the heat work was there');
check(f(st('idle', 'drift_end', 1)).indexOf('not a fault') >= 0, 'it says it is not a fault');
check(f(st('running', 'none')) === '' && f(st('done', 'none')) === '' && f(st('faulted', 'none')) === '', 'only while idle (the live notices cover done)');
check(f(st('idle')) === '' && f({ state: 'idle' }) === '' && f(null) === '', 'no boot_fs, older firmware, no status: nothing');
check(!/\d/.test(f(st('idle', 'none')).replace(/<[^>]*>/g, '')), 'no temperature in the text (a reboot keeps none)');
check(['leadCapEndNoticeHtml', 'leadbackDeferNoticeHtml'].every((n) => SRC.indexOf('  html += ' + n + '(st);') >= 0 && SRC.indexOf('\nfunction ' + n + '(st) {') >= 0), 'the status card shows the live lead-end line and the deferral line (a merge can drop a call or a function without a conflict)');
/* The real renderExec on an idle board: the card is empty but for this line (it returned before the line was added once, so the web page never showed it). */
const r0 = SRC.indexOf('function renderExec(st) {');
const els = { execCard: { innerHTML: 'x' }, runPicker: { style: {} } };
Object.assign(ctx, { document: { getElementById: (id) => els[id] }, renderWitnessIcon: () => {}, runCardRender: () => {} });
vm.runInContext('var lastExecStData, rcCtMask, rcCtMeans, rcTcdN, rcTcdS, rcTcdF, rcCtNone, rcCtSilent, rcTcStep, rcTcNoise;' + SRC.slice(r0, SRC.indexOf('\n}\n', r0) + 2), ctx);
ctx.renderExec(st('idle', 'overfire_end', 1));
check(els.execCard.innerHTML.indexOf('The last firing finished short') >= 0 && els.runPicker.style.display === '', 'renderExec, idle after a reboot: the line is on the page and the profile picker stays');
ctx.renderExec(st('idle'));
check(els.execCard.innerHTML === '', 'renderExec, idle without the key: the card is empty');
if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');

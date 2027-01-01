/* Node-only test for main_page.html's leadEndNoticeHtml (weaktop: the heating ended because a zone could not keep up).
 * Extracts the real function source and runs it in a vm context. Run: node firmware/KilnFW/App/test/test_lead_end_notice.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const SRC = fs.readFileSync(resolveDriverFile(resolveDriversDir(__dirname), 'main_page.html'), 'utf8').replace(/\r/g, '');
const a = SRC.indexOf('function leadEndNoticeHtml(st) {');
if (a < 0) throw new Error('leadEndNoticeHtml not found');
const b = SRC.indexOf('\n}\n', a) + 2;
const ctx = { stallDeadZoneNotice: () => '', zoneName: (i) => ['Bot', 'Mid', 'Top'][i] || ('Zone ' + i), window: { kcUnit: { fmt: (v, d, k) => v.toFixed(d) + (k === 'delta' ? ' C' : ' C abs') } } };
vm.createContext(ctx);
vm.runInContext(SRC.slice(a, b), ctx);
const ac = SRC.indexOf('function capReleaseNoticeHtml(st, w) {');
if (ac < 0) throw new Error('capReleaseNoticeHtml not found');
ctx.window.kcDur = (sec) => Math.round(sec / 60) + ' min';
vm.runInContext(SRC.slice(ac, SRC.indexOf('\n}\n', ac) + 2), ctx);
const a2 = SRC.indexOf('function leadBackoffNoticeHtml(st) {');
if (a2 < 0) throw new Error('leadBackoffNoticeHtml not found');
vm.runInContext(SRC.slice(a2, SRC.indexOf('\n}\n', a2) + 2), ctx);
let failed = 0;
function check(c, l) { console.log((c ? 'PASS: ' : 'FAIL: ') + l); if (!c) failed++; }
const f = ctx.leadEndNoticeHtml;
const w = (reason, mask, s) => ({ state: 'running', weak_release: { zone: 2, mask, reason, held_min: 10, e: 0.2, s } });
let h = f(w('equal_miss', 4, 0.36));
check(h.indexOf('Top could not keep up') >= 0 && h.indexOf('about 0.4 cones short') >= 0 && h.indexOf('not a fault') >= 0, 'equal miss names the zone and the shortfall in cones');
check(f(w('backstop', 4, 0.2)).indexOf('about 0.2 cones short') >= 0, 'lead cap shows the same notice');
check(f(w('backstop', 4, 12)).indexOf('far short') >= 0, 'a huge shortfall reads far short');
check(f(w('backstop', 6, -1)).indexOf('Mid, Top could not keep up') >= 0 && f(w('backstop', 6, -1)).indexOf(' short') < 0, 'two zones named; unknown shortfall omitted');
h = f(w('cap', 4, 0.3));
check(h.indexOf('Top') >= 0 && h.indexOf('without waiting for it') >= 0 && h.indexOf('not a fault') >= 0 && h.indexOf('cones short') < 0, 'a cap release names the zone and says the firing stopped waiting for it');
check(f(w('none', 0, 0)) === '', 'no release, no notice');
check(f(w('backstop', 0, 0)).indexOf('every zone already had the heat work') >= 0 && f(w('backstop', 5, 0)).indexOf('could not keep up') < 0, 'HOLDCAP: a lead-cap end with no zone short names no zone');
check(f({ state: 'idle', weak_release: { mask: 4, reason: 'equal_miss', s: 0.3 } }) === '', 'not shown while idle');
check(f({ state: 'done', weak_release: { mask: 4, reason: 'equal_miss', s: 0.3 } }) !== '', 'still shown when the firing is done');
check(f({ state: 'running' }) === '', 'older firmware without weak_release: nothing');
const a3 = SRC.indexOf('function driftEndNoticeHtml(st) {');
if (a3 < 0) throw new Error('driftEndNoticeHtml not found');
vm.runInContext(SRC.slice(a3, SRC.indexOf('\n}\n', a3) + 2), ctx);
const d = ctx.driftEndNoticeHtml;
const dw = (zone, state, reason) => ({ state: state || 'done', weak_release: { zone, mask: 2, reason: reason || 'drift_end', held_min: 0, e: -1, s: -1 } });
h = d(dw(2));
check(h.indexOf('Top stayed far below its setpoint with its element on full, so the firing was ended early.') >= 0 && h.indexOf('This is not counted as a fault, but the cause is not known') >= 0 &&
      h.indexOf('the ware can be over-fired, not under-fired.') >= 0 && h.indexOf('Check the ware or witness cones, and check the thermocouples (start with Top) before firing again.') >= 0 &&
      h.indexOf('Heat is off.') >= 0 && !/\d/.test(h.replace(/<[^>]*>/g, '').replace(/^\s*/, '')), 'finshort: the drift end names the zone, says it is not a fault, the cause is unknown, over-fire is possible, check cones and thermocouples, no numbers');
check(d(dw(2, 'faulted')) === '' && d(dw(2, 'running')) === '' && d(dw(2, 'idle')) === '', 'finshort: shown only when the run is done');
check(d(dw(2, 'done', 'cap')) === '' && d(dw(-1)) === '' && d({ state: 'done' }) === '', 'finshort: other reasons, no zone, or older firmware: nothing');
check(f(dw(2)) === '', 'finshort: the lead-end notice does not claim a drift end');
const am = SRC.indexOf('function targetMissNoticeHtml(st) {');
if (am < 0) throw new Error('targetMissNoticeHtml not found');
vm.runInContext(SRC.slice(am, SRC.indexOf('\n}\n', am) + 2), ctx);
const tm = (state, reason, fs) => ctx.targetMissNoticeHtml({ state: state, finish_short: fs, target_shortfall_c: 12.3, weak_release: { zone: -1, mask: 0, reason: reason } });
check(/At least one zone ended the firing about .*12.* below its target temperature\. The ware may be under-fired, but the longer firing can also have made up for it/.test(tm('done', 'none', true)) && SRC.indexOf('html += targetMissNoticeHtml(st);') > 0, 'a missed target without a release reason is told on the page');
const tz = ctx.targetMissNoticeHtml({ state: 'done', finish_short: true, finish_short_zones: 2, target_shortfall_c: 12.3, weak_release: { reason: 'none' } });
check(/^<div class="row kc-live-value">Mid ended the firing about .*12.* below its target temperature\./.test(tz) && tz.indexOf('At least') < 0, 'only one zone missed: the page names it');
check(/^<div class="row kc-live-value">Bot and Top had less heat-work than planned at the end of the firing\./.test(ctx.targetMissNoticeHtml({ state: 'done', finish_short: true, finish_short_zones: 5, target_shortfall_c: 0, weak_release: { reason: 'none' } })), 'two zones missed with no number: both named');
const ended = ctx.targetMissNoticeHtml({ state: 'done', finish_short: true, finish_short_zones: 2, target_shortfall_c: 12.3, weak_release: { reason: 'none', hold_heat_end_s: 600 } });
check(ended.indexOf('longer firing') < 0 && ended.indexOf('The ware in that zone is probably under-fired: check the witness cones') >= 0, 'the hold was ended early on heat work: the page does not say the longer firing made up for the zone (M2)');
check(ctx.targetMissNoticeHtml({ state: 'done', finish_short: true, finish_short_zones: 2, target_shortfall_c: 0, weak_release: { reason: 'none' } }).indexOf('did not reach') < 0, 'a zone short in cones but inside its band is not told it did not reach its temperature (L6)');
check(ctx.targetMissNoticeHtml({ state: 'done', finish_short: true, target_shortfall_c: 0, weak_release: { reason: 'none' } }).indexOf('A zone had less heat-work than planned at the end of the firing.') >= 0, 'no zone named and no number: the late-zone wording, not "did not reach" (L6)');
check(tm('done', 'plateau_end', true) === '' && tm('running', 'none', true) === '' && tm('done', 'none', undefined) === '', 'only a done firing with the flag and no other reason');
const a4 = SRC.indexOf('function j7EndNoticeHtml(st) {');
if (a4 < 0) throw new Error('j7EndNoticeHtml not found');
vm.runInContext(SRC.slice(a4, SRC.indexOf('\n}\n', a4) + 2), ctx);
const j = ctx.j7EndNoticeHtml;
const jw = (state, reason, e, s) => ({ state: state, weak_release: { zone: 0, mask: 0, reason: reason, held_min: 0, e: e, s: s } });
h = j(jw('done', 'j7_end', 1043.4, 1038.2));
check(h.indexOf('The kiln stopped climbing at 1043 C abs with the heater at full power.') >= 0 && h.indexOf('The safety thermocouple agrees (1038 C abs), so the firing ended as finished short instead of a fault.') >= 0 &&
      h.indexOf('The ware is probably under-fired. Check the elements.') >= 0, 'onezone1a: the j7_end notice names both temperatures in the user unit, says finished short, not a fault, under-fired, check the elements');
check(j(jw('faulted', 'j7_end', 1043, 1038)) === '' && j(jw('running', 'j7_end', 1043, 1038)) === '' && j(jw('done', 'drift_end', 1043, 1038)) === '' && j(jw('done', 'cap', 1043, 1038)) === '', 'onezone1a: only a done firing with reason j7_end');
check(j(jw('done', 'j7_end', -1, 1038)) === '' && j(jw('done', 'j7_end', 1043, -1)) === '' && j({ state: 'done' }) === '', 'onezone1a: a missing temperature or older firmware shows nothing');
check(d(jw('done', 'j7_end', 1043, 1038)) === '' && f(jw('done', 'j7_end', 1043, 1038)) === '', 'onezone1a: the drift-end and lead-end notices do not claim a j7_end');
const a5 = SRC.indexOf('function plateauEndNoticeHtml(st) {');
if (a5 < 0) throw new Error('plateauEndNoticeHtml not found');
vm.runInContext(SRC.slice(a5, SRC.indexOf('\n}\n', a5) + 2), ctx);
const pe = ctx.plateauEndNoticeHtml;
const pw = (state, reason, zone, e) => ({ state: state, weak_release: { zone: zone, mask: 0, reason: reason, held_min: 0, e: e, s: -1 } });
h = pe(pw('done', 'plateau_end', 1, 1052.4));
check(h.indexOf('Mid could not climb further at 1052 C abs at full power') >= 0 && h.indexOf('finished short instead of a fault') >= 0 && h.indexOf('Heat is off.') >= 0 && h.indexOf('The kiln stopped getting hotter at full power: check the elements, the relay and the thermocouple.') >= 0 && h.indexOf('the ware can be over-fired') >= 0 && h.indexOf('check the thermocouples and the ware or witness cones') >= 0,
      'G4CLIMB: the plateau_end notice names the zone and the temperature, says it could not climb further at full power, finished short not a fault, check the elements, a low-reading thermocouple can over-fire');
check(h.indexOf('Low mains voltage or an open door or lid gives the same picture') >= 0 && h.indexOf('check the elements, the relay and the thermocouple. Low mains') >= 0, 'G4SAG L4: the plateau_end notice also names low mains and an open door or lid');
check(j(jw('done', 'j7_end', 1043.4, 1038.2)).indexOf('A thermocouple that reads low gives the same picture, so also check the thermocouples.') >= 0, 'G4SAG L4: the j7_end notice also names a thermocouple that reads low');
check(pe(pw('done', 'plateau_end', 1, -1)).indexOf('could not climb further at full power') >= 0, 'G4CLIMB: a missing temperature still shows the notice, without a temperature');
check(pe(pw('faulted', 'plateau_end', 1, 1052)) === '' && pe(pw('running', 'plateau_end', 1, 1052)) === '' && pe(pw('done', 'drift_end', 1, 1052)) === '' && pe(pw('done', 'plateau_end', -1, 1052)) === '' && pe({ state: 'done' }) === '',
      'G4CLIMB: only a done firing with reason plateau_end and a zone');
check(d(pw('done', 'plateau_end', 1, 1052)) === '' && j(pw('done', 'plateau_end', 1, 1052)) === '' && f(pw('done', 'plateau_end', 1, 1052)) === '', 'G4CLIMB: the other end notices do not claim a plateau_end');
// NOCTHOT M3: no current sensor tells which element is at fault (the release mask names several zones): no single zone is blamed, the elements of every zone are to be checked.
const pm = (mask) => ({ state: 'done', weak_release: { zone: 0, mask: mask, reason: 'plateau_end', held_min: 0, e: 1052.4, s: -1 } });
h = pe(pm(7));
check(h.indexOf('check the elements of every zone') >= 0 && h.indexOf('could not climb further') < 0 && h.indexOf('Heat is off.') >= 0 && h.indexOf('finished short instead of a fault') >= 0 && h.indexOf('1052 C abs') >= 0 && h.indexOf('check the thermocouples and the ware or witness cones') >= 0,
      'NOCTHOT M3: a plateau end whose mask names several zones says to check the elements of every zone, names no single zone as the one that could not climb');
check(pe(pm(1)).indexOf('could not climb further') >= 0 && pe(pm(1)).indexOf('every zone') < 0 && pe(pm(2)).indexOf('every zone') < 0 && pe(pm(0)).indexOf('every zone') < 0, 'NOCTHOT M3: one zone or no mask: the notice names the zone as before');
check(h.indexOf('Low mains voltage or an open door or lid gives the same picture') >= 0, 'G4WORN-STEEP: all zones fall together also when the supply is low: the notice of a kiln without current sensors names it too');
check(pe(pm(5)).indexOf('check the elements of every zone') >= 0, 'NOCTHOT M3: any mask with more than one bit counts (5 = zones 1 and 3)');
const a6 = SRC.indexOf('function heatworkEndNoticeHtml(st) {');
if (a6 < 0) throw new Error('heatworkEndNoticeHtml not found');
vm.runInContext(SRC.slice(a6, SRC.indexOf('\n}\n', a6) + 2), ctx);
const hw = ctx.heatworkEndNoticeHtml;
h = hw(pw('done', 'heatwork_end', 1, 1052.4));
check(h.indexOf('The kiln stopped climbing at 1052 C abs with the heaters at full power') >= 0 && h.indexOf('had already collected the heat work of its cone') >= 0 && h.indexOf('finished short instead of a fault') >= 0 && h.indexOf('Heat is off.') >= 0 &&
      h.indexOf('check the witness cones') >= 0 && h.indexOf('could not climb') < 0 && h.indexOf('Check the elements') < 0 && h.indexOf('too weak') < 0,
      'STALLEND: the heatwork_end notice says the cone heat work was reached and the peak was not; it does not say the kiln could not climb or send the user to the elements');
check(h.indexOf('or climbed only very slowly') >= 0 && h.indexOf('thermocouple that reads low') >= 0, 'G4SAG review 2: a kiln that still creeps ends here too, and a thermocouple that reads low gives the same picture');
check(hw(pw('done', 'heatwork_end', 1, -1)).indexOf('stopped climbing with the heaters') >= 0, 'STALLEND: a missing temperature still shows the notice, without a temperature');
check(hw(pw('faulted', 'heatwork_end', 1, 1052)) === '' && hw(pw('running', 'heatwork_end', 1, 1052)) === '' && hw(pw('done', 'plateau_end', 1, 1052)) === '' && hw(pw('done', 'heatwork_end', -1, 1052)) === '' && hw({ state: 'done' }) === '',
      'STALLEND: only a done firing with reason heatwork_end and a zone');
check(pe(pw('done', 'heatwork_end', 1, 1052)) === '' && d(pw('done', 'heatwork_end', 1, 1052)) === '' && j(pw('done', 'heatwork_end', 1, 1052)) === '' && f(pw('done', 'heatwork_end', 1, 1052)) === '', 'STALLEND: the other end notices do not claim a heatwork_end');
const aLc = SRC.indexOf('function leadCapEndNoticeHtml(st) {');
if (aLc < 0) throw new Error('leadCapEndNoticeHtml not found');
vm.runInContext(SRC.slice(aLc, SRC.indexOf('\n}\n', aLc) + 2), ctx);
const lc = ctx.leadCapEndNoticeHtml;
h = lc(pw('done', 'overfire_end', 1, 1052.4));
check(h.indexOf('one zone already had enough heat work') >= 0 && h.indexOf('waiting for Mid') >= 0 && h.indexOf('finished short instead of a fault') >= 0 && h.indexOf('Heat is off.') >= 0 && h.indexOf('could not climb') < 0 && h.indexOf('Check the elements') < 0,
      'LEADBACK M2: the 0.30 cone end says one zone had enough heat work, not that a zone could not climb, no elements');
h = lc(pw('done', 'slow_end', 2, 1052.4));
check(h.indexOf('climbs too slowly to finish within a day') >= 0 && h.indexOf('Top was the slowest zone') >= 0 && h.indexOf('Check the elements') < 0 && h.indexOf('could not climb further') < 0, 'LEADBACK M2: the 12 h end says the kiln is too slow for a day');
check(['overfire_end', 'slow_end'].every((r) => lc(pw('done', r, 1, 1052.4)).indexOf('thermocouple that reads low gives the same picture') >= 0), 'LEADBACK review 4: both ends say that a low-reading thermocouple looks the same');
check(lc(pw('faulted', 'slow_end', 1, 1052)) === '' && lc(pw('running', 'overfire_end', 1, 1052)) === '' && lc(pw('done', 'plateau_end', 1, 1052)) === '' && lc(pw('done', 'slow_end', -1, 1052)) === '' && lc({ state: 'done' }) === '', 'LEADBACK M2: only a done firing with these reasons and a zone');
check(pe(pw('done', 'slow_end', 1, 1052)) === '' && hw(pw('done', 'overfire_end', 1, 1052)) === '' && pe(pw('done', 'overfire_end', 1, 1052)) === '', 'LEADBACK M2: the plateau and heat-work notices do not claim the new reasons');
// GLAZEHOLD-G1: the hold after the peak was cut short: the notice names the zone, says it was cut short (finished short, not a fault, heat off), and what to check.
h = lc(pw('done', 'glaze_end', 1, 1052.4));
check(h.indexOf('The hold after the peak was cut short at 1052 C abs') >= 0 && h.indexOf('Mid could no longer hold the temperature at full power') >= 0 && h.indexOf('finished short instead of a fault') >= 0 && h.indexOf('Heat is off.') >= 0 &&
      h.indexOf('check the witness cones') >= 0 && h.indexOf('Check the heating elements and the relays (a stuck relay and a worn element look the same here) and the thermocouple of Mid') >= 0 && h.indexOf('could not climb') < 0,
      'GLAZEHOLD-G1: the glaze_end notice names the zone, says the hold after the peak was cut short and what to check');
check(lc(pw('faulted', 'glaze_end', 1, 1052)) === '' && lc(pw('running', 'glaze_end', 1, 1052)) === '' && lc(pw('done', 'glaze_end', -1, 1052)) === '' && pe(pw('done', 'glaze_end', 1, 1052)) === '' && hw(pw('done', 'glaze_end', 1, 1052)) === '',
      'GLAZEHOLD-G1: only a done firing with a zone; the plateau and heat-work notices do not claim it');
const g = ctx.leadBackoffNoticeHtml;
const bo = (own, mask, held) => ({ state: 'running', target_c: 1200, ramp_lock_held: held !== false, ramp_lock_lagging_mask: mask, zones: [{ zone: 0, own_setpoint_c: own, trim_applied_c: 0 }, { zone: 1, own_setpoint_c: 1200, trim_applied_c: 0 }, { zone: 2, own_setpoint_c: 1200, trim_applied_c: 0 }] });
h = g(bo(1190, 4));
check(h.indexOf('Bot is held at 1190') >= 0 && h.indexOf('while Top catches up') >= 0 && h.indexOf('not a fault') >= 0, 'a lowered setpoint says which zone is held back and why');
check(g(bo(1200, 4)) === '', 'no lowered setpoint, no notice');
check(g(bo(1190, 0)) === '', 'no lagging zone, no notice');
check(g(bo(1190, 4, false)) === '', 'ramp lock not held, no notice');
check(g({ state: 'idle', target_c: 1200, ramp_lock_held: true, ramp_lock_lagging_mask: 4, zones: [{ zone: 0, own_setpoint_c: 1190 }] }) === '', 'not shown while idle');
const tr = bo(1206, 4); tr.zones[0].trim_applied_c = 6;
check(g(tr) === '', 'a witness trim alone (setpoint = target + trim) is not a back-off');
// LEADBACK round 3 review: the deferral of a finish-short verdict is told in plain words while the firing goes on; the equal-miss end after a deferral also sends the user to the thermocouples.
const a7 = SRC.indexOf('function leadbackDeferNoticeHtml(st) {');
if (a7 < 0) throw new Error('leadbackDeferNoticeHtml not found');
vm.runInContext(SRC.slice(a7, SRC.indexOf('\n}\n', a7) + 2), ctx);
const ld = ctx.leadbackDeferNoticeHtml;
// states the firmware really sends: `deferred` stays set after the end until the next start (exec: lb_deferred_run), `deferred_wait` only while the state is running and the firing still climbs or waits for a zone (never in a timed hold, a programmed cool, a pause, or after the end)
const dw2 = (state, deferred, wait) => ({ state, weak_release: { zone: -1, mask: 0, reason: 'none', deferred, deferred_wait: wait } });
check(ld(dw2('running', true, true)).indexOf('The kiln is close to its power limit. All zones now get full heat, so the firing takes longer.') >= 0, 'LEADBACK: while the firing goes on after a deferral one plain line says why it takes longer');
check(ld(dw2('running', false, false)) === '' && ld(dw2('running', undefined, undefined)) === '' && ld(dw2('done', true, false)) === '' && ld(dw2('idle', true, false)) === '' && ld({ state: 'running' }) === '', 'LEADBACK: no line without a deferral, after the end, or on older firmware');
check(ld(dw2('running', true, false)) === '' && ld(dw2('paused', true, false)) === '', 'LEADBACK: no line in a timed hold or a programmed cool (deferred but not waiting), nor while paused');
// G4SAG-R1 (M6): the knife rule's deferral (a zone still heats, slowly, toward its peak: no lead back-off) has its own plain reason; the lead back-off text is unchanged
const dwc = (state, why) => ({ state, weak_release: { zone: -1, mask: 0, reason: 'none', deferred: true, deferred_wait: true, deferred_why: why, deferred_about: true } });
const creep = ld(dwc('running', 'creep'));
check(creep.indexOf('The kiln is close to its power limit.') >= 0 && creep.indexOf('still heats, slowly, toward the peak') >= 0 && creep.indexOf('All zones now get full heat') < 0, 'G4SAG-R1: a creeping zone: the power-limit line with its own reason, not the back-off text');
check(ld(dwc('running', undefined)).indexOf('All zones now get full heat') >= 0, 'G4SAG-R1: no reason given (the lead back-off): the old text');
check(ld(dwc('done', 'creep')) === '' && ld(dwc('paused', 'creep')) === '', 'G4SAG-R1: the creep line shows only while running');
// G4SAG-WAIT: the ending is put off while the kiln recovers from a dip (mains drop, open door): its own plain reason, only while running and waiting
const dwd = (state, wait) => ({ state, weak_release: { zone: -1, mask: 0, reason: 'none', deferred: true, deferred_wait: wait, deferred_dip: true } });
const dip = ld(dwd('running', true));
check(dip.indexOf('The temperature stopped rising for a while, for instance because the mains voltage dropped or the door was open.') >= 0 && dip.indexOf('up to 1 h to recover') >= 0 && dip.indexOf('All zones now get full heat') < 0 && dip.indexOf('still heats, slowly') < 0, 'G4SAG-WAIT: the dip line with its own reason');
check(ld(dwd('done', false)) === '' && ld(dwd('paused', true)) === '' && ld(dwd('running', false)) === '', 'G4SAG-WAIT: the dip line shows only while running and waiting');
h = f({ state: 'done', weak_release: { zone: 2, mask: 4, reason: 'equal_miss', held_min: 10, e: 0.2, s: 0.5, deferred: true } });
check(h.indexOf('check the thermocouples') >= 0 && h.indexOf('not a fault') >= 0 && h.indexOf('about 0.5 cones short') >= 0, 'LEADBACK: an equal-miss end that follows a deferral also tells the user to check the thermocouples');
// the end of the firing: the firmware keeps `deferred` (run flag) and drops `deferred_wait`: the hint stays, the line about the longer firing is gone
check(f({ state: 'done', weak_release: { zone: 2, mask: 4, reason: 'equal_miss', held_min: 10, e: 0.2, s: 0.5, deferred: true } }).indexOf('check the thermocouples') >= 0 && ld({ state: 'done', weak_release: { zone: 2, mask: 4, reason: 'equal_miss', deferred: true } }) === '', 'LEADBACK: after the end the thermocouple hint stays and the line about the longer firing is gone');
check(f(w('equal_miss', 4, 0.36)).indexOf('thermocouples') < 0, 'LEADBACK: without a deferral the equal-miss notice is unchanged');
process.exit(failed ? 1 : 0);

/* Node-only test (AGEFW-2): the dashboard's "Elements" card. The sentences (app.js kcElementsText, KCELEM block) for every state, the zone names, the rounding to 5, the
 * "heater current" line, the warning class only for the three warning states, no card without an "elements" object, the button only for an administrator, and the
 * "Measure again" flow (confirm text, POST, polite refusal). The page's real script block (renderElementsCard .. elementsMeasureAgain) runs VERBATIM against a small
 * fake DOM. Run: node firmware/KilnFW/App/test/test_elements_card.js     Exit 0 on all-pass, 1 otherwise. */
'use strict';
const fs = require('fs');
const vm = require('vm');
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const DIR = resolveDriversDir(__dirname);
const read = (f) => fs.readFileSync(resolveDriverFile(DIR, f), 'utf8').replace(/\r/g, '');
let passed = 0, failed = 0;
function assert(c, l) { if (c) { passed++; console.log('PASS: ' + l); } else { failed++; console.log('FAIL: ' + l); } }
const flush = async () => { for (let i = 0; i < 30; i++) await new Promise((r) => setImmediate(r)); };

const html = read('main_page.html'), app = read('app.js');
const win = {};
new Function('window', app.match(/KCELEM_BEGIN([\s\S]*?)KCELEM_END/)[1])(win);
const T = win.kcElementsText;
const NAMES = ['Top', 'Middle', 'Bottom'];
const E = (state, zone, percent, counted, needed, stage) => ({ state, zone: zone || 0, percent: percent || 0, counted: counted || 0, needed: needed || 0, stage: stage || 0 });
const EZ = (state, zones, percent) => Object.assign(E(state, 0, percent), { zones });
const text = (e, n) => { const r = T(e, n || NAMES); return r ? r.lines.join(' ') : null; };

// ---- sentences ----
assert(text(E('measuring', 0, 0, 2, 3)).startsWith('Measuring your elements: 2 of 6 firings done. The first result comes after 6 firings.'), 'measuring, first round: "2 of 6 firings done"');
assert(text(E('measuring', 0, 0, 0, 3, 1)).startsWith('Measuring your elements: 3 of 6 firings done.') && text(E('measuring', 0, 0, 2, 3, 1)).startsWith('Measuring your elements: 5 of 6 firings done.'), 'measuring, second round: the count goes on (3 to 5 of 6), it does not start again at 0');
assert(text(E('normal')).startsWith('Elements heat as when they were measured.'), 'normal');
assert(/Your elements draw about 15 percent less current than when they were measured, so they heat about 15 percent less\. That usually means they are wearing out\. A low mains voltage can account for up to 5 percent of it\./.test(text(E('weaker', 0, 15))), 'weaker: the study sentence, the 5 percent for a low mains voltage');
assert(/Your elements heat about 20 percent more than when they were measured\. New elements\? Press Measure again to start from here\./.test(text(E('stronger', 0, 20))), 'stronger');
assert(/^The "Bottom" zone heats about 30 percent less than the others\. One of its elements may be worn or broken\. Check it before the next firing\./.test(text(E('zone_weaker', 2, 30))), 'one zone weaker names the zone by the user name');
assert(/^The "Top" and "Middle" zones drew about 40 percent less current in the last firing than before\. Their elements may have failed/.test(text(EZ('step', 3, 40), NAMES)), 'a step in two named zones names both (AGEFW-1R)');
assert(/^Zones 1 and 3 drew/.test(text(EZ('step', 5, 40), [])), 'unnamed zones are numbered');
assert(/^Zone 3 drew no current in the last firing\./.test(text(EZ('step', 4, 100), [])) && !/percent/.test(text(EZ('step', 4, 100), [])), 'a dead element reads drew no current');
{
  const two = Object.assign(EZ('step', 3, 100), { zone: 1 }), three = Object.assign(EZ('step', 7, 100), { zone: 2 });
  assert(text(two).startsWith('The "Middle" zone drew no current in the last firing, and the "Top" zone drew less than before. Their elements may have failed'), 'one dead zone and one that dropped: only the worst is said to draw nothing');
  assert(text(three, []).startsWith('Zone 3 drew no current in the last firing, and zone 1 and zone 2 drew less than before.'), 'the same with three zones and no names');
  assert(text(E('zone_weaker', 0, 30), ['Top', 'Bottom']).startsWith('The "Top" zone heats about 30 percent less than the other zone.'), 'two zones: "than the other zone"');
}
assert(/^The "Top" and "Bottom" zones heat about 30 percent less than the others\. Their elements may be worn or broken\. Check them/.test(text(EZ('zone_weaker', 5, 30), NAMES)), 'several weak zones');
const stepTxt = text(E('step', 1, 40));
assert(/^The "Middle" zone drew about 40 percent less current in the last firing than before\./.test(stepTxt) && /may have failed, or a wire or sensor was changed/.test(stepTxt) && /or if the first firings were measured too high, press Measure again\.$/.test(stepTxt.replace(/ This is a measurement of the heater current\.$/, '')), 'step: both causes and the pointer to Measure again');
assert(/Two current sensors changed in opposite directions\. They may have been swapped\. If so, press Measure again\./.test(text(E('wiring'))), 'wiring');
assert(text(E('no_result', 1)).startsWith('The "Middle" zone: no measurement in the last firing.'), 'no result for a zone');
assert(text(E('step', 2, 40), []).startsWith('Zone 3 drew'), 'no name known: "Zone 3"');
assert(text(E('step', 0, 40), ['  ']).startsWith('Zone 1 drew'), 'a blank name is no name');
// the last firing was not used (AGEFW-2 last_use)
const U = (s, u) => Object.assign(E(s, 0, 15), { last_use: u });
assert(text(U('normal', 'fault')) === 'The last finished firing ended with a fault, so it was not used for the measurement.', 'normal + fault: only the one sentence, no reassuring text');
assert(!/heat as when/.test(text(U('normal', 'short'))) && /earlier firing\. The last finished firing was too short or not hot enough to be used for the measurement\./.test(text(U('normal', 'short'))), 'normal + too short: no "heat as when measured", earlier firing, why');
assert(/The current sensor settings were changed during the last finished firing, so it was not used for the measurement\./.test(text(U('normal', 'setup'))), 'sensor settings changed');
assert(/The last finished firing could not be used for the measurement\./.test(text(U('normal', 'other'))) && !/heat as when/.test(text(U('normal', 'other'))), 'could not be used');
assert(/^Elements heat as when they were measured\./.test(text(U('normal', 'used'))) && /^Elements heat as when they were measured\./.test(text(U('normal', 'none'))) && /^Elements heat as when/.test(text(E('normal'))), 'used / none / missing: the normal sentence');
assert(/^Your elements draw about 15 percent less current[\s\S]*The result above comes from an earlier firing\. The last finished firing ended with a fault, so it was not used for the measurement\. This is a measurement of the heater current\.$/.test(text(U('weaker', 'fault'))), 'weaker + fault: the older result stays, marked as from an earlier firing, with why');
assert(/^Measuring your elements: 1 of 6[\s\S]*too short/.test(text(Object.assign(E('measuring', 0, 0, 1, 3), { last_use: 'short' }))) && !/earlier firing/.test(text(Object.assign(E('measuring', 0, 0, 1, 3), { last_use: 'short' }))), 'measuring + too short: why, no "earlier result"');
assert(T(U('normal', 'bogus')).lines.length === 2 && /^Elements heat as when/.test(text(U('normal', 'bogus'))), 'an unknown last_use is ignored');
assert(T(U('normal', 'fault')).lines.length === 1, 'fault + normal is exactly one line');
assert(T(U('weaker', 'short')).warn === false && T(U('step', 'fault')).warn === true, 'the warning look does not depend on last_use');
// every state says it is a measurement of the heater current
let all = true, plain = true, tooLong = false;
for (const s of ['measuring', 'normal', 'weaker', 'stronger', 'zone_weaker', 'step', 'wiring', 'no_result']) {
  const r = T(E(s, 1, 25, 1, 3), NAMES);
  if (!r || r.lines[r.lines.length - 1] !== 'This is a measurement of the heater current.') all = false;
  if (/\b(CT|ratio|kiln figure|median|sensor channel|band|percentile|firmware|NaN|undefined|null)\b/i.test(r.lines.join(' '))) plain = false;
  if (r.lines.join(' ').length > 400) tooLong = true;
}
assert(all, 'every state ends with the line that says it is a measurement of the heater current');
assert(plain, 'no jargon (ratio, median, CT, band ...) in any text');
assert(!tooLong, 'each card stays short (under 400 characters)');
assert(/about 15 percent/.test(text(E('weaker', 0, 14))) && /about 15 percent/.test(text(E('weaker', 0, 16))) && /about 20 percent/.test(text(E('zone_weaker', 0, 18))), 'percent is rounded to 5');
assert(!/about 0 percent|NaN/.test(text(E('weaker', 0, 0))) && /less current/.test(text(E('weaker', 0, 0))), 'no number: no "0 percent"');
assert(T(E('none')) === null && T(null) === null && T({}) === null && T(E('bogus')) === null, 'an unknown or missing state gives no card');
// warning only for the three states; weaker never
const warnOf = (s) => T(E(s, 0, 20, 1, 3), NAMES).warn;
assert(warnOf('zone_weaker') && warnOf('step') && warnOf('wiring') && !warnOf('weaker') && !warnOf('stronger') && !warnOf('normal') && !warnOf('measuring') && !warnOf('no_result'), 'the warning look is for one zone weaker, a step and wiring changed only');
assert(T(E('measuring', 0, 0, 1, 3)).again === false && T(E('normal')).again === true, 'Measure again is offered except while measuring');
assert(T(E('step', 0, 40), ['<b>x</b>']).lines.join('').indexOf('<b>x</b>') >= 0 && !/innerHTML/.test(html.match(/function renderElementsCard[\s\S]*?\n}\n/)[0]), 'names are plain text (textContent), never HTML');

// ---- AGEFW-3: the notice next to the program choice (text only; the rule: shown loss 15 percent or more in a zone that heats in the program, top above 75 percent of the stated maximum) ----
const N = win.kcElementsStartNote;
const P3 = (topC, limitC, zones) => ({ topC, limitC, zones: zones === undefined ? 7 : zones });
const SN = (e, top, lim, txt, zones, names) => N(e, P3(top, lim, zones), txt, names || NAMES);
assert(SN(E('weaker', 0, 20), 1280, 1355, '1280 °C') === 'Your elements are about 20 percent weaker than when measured. This program may not reach 1280 °C, or may take longer.', 'the notice sentence: "may", the program\'s top in the user\'s unit');
assert(SN(E('weaker', 0, 15), 1230, 1355, '2246 °F').includes('2246 °F') && /its top temperature/.test(SN(E('weaker', 0, 15), 1230, 1355)), 'no top text: "its top temperature"');
assert(SN(E('weaker', 0, 10), 1300, 1355) === null && SN(E('weaker', 0, 14), 1300, 1355) !== null, 'loss under 15 percent (shown, rounded to 5): no notice; 14 rounds to 15');
assert(SN(E('weaker', 0, 20), 1000, 1355) === null && SN(E('weaker', 0, 20), 1015, 1355) === null && SN(E('weaker', 0, 20), 1017, 1355) !== null, 'program top at or under 75 percent of the stated maximum: no notice');
assert(SN(E('weaker', 0, 20), 1300, 0) === null && SN(E('weaker', 0, 20), 0, 1355) === null && SN(E('weaker', 0, 20), NaN, 1355) === null && SN(E('weaker', 0, 20), 1300, 1355, '', 0) === null, 'no top, no stated maximum, no zone that heats: no notice');
for (const st of ['normal', 'measuring', 'stronger', 'wiring', 'no_result', 'bogus']) assert(SN(E(st, 0, 40, 1, 3), 1300, 1355) === null, 'no notice in the state ' + st);
assert(SN(null, 1300, 1355) === null && SN({}, 1300, 1355) === null && N(E('weaker', 0, 20), null) === null, 'no result or no program: no notice');
const T12 = '1222 °C', mayEnd = ' This program may not reach 1222 °C, or may take longer.', deadEnd = ' This program will probably not reach 1222 °C.';
assert(SN(E('step', 0, 30), 1222, 1355, T12) === 'The elements of the "Top" zone are about 30 percent weaker than before.' + mayEnd, 'a sudden loss in one zone names the zone');
assert(SN(E('zone_weaker', 2, 30), 1222, 1355, T12) === 'The elements of the "Bottom" zone are about 30 percent weaker than those of the other zones.' + mayEnd, 'one zone weaker');
assert(SN(E('zone_weaker', 1, 30), 1222, 1355, T12, 3, ['Top', 'Bottom']) === 'The elements of the "Bottom" zone are about 30 percent weaker than those of the other zone.' + mayEnd, 'two zones: "the other zone"');
assert(SN(E('step', 2, 30), 1222, 1355, T12, 7, ['', '', '']) === 'The elements of zone 3 are about 30 percent weaker than before.' + mayEnd, 'no names: the number');
assert(SN(EZ('step', 5, 30), 1222, 1355, T12) === 'The elements of the "Top" and "Bottom" zones are up to 30 percent weaker than before.' + mayEnd, 'two zones: the percent is the worst one\'s, so "up to"');
assert(SN(EZ('step', 7, 30), 1222, 1355, T12) === 'Your elements are up to 30 percent weaker than before.' + mayEnd, 'every zone: "Your elements"');
assert(SN(E('step', 0, 30), 1222, 1355, T12, 1, ['Kiln']) === 'Your elements are about 30 percent weaker than before.' + mayEnd, 'a one-zone kiln: "Your elements"');
assert(SN(EZ('step', 3, 30), 1222, 1355, T12, 2) === 'The elements of the "Middle" zone are clearly weaker than before.' + mayEnd, 'the worst zone does not heat in this program: its percent is not told about the other one');
assert(SN(E('step', 0, 30), 1222, 1355, T12, 6) === null && SN(E('zone_weaker', 0, 30), 1222, 1355, T12, 6) === null && SN(E('step', 0, 100), 1222, 1355, T12, 6) === null, 'the weak zone does not heat in this program: no notice');
assert(SN(E('step', 0, 30), 1000, 1355) === null && SN(E('zone_weaker', 0, 10), 1300, 1355) === null && SN(E('step', 0, 10), 1300, 1355) === null, 'a cooler program, or under 15 percent: no notice');
assert(SN(E('step', 1, 100), 1222, 1355, T12) === 'The elements of the "Middle" zone drew no current when they were last measured.' + deadEnd, 'a dead element: "will probably not reach"');
assert(SN(E('step', 1, 100), 1222, 1355, T12) === SN(E('step', 1, 100), 1222, 0, T12) && SN(E('step', 1, 100), 700, 1355, '700 °C') !== null, 'a dead zone gives no heat: a cool program and an unknown maximum do not hide it');
assert(SN(Object.assign(EZ('step', 3, 100), { zone: 1 }), 1222, 1355, T12) === 'The elements of the "Middle" zone drew no current when they were last measured.' + deadEnd, 'one dead, one dropped: only the dead one is said to draw nothing');
assert(SN(E('step', 0, 100), 1222, 1355, T12, 1, ['Kiln']) === 'Your elements drew no current when they were last measured.' + deadEnd, 'a one-zone kiln with a dead element');
for (const e of [E('weaker', 0, 30), E('step', 1, 30), E('zone_weaker', 1, 30), E('step', 1, 100)]) assert(!/refus|cannot|must|blocked|not allowed|undefined|NaN|\bCT\b|step/i.test(SN(e, 1300, 1355)), 'no refusal, no order, no jargon: ' + e.state + ' ' + e.percent);
// Display only: neither the Start flow nor the start request names the notice (its code is cut out by function name; each cut must be found, or this check is vacuous)
const fnText = (name) => { const m = html.match(new RegExp('function ' + name + '\\([\\s\\S]*?\\n}\\n')); return m ? m[0] : null; };
for (const fn of ['startButtonFlow', 'proceedToStart']) {
  const t = fnText(fn);
  assert(t !== null && t.length > 200 && !/StartNote|elementsView|kcElementsStartNote/.test(t), 'the ' + fn + ' code is found and does not read the notice or the elements result');
}
assert(html.split('\n').filter((l) => /StartNote/.test(l)).length >= 6 && !/\/api\/profile_exec\/start/.test(fnText('updateElementsStartNote') || '/api/profile_exec/start'), 'the notice code is found and starts nothing');

// ---- the route: a login is needed to change; the read is part of the open public body ----
const ROUTES = read('route_tier_table.h');
assert(/ROUTE_TIER\("\/api\/elements\/restart", HTTP_POST, ROUTE_TIER_ADMIN\)/.test(ROUTES), 'Measure again is an ADMIN route (a change needs a login)');
assert(!/ROUTE_TIER\("\/api\/elements"/.test(ROUTES), 'no extra read route: the result joins /api/dashboard_public');
assert(/ROUTE_TIER\("\/api\/dashboard_public", HTTP_GET, ROUTE_TIER_OPEN\)/.test(ROUTES), 'the read stays in the OPEN public body (every role, logged out too)');

// ---- the page script ----
const blk = html.match(/var elementsView = null[\s\S]*?(?=\/\/ L6 \(NOTICES\))/);
assert(!!blk, 'the Elements script block is in main_page.html');
assert(/<div id="elementsCard" class="card" hidden>/.test(html) && html.indexOf('<div id="costCard"') < html.indexOf('<div id="elementsCard"') && html.indexOf('<div id="elementsCard"') < html.indexOf('<div id="wallClockFooter"'), 'the card sits below the cost card, hidden by default');
assert(/#elementsCard\.elements-warn \{ border-left: 4px solid var\(--cb-hold\)/.test(html) && !html.split('\n').some((l) => /elements-|#elementsCard/.test(l) && /#[0-9a-fA-F]{3,6}\b|rgb\(/.test(l)), 'the warning look uses the page colour variables, no new colour');
assert(/@media \(max-width: 480px\) \{ #elementsAgainBtn \{ width: 100%; \} \}/.test(html), 'full-width button on a phone');

// The callers outside bootPage() (program picker, zone list, public view) must see these functions: they ask with typeof, so a function declared inside bootPage() is never called
// and nothing says so. Function declarations of the script's top level exist in the context even when the script stops at its first use of the page.
{
  const { lastInlineScript } = require('./_page_vm.js');
  const top = vm.createContext({});
  try { vm.runInContext(lastInlineScript(html), top); } catch (e) { /* no page here: only the declarations count */ }
  assert(typeof top.updateProfileLimitIcon === 'function' && typeof top.bootPage === 'function', 'the page script was read (its known top-level functions are there)');
  for (const fn of ['renderElementsCard', 'updateElementsStartNote', 'refreshCtOffNote', 'elementsNames']) assert(typeof top[fn] === 'function', fn + '() is a top-level function: the picker and the zone list can call it');
}

function mkEl(id) {
  return { id, hidden: true, _t: '', get textContent() { return this._t; }, set textContent(v) { this._t = v; this.children = []; }, disabled: false, children: [], className: '', _cls: {}, listeners: {},
    appendChild(c) { this.children.push(c); }, classList: { toggle(c, on) { this._p._cls[c] = !!on; }, _p: null }, addEventListener(e, f) { this.listeners[e] = f; } };
}
async function boot(o) {
  const els = {};
  for (const id of ['elementsCard', 'elementsText', 'elementsAgainBtn', 'elementsMsg', 'elementsStartNote']) { els[id] = mkEl(id); els[id].classList._p = els[id]; }
  els.profileSelect = { value: o.pick === undefined ? '7' : o.pick };
  const calls = [], confirms = [];
  const sb = {
    window: Object.assign(win, { kcUnit: { fmt: (c, d) => (c * 9 / 5 + 32).toFixed(d) + ' °F' }, addEventListener: () => {}, kcSessionRole: o.role, kcConfirm: (m, opt) => { confirms.push({ m, opt }); return Promise.resolve(o.confirm !== false); }, kcIsAuthCancelled: () => false }),
    document: { getElementById: (id) => els[id], createElement: () => { const d = mkEl('d'); d.classList._p = d; return d; } },
    zonesCache: { zones: NAMES.map((n) => ({ name: n })) }, console, // as every login but the administrator's: names only, no maximum (/api/zones is ADMIN)
    fetchProfileFeas: (id) => o.fetchProg ? o.fetchProg(id) : Promise.resolve(o.prof === undefined ? { zone_mask: 7, heat_zone_mask: 7, heat_zone_max_c: 1355, segments: [{ seg_kind: 0, target_c: 1000 }, { seg_kind: 0, target_c: 1280 }, { seg_kind: 1, target_c: 1999 }] } : o.prof), Promise, JSON, Array, Object, String, Number, Math,
    setTimeout: (f, ms) => { sb.timers.push(ms); }, timers: [], refreshCtOffNote: () => {},
    fetch: (url, init) => { calls.push({ url, init }); return Promise.resolve({ ok: o.status === undefined || o.status < 300, status: o.status || 200, json: () => Promise.resolve(o.reply || { ok: true }) }); },
  };
  vm.createContext(sb);
  vm.runInContext(blk[0], sb);
  return { sb, els, calls, confirms };
}
(async () => {
  let b = await boot({ role: 'none' });
  b.sb.renderElementsCard({ zones: [], elements: E('zone_weaker', 2, 30) });
  assert(b.els.elementsCard.hidden === false && b.els.elementsText.children.length === 2 && b.els.elementsText.children[0].textContent.startsWith('The "Bottom" zone'), 'logged out: the card is shown (monitoring information)');
  assert(b.els.elementsCard._cls['elements-warn'] === true, 'one zone weaker: warning look');
  assert(b.els.elementsAgainBtn.hidden === true && /administrator login/.test(b.els.elementsMsg.textContent), 'logged out: no button, one polite line instead');
  b.sb.renderElementsCard({ elements: E('weaker', 0, 15) });
  assert(b.els.elementsCard._cls['elements-warn'] === false && b.els.elementsCard.hidden === false, 'weaker: no warning look');
  b.sb.renderElementsCard({ zones: [] });
  assert(b.els.elementsCard.hidden === true, 'no "elements" key (a kiln without current sensors): no card at all');
  b.sb.renderElementsCard(null);
  assert(b.els.elementsCard.hidden === true, 'no answer: no card');

  b = await boot({ role: 'admin' });
  b.sb.renderElementsCard({ elements: E('step', 1, 40) });
  assert(b.els.elementsAgainBtn.hidden === false && b.els.elementsMsg.textContent === '', 'administrator: the button, no login line');
  b.sb.renderElementsCard({ elements: E('measuring', 0, 0, 1, 3) });
  assert(b.els.elementsAgainBtn.hidden === true && /Measuring your elements: 1 of 6/.test(b.els.elementsText.children[0].textContent), 'measuring: no button');
  b.sb.renderElementsCard({ elements: E('normal') });
  await b.sb.elementsMeasureAgain();
  await flush();
  assert(b.confirms.length === 1 && b.confirms[0].m === 'The kiln forgets how strong the elements were and measures them again over the next three firings. The first new result comes after six firings.', 'the confirmation says it in the owner\'s words, and when the next result comes');
  assert(b.calls.length === 1 && b.calls[0].url === '/api/elements/restart' && b.calls[0].init.method === 'POST', 'one POST to /api/elements/restart');
  assert(b.sb.timers.indexOf(2000) >= 0, 'the card is read again 2 s later');
  assert(/starting with the next firing/.test(b.els.elementsMsg.textContent) && b.els.elementsAgainBtn.disabled === true, 'accepted: one line says so at once');
  b.sb.renderElementsCard({ elements: E('normal') });
  assert(b.els.elementsAgainBtn.disabled === true, 'the kiln still sends the old result: the button stays off, nothing is lost');
  b.sb.renderElementsCard({ zones: [] });
  assert(b.els.elementsCard.hidden === false && /^Measuring your elements: 0 of 6 firings done\./.test(b.els.elementsText.children[0].textContent) && b.els.elementsAgainBtn.hidden === true, 'the kiln has no result any more (no key until the next firing): the card stays and says 0 firings are done');

  // AGEFW-3: the notice under the program choice, from the picked program's own answer (GET /api/profile, USER): its top, its heating zones and their stated maximum
  const PROG = (top, more) => Object.assign({ zone_mask: 7, heat_zone_mask: 7, heat_zone_max_c: 1355, segments: [{ seg_kind: 0, target_c: top }] }, more || {});
  const noteOf = async (o, el) => { b = await boot(Object.assign({ role: 'user' }, o)); b.sb.renderElementsCard({ elements: el }); await flush(); const n = b.els.elementsStartNote; return n.hidden ? (n.textContent === '' ? null : 'HIDDEN WITH TEXT') : n.textContent; };
  assert(await noteOf({}, E('weaker', 0, 20)) === 'Your elements are about 20 percent weaker than when measured. This program may not reach 2336 °F, or may take longer.', 'a user login (can start, has no maximum in the zone list): the notice shows with the program\'s top (1280 C = 2336 F; the relay-only segment 1999 is not a target)');
  b.sb.renderElementsCard({ elements: E('normal') });
  await flush();
  assert(b.els.elementsStartNote.hidden === true && b.els.elementsStartNote.textContent === '', 'normal: the notice goes');
  assert(await noteOf({ prof: PROG(1000) }, E('weaker', 0, 30)) === null, 'a cooler program shows no notice');
  assert(await noteOf({ pick: '' }, E('weaker', 0, 30)) === null, 'no program picked: no notice');
  assert(await noteOf({ prof: null }, E('weaker', 0, 30)) === null, 'a program that could not be read (logged out): no notice, no error');
  assert(await noteOf({ prof: PROG(1280, { heat_zone_max_c: 0 }) }, E('weaker', 0, 20)) === null, 'no maximum stated for any heating zone: no notice');
  assert(await noteOf({ prof: PROG(1280, { heat_zone_mask: 6 }) }, E('step', 0, 30)) === null, 'the zone with the loss is switched off or an on/off device: no notice');
  assert(/^The elements of the "Bottom" zone drew no current/.test(await noteOf({ prof: PROG(1280) }, E('step', 2, 100))), 'a dead zone: the notice, with the zone\'s name');
  assert(await noteOf({ prof: { zone_mask: 7, heat_zone_mask: 7, heat_zone_max_c: 1355, segments: [{ seg_kind: 1, target_c: 1300 }] } }, E('step', 2, 100)) === null, 'a program without a temperature target: no notice');
  // another program chosen: the old text is gone at once, not when the new program has arrived; a late answer of the old one changes nothing
  {
    const wait = {};
    b = await boot({ role: 'user', fetchProg: (id) => new Promise((r) => { (wait[id] = wait[id] || []).push(r); }) });
    const answer = async (id, p) => { (wait[id] || []).splice(0).forEach((r) => r(p)); await flush(); };
    const nb = b.els.elementsStartNote;
    b.sb.renderElementsCard({ elements: E('weaker', 0, 20) });
    await answer('7', PROG(1280));
    assert(nb.hidden === false && /2336/.test(nb.textContent), 'program 7: the notice');
    b.sb.updateElementsStartNote(); // the minute refresh, answer still under way
    assert(nb.hidden === false, 'the same program is read again: the text stays (no flicker)');
    b.els.profileSelect.value = '8';
    b.sb.updateElementsStartNote();
    assert(nb.hidden === true && nb.textContent === '', 'program 8 chosen: the text about program 7 is gone at once');
    await answer('7', PROG(1280));
    assert(nb.hidden === true, 'the late answer for program 7 brings nothing back');
    await answer('8', PROG(1230));
    assert(nb.hidden === false && /2246/.test(nb.textContent), 'program 8: its own top');
    // the result changed while the answer was under way
    b.sb.updateElementsStartNote();
    b.sb.elementsView = { elements: E('normal') };
    await answer('8', PROG(1230));
    assert(nb.hidden === true, 'the program answer arrives after the result went back to normal: no notice from the old result');
  }
  // One failed read of the program (busy kiln, picked while logged out) is not remembered: the next pick or the minute refresh asks again. A good answer is remembered.
  {
    let mode = 'http', asked = 0;
    const ctx = vm.createContext({ Promise, Object, JSON, fetch: () => { asked++; return mode === 'net' ? Promise.reject(new Error('net')) : Promise.resolve({ ok: mode === 'good', json: () => Promise.resolve(PROG(1280)) }); } });
    vm.runInContext('var profileFeasCache = {}; var profileFeasInflight = {};' + fnText('fetchProfileFeas'), ctx);
    assert(await ctx.fetchProfileFeas('7') === null, 'the kiln refuses the program: null');
    mode = 'net';
    assert(await ctx.fetchProfileFeas('7') === null, 'the kiln cannot be reached: null');
    mode = 'good';
    const good = await ctx.fetchProfileFeas('7');
    assert(good !== null && good.heat_zone_max_c === 1355 && asked === 3, 'the kiln answers again: the program is read, the notice and the limit icons can come back');
    await ctx.fetchProfileFeas('7');
    assert(asked === 3, 'a program that was read is not read twice');
  }
  // Measure again: the notice goes with the result, at once
  assert(await noteOf({ role: 'admin' }, E('weaker', 0, 20)) !== null, 'administrator: the notice');
  await b.sb.elementsMeasureAgain(); await flush();
  assert(b.calls.length === 1 && b.els.elementsStartNote.hidden === true && b.els.elementsStartNote.textContent === '', 'Measure again accepted: the notice is gone at once');
  assert(await noteOf({ role: 'admin', status: 409, reply: { ok: false, error: 'x' } }, E('weaker', 0, 20)) !== null, 'administrator: the notice (2)');
  await b.sb.elementsMeasureAgain(); await flush();
  assert(b.els.elementsStartNote.hidden === false, 'Measure again refused: the result stands, the notice too');

  // a refused or broken answer of the minute refresh leaves the card; only a real answer without the key hides it
  assert(/if \(v && typeof renderElementsCard === 'function'\) renderElementsCard\(v\);/.test(html), 'a failed refresh does not hide the card');

  b = await boot({ role: 'admin', confirm: false });
  b.sb.renderElementsCard({ elements: E('normal') });
  await b.sb.elementsMeasureAgain(); await flush();
  assert(b.calls.length === 0, 'Cancel in the dialog: nothing is posted');

  b = await boot({ role: 'admin', status: 409, reply: { ok: false, error: 'A firing or an autotune run is under way. Measure again when it has finished.' } });
  b.sb.renderElementsCard({ elements: E('normal') });
  await b.sb.elementsMeasureAgain(); await flush();
  assert(b.els.elementsMsg.textContent === 'A firing or an autotune run is under way. Measure again when it has finished.' && b.els.elementsAgainBtn.disabled === false, 'refused while a firing runs: the reason is shown, the button works again');

  // unchanged answer: no redraw (a shown message is not wiped by the minute refresh)
  b = await boot({ role: 'admin', status: 409, reply: { ok: false, error: 'x' } });
  b.sb.renderElementsCard({ elements: E('normal') });
  await b.sb.elementsMeasureAgain(); await flush();
  b.sb.renderElementsCard({ elements: E('normal') });
  assert(b.els.elementsMsg.textContent === 'x', 'the same answer does not wipe the message');

  // the first card is drawn before the zone names arrive: it is drawn again when they do (cache load or public view)
  assert(/zonesCache = data;\s*publicView = null;\s*if \(typeof renderElementsCard === 'function' && elementsView\) renderElementsCard\(elementsView\);/.test(html), 'a zone cache load redraws the card with the names');
  assert(/auxDash\.view = Array\.isArray\(v\.aux_relays\) \? v\.aux_relays : \[\];\s*if \(typeof renderElementsCard === 'function' && elementsView\) renderElementsCard\(elementsView\);/.test(html), 'the public view load redraws the card with the names');
  b = await boot({ role: 'admin' });
  b.sb.zonesCache = { zones: [] };
  b.sb.renderElementsCard({ elements: E('zone_weaker', 2, 30) });
  assert(b.els.elementsText.children[0].textContent.startsWith('Zone 3 heats'), 'before the names are known: Zone 3');
  b.sb.zonesCache = { zones: NAMES.map((n) => ({ name: n })) };
  b.sb.renderElementsCard({ elements: E('zone_weaker', 2, 30) });
  assert(b.els.elementsText.children[0].textContent.startsWith('The "Bottom" zone heats'), 'the names arrived: the same answer is drawn again with the name');

  console.log('\n' + passed + ' passed, ' + failed + ' failed');
  process.exit(failed ? 1 : 0);
})();

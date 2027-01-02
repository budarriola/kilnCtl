// WIZ-B walks in headless Edge, loopback host only, on a set-up kiln (three zones, one on the safety thermocouple, display F):
//  - the Next button walks every step in the shown order and ends at the list
//  - leaving a step with typed values asks first; Stay keeps it, Leave goes
//  - time zone: saved untouched sends the stored rule back unchanged; a listed zone and an "Other" rule are sent as chosen; a
//    name like Europe/Paris is refused and nothing is sent
//  - emergency stop: the tick box stays shut until the board itself has seen the input pressed (its own flag, kept over a reload); no reason box exists; "no answer" says so
//  - no step, in any unit, shows a raw key, enum word, flag name or the other unit
// Usage: node walk_comfort.mjs <wizdrive_host.exe>
import { openWalk, check } from './edgewalk.mjs';
import { failCount } from './hostlib.mjs';
import { loadWizard, zoneFor } from './pagevm.mjs';
import { killAllEdgeProfiles } from './cdp.mjs';
const exe = process.argv[2];
const ORDER = [0, 1, 2, 3, 4, 5, 6, 7, 11, 8, 10, 9];
async function ownerKiln(h, unit) {
  const ctx = loadWizard(h, '', unit.toLowerCase());
  const d = (await h.get('/api/zones')).json;
  const zones = [2, 2, 2].map((m, i) => Object.assign(zoneFor(i, ['Top', 'Mid', 'Bot'][i], 1355), { control_mode: m, relay_type: 1 }, i === 2 ? { thermo_mask: 8 } : {}));
  await ctx.submitZonesConfig({ thermo_count: 3, relay_count: 8, max_simultaneous_relays: 3, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones }, zones);
  const base = [[261, 3], [266, 0], [260, 1355], [267, 0], [265, 0], [782, 240], [793, 9000], [516, 0], [257, 0], [258, 0], [259, 0], [800, 0], [801, 1], [802, 2]];
  await h.post('/api/safety/commissioning', base.map(([i, v]) => 'id=' + i + '&value=' + v).join('&') + '&commit=1');
  await h.post('/api/unit_pref', 'unit=' + unit);
  for (const s of [0, 1, 2, 3, 4, 5, 6, 7, 8]) await ctx.postStepState(s, 'done');
  for (let i = 0; i < 3; i++) await h.post('/api/zones/pid', `zone=${i}&kp=10&ki=1&kd=0`);
  await h.get('/__estop?v=1'); await ctx.postStepState(11, 'done');
}
const asking = (w) => w.ev('var o=document.querySelector(".kc-confirm-panel"); var p=o && o.parentNode; return !!p && !p.hidden && !p.hasAttribute("hidden");');
const hashOf = (w) => w.ev('return location.hash;');
async function nextWalk(w) {
  const L = 'Next button';
  await w.nav(); await w.go(0); await w.waitFor('#stepNextBtn');
  let ok = true, seen = [];
  for (const id of ORDER) {
    const hsh = await hashOf(w); seen.push(hsh);
    if (hsh !== '#step=' + id) ok = false;
    await w.click('#stepNextBtn'); await w.E.sleep(700);
  }
  check(ok, L + ': walks every step in the shown order (' + seen.join(' ') + ')');
  check((await hashOf(w)) === '', L + ': after the last step it goes back to the list');
}
async function leaveWalk(w) {
  const L = 'leave with unsaved values';
  await w.go(1); await w.waitFor('#step1Save'); await w.waitFor('#wUnit');
  await w.set('#wUnit', 'C');
  await w.click('#stepBackBtn'); await w.E.sleep(500);
  check(await asking(w), L + ': pressing Back asks first');
  await w.click('.kc-login-cancel'); await w.E.sleep(400);
  check((await hashOf(w)) === '#step=1' && (await w.ev('return document.getElementById("wUnit").value;')) === 'C', L + ': Cancel stays on the step with the typed value');
  await w.click('#stepBackBtn'); await w.E.sleep(500);
  await w.click('.kc-confirm-ok'); await w.E.sleep(500);
  check((await hashOf(w)) === '', L + ': Leave goes back to the list');
  await w.go(1); await w.waitFor('#step1Save'); await w.E.sleep(300);
  await w.click('#stepBackBtn'); await w.E.sleep(500);
  check(!(await asking(w)) && (await hashOf(w)) === '', L + ': an untouched step leaves without asking');
}
async function tzWalk(w) {
  const L = 'time zone';
  await w.ev('window.__tz=[]; var of=window.fetch; window.fetch=function(u,o){ if(/settings\\/tz/.test(String(u))) window.__tz.push(String((o&&o.body)||"")); return of.apply(this,arguments); }; return 1;');
  const posts = () => w.ev('return window.__tz.slice();');
  await w.go(1); await w.waitFor('#step1Save'); await w.waitFor('#wTzSel'); await w.E.sleep(300);
  await w.click('#step1Save'); await w.done(1, 20000);
  let p = await posts();
  check(p.length === 1 && p[0] === 'tz=' + encodeURIComponent('PST8PDT,M3.2.0,M11.1.0'), L + ': saved untouched it sends the stored rule back unchanged (' + p.join(' | ') + ')');
  await w.go(1); await w.waitFor('#wTzSel'); await w.E.sleep(300);
  await w.set('#wTzSel', 'CET-1CEST,M3.5.0,M10.5.0/3'); await w.click('#step1Save'); await w.E.sleep(1200);
  p = await posts();
  check(p.length === 2 && p[1] === 'tz=' + encodeURIComponent('CET-1CEST,M3.5.0,M10.5.0/3'), L + ': a listed zone is sent as chosen (' + p[1] + ')');
  await w.go(1); await w.waitFor('#wTzSel'); await w.E.sleep(300);
  await w.set('#wTzSel', '__other'); await w.set('#wTz', 'Europe/Paris'); await w.click('#step1Save'); await w.E.sleep(800);
  p = await posts();
  check(p.length === 2 && /./.test(await w.text('#step1Err') || ''), L + ': a name like Europe/Paris is refused with a message and nothing is sent');
  await w.set('#wTz', 'IST-5:30'); await w.click('#step1Save'); await w.E.sleep(1200);
  p = await posts();
  check(p.length === 3 && p[2] === 'tz=' + encodeURIComponent('IST-5:30'), L + ': an Other rule is sent as typed (' + p[2] + ')');
}
async function estopWalk(w) {
  const L = 'emergency stop';
  const live = () => w.ev('var e=document.getElementById("s11Live"); return e ? e.textContent : "";');
  const shut = () => w.ev('return document.getElementById("s11Ack").disabled;');
  const shutW = () => w.ev('return document.getElementById("s11AckWire").disabled;');
  const wait = async (re) => { for (let t = 0; t < 20000; t += 300) { if (re.test(await live())) return true; await w.E.sleep(300); } return false; };
  // wait for the page's next readings instead of a fixed time: true as soon as the box opens (or shuts) as named
  const becomes = async (f, want) => { for (let t = 0; t < 20000; t += 300) { if ((await f()) === want) return true; await w.E.sleep(300); } return false; };
  await w.h.get('/__seen?v=0'); await w.h.get('/__estop?v=0'); await w.h.get('/__pressed?v=0');
  await w.nav(); /* a fresh page visit: readiness says not verified, nothing pressed yet */
  await w.go(11); await w.waitFor('#step11Save');
  check(await wait(/not pressed/), L + ': the live line says not pressed (' + await live() + ')');
  check(await shut(), L + ': the board never saw it pressed: the tick box is shut');
  await w.click('#step11Save'); await w.E.sleep(400);
  check(/Press the emergency stop first/.test(await w.text('#step11Err') || ''), L + ': Save without it says what to do');
  await w.h.get('/__pressed?v=n');
  check(await wait(/no answer from the safety processor/), L + ': no answer from the safety processor is said as such (' + await live() + ')');
  check(await shut(), L + ': no answer: the tick box stays shut');
  check(await w.ev('return !document.getElementById("s11Reason") && !document.querySelector("#stepBody11 input[type=text]");'), L + ': there is no reason box that could open the tick box');
  const fold = await w.ev('var d=document.getElementById("s11NoBtn"); return d ? d.textContent : "";');
  check(/My kiln has no emergency stop button/.test(fold) && /no setting that switches the emergency stop off/.test(fold) && /wire/.test(fold) && /J1/.test(fold) && /breaker/.test(fold), L + ': the fold-out says there is no off setting and that the wire across the two terminals is the way');
  // M3: an old "seen" (nothing pressed in this page visit) opens only the no-button choice, with the input reading not pressed.
  await w.h.get('/__seen?v=1'); await w.h.get('/__pressed?v=0');
  check(await becomes(shutW, false), L + ': an old "seen" with the input not pressed opens the no-button choice');
  check(await shut(), L + ': an old "seen" does not open the button choice');
  check(/saw the circuit open earlier\. If you have a button, press it now/.test(await w.text('#s11Gate') || ''), L + ': the page says the circuit was seen open earlier and asks for a press');
  await w.h.get('/__pressed?v=1');
  check(await wait(/stop: pressed/), L + ': pressed is shown (' + await live() + ')');
  check(await becomes(shut, false), L + ': this page saw it pressed: the button choice opens');
  check(await becomes(shutW, true), L + ': while the input reads pressed the no-button choice is shut');
  await w.h.get('/__pressed?v=0'); await wait(/not pressed/); await w.E.sleep(2500);
  check(!(await shut()), L + ': the button choice stays open after the button is released (' + await live() + ')');
  await w.set('#s11Ack', true); await w.set('#s11AckWire', true); await w.click('#step11Save'); await w.E.sleep(400);
  check(/only one/i.test(await w.text('#step11Err') || ''), L + ': both boxes ticked is refused with a message');
  await w.set('#s11Ack', false); await w.set('#s11AckWire', false);
  await w.go(1); await w.E.sleep(300);
}
// Step 8: numbers typed and not saved survive every redraw: two saves pressed right after each other, a box changed while a save
// is running. Leaving the step forgets them.
async function pidWalk(w) {
  const L = 'PID numbers';
  const val = (c, i) => w.ev('var e=document.querySelector(".' + c + '[data-zone=\\"' + i + '\\"]"); return e ? e.value : "(no box)";');
  const said = async (i) => String(await w.text('.s9result[data-zone="' + i + '"]') || '');
  const settled = async (f) => { for (let t = 0; t < 20000; t += 200) { if (await f()) { await w.E.sleep(700); return f(); } await w.E.sleep(200); } return false; };
  await w.go(8); await w.waitFor('.s9kp[data-zone="2"]'); await w.E.sleep(500);
  for (let i = 0; i < 3; i++) await w.set('.s9kp[data-zone="' + i + '"]', 21 + i);
  await w.click('.s9save[data-zone="0"]'); await w.E.sleep(60); await w.click('.s9save[data-zone="1"]');
  check(await settled(async () => /^Saved/.test(await said(0)) && /^Saved/.test(await said(1))), L + ': two saves right after each other both say "Saved" (' + await said(0) + ' | ' + await said(1) + ')');
  check(await val('s9kp', 2) === '23', L + ': the number typed for zone 3 is still there (' + await val('s9kp', 2) + ')');
  const z = (await w.h.get('/api/zones')).json.zones;
  check(z[0].pid_kp === 21 && z[1].pid_kp === 22 && z[2].pid_kp !== 23, L + ': the two saved ones are stored, the third is not (' + z.slice(0, 3).map((x) => x.pid_kp).join(', ') + ')');
  await w.set('.s9kp[data-zone="1"]', 3); await w.click('.s9save[data-zone="0"]'); await w.set('.s9kp[data-zone="1"]', 34);
  await settled(async () => /^Saved/.test(await said(0)));
  check(await val('s9kp', 1) === '34', L + ': a box completed while a save runs keeps the last typing (' + await val('s9kp', 1) + ')');
  await w.click('.s9save[data-zone="0"]'); await w.set('.s9kp[data-zone="0"]', 45);
  await settled(async () => /^Saved/.test(await said(0)));
  check(/not saved yet/.test(await said(0)) && await val('s9kp', 0) === '45', L + ': a box changed during its own save is kept and not called saved (' + await said(0) + ')');
  await w.set('.s9kp[data-zone="0"]', 46);
  check(await said(0) === '', L + ': typing again takes the old "Saved" away');
  await w.go(1); await w.waitFor('#step1Save'); await w.go(8); await w.waitFor('.s9kp[data-zone="2"]'); await w.E.sleep(500);
  check(await val('s9kp', 1) === '22' && await said(0) === '', L + ': leaving the step forgets what was not saved (' + await val('s9kp', 1) + ')');
}
const BAD = [[/\b[a-z]{2,}_[a-z0-9_]{2,}\b/, 'a raw key'], [/\b(NOT_DONE|CANNOT_YET|DELIBERATELY_OFF|REGRESSED|PENDING|ON_OFF|OFF_DEVICE)\b/, 'an enum word'], [/SAFETY_FLAG|ESTOP_|_FLAG\b/, 'a flag name'], [/undefined|NaN|\[object/, 'a code slip']];
async function scanWalk(w, unit, tag) {
  const L = 'scan ' + tag;
  const other = unit === 'F' ? /\u00b0C|\u2103/ : /\u00b0F|\u2109/;
  await w.nav();
  const texts = [['list', await w.ev('return document.body.innerText;')]];
  for (const id of ORDER) {
    await w.go(id); await w.E.sleep(1100);
    texts.push(['step ' + id, await w.ev('var e=document.getElementById("stepBody' + id + '"); return e ? e.innerText : "";')]);
  }
  let bad = 0;
  for (const [n, t] of texts) {
    const tt = String(t).replace(/Celsius \(.{1,3}C\)|Fahrenheit \(.{1,3}F\)/g, '');
    for (const [re, what] of BAD.concat([[other, 'the other unit']])) {
      const m = tt.match(re);
      if (m) { bad++; console.log('  ' + L + ': ' + n + ' shows ' + what + ': "' + m[0] + '" near "' + tt.slice(Math.max(0, m.index - 40), m.index + 40).replace(/\s+/g, ' ') + '"'); }
    }
  }
  check(bad === 0, L + ': no step shows a raw key, enum word, flag name or the other unit (' + texts.length + ' screens read, ' + texts.reduce((a, b) => a + String(b[1]).length, 0) + ' characters)');
}
// The clamp-meter sensor setup (step 8) on a kiln with current sensors fitted: its first screen (the widget has no run yet,
// the stand-in does not drive the clamp-meter flow) is read with the same raw-word scan, and must carry the plain words.
async function sensorScan(w, unit) {
  const L = 'scan sensor setup ' + (unit === 'F' ? 'in F' : 'in C');
  await w.h.post('/api/safety/commissioning', 'id=265&value=1&commit=1');
  await w.nav(); await w.go(7);
  let t = '';
  for (let ms = 0; ms < 20000 && !/Start the sensor setup/.test(t); ms += 300) { await w.E.sleep(300); t = String(await w.ev('var e=document.getElementById("s7CtSetupHost"); return e ? e.innerText : "";')); }
  let bad = 0;
  for (const [re, what] of BAD) { const m = t.match(re); if (m) { bad++; console.log('  ' + L + ': shows ' + what + ': "' + m[0] + '"'); } }
  check(t.length > 200 && /ONE single wire/.test(t) && /electrician/.test(t) && /Start the sensor setup/.test(t), L + ': the widget shows its plain first screen (' + t.length + ' characters)');
  check(bad === 0, L + ': no raw key, enum word, flag name or code slip in the sensor setup');
}
async function walk(unit, port, blank) {
  const label = 'comfort ' + unit + (blank ? ' blank kiln' : '');
  const w = await openWalk(exe, port, label);
  try {
    if (!blank) await ownerKiln(w.h, unit);
    if (unit === 'F' && !blank) { await nextWalk(w); await leaveWalk(w); await tzWalk(w); await estopWalk(w); await pidWalk(w); }
    await scanWalk(w, unit, (unit === 'F' ? 'in F' : 'in C') + (blank ? ' on a blank kiln' : ''));
    if (!blank) await sensorScan(w, unit);
  } catch (e) { check(false, label + ': EXCEPTION ' + e.message); console.log(e.stack); }
  finally { w.stop(); }
}
killAllEdgeProfiles();
await Promise.all([walk('F', 9346), walk('C', 9347), walk('C', 9348, true)]);
killAllEdgeProfiles();
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

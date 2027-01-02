// WIZ-A2 walks (a) one zone in F, blank to "Setup complete", (b) three zones in F with one on the safety thermocouple, the unit chosen
// in the unit step and used WITHOUT a reload, (c) two zones plus an on/off zone in C. Usage: node walk_blank.mjs <wizdrive_host.exe>
import { openWalk, check, paramsNow, zonesNow } from './edgewalk.mjs';
import { failCount } from './hostlib.mjs';
import { killAllEdgeProfiles } from './cdp.mjs';
const A1_MERGED = true;   // flip to true once WIZ-A1 is merged: the gains item ignores on/off zones, so an on/off kiln reaches Setup complete
const exe = process.argv[2];
const F = (c) => Math.round(c * 9 / 5 + 32);
async function walk(label, port, cfg) {
  const w = await openWalk(exe, port, label);
  const { h } = w;
  try {
    await h.get('/__estop?v=0');   // a blank kiln: the emergency stop is not verified
    check((await h.get('/api/readiness')).json.items.some((i) => i.key === 'estop_verified' && i.status !== 'ok'), label + ': at the start the emergency stop is not verified');
    await w.nav();
    // unit step
    await w.go(1); await w.waitFor('#step1Save');
    await w.set('#wUnit', cfg.unit); await w.click('#step1Save'); await w.done(1);
    check((await h.get('/api/status')).json.temp_unit === cfg.unit, label + ': the unit chosen in step 2 is stored (' + cfg.unit + ')');
    // zones step (id 2), no reload of the page after the unit step
    await w.go(2); await w.waitFor('#step2Save');
    const lbl = await w.ev('return window.kcUnit.label();');
    check(cfg.unit === 'F' ? /F/.test(lbl) : /C/.test(lbl), label + ': the page asks in ' + cfg.unit + ' right after the unit step, without a reload (' + lbl + ')');
    await w.set('#s2count', cfg.zones.length); await w.click('#s2rebuild'); await w.waitFor('.s2kind[data-zone="' + (cfg.zones.length - 1) + '"]');
    for (let i = 0; i < cfg.zones.length; i++) {
      const z = cfg.zones[i];
      await w.set('.s2name[data-zone="' + i + '"]', z.name);
      await w.set('.s2kind[data-zone="' + i + '"]', z.kind || 'heater');
      if (z.kind !== 'onoff') await w.set('.s2tc[data-zone="' + i + '"]', z.tc);
    }
    await w.click('#step2Save'); await w.done(2);
    const z2 = await zonesNow(h);
    check(z2.thermo_count === cfg.zones.length, label + ': zones stored (' + z2.thermo_count + ')');
    check(cfg.zones.every((z, i) => (z.kind === 'onoff') === (z2.zones[i].zone_type === 1)), label + ': on/off zones stored as on/off');
    // thermocouples (id 3)
    await w.go(3); await w.waitFor('#step3Save');
    for (let i = 0; i < cfg.zones.length; i++) {
      const z = cfg.zones[i]; if (z.kind === 'onoff' || z.tc === '8') continue;
      await w.set('.s3type[data-zone="' + i + '"]', '3');
    }
    for (let i = 0; i < cfg.zones.length; i++) {
      if (cfg.zones[i].kind === 'onoff') continue;
      await w.set('.s3tube[data-zone="' + i + '"]', '0');
    }
    await w.click('#step3Save'); await w.done(3, 40000);
    // on/off details (id 4)
    await w.go(4); await w.waitFor('#stepBody4 *');
    if (cfg.zones.some((z) => z.kind === 'onoff')) { await w.waitFor('#step4Save'); await w.click('#step4Save'); await w.done(4); }
    else {
      const t4 = await w.text('#stepBody4');
      check(/Nothing to do/i.test(t4 || ''), label + ': no on/off zone: the on/off step says nothing to do (' + (t4 || '').slice(0, 60) + ')');
    }
    // relays (id 5)
    await w.go(5); await w.waitFor('#step5Save');
    for (let i = 0; i < cfg.zones.length; i++) {
      if (!(await w.ev('return document.querySelector(".s5relaybit[data-zone=\\"' + i + '\\"]:checked") ? 1 : 0;'))) await w.set('.s5relaybit[data-zone="' + i + '"][data-bit="' + i + '"]', true);
      await w.set('.s5relaytype[data-zone="' + i + '"]', '1');
    }
    await w.click('#step5Save'); await w.done(5);
    // limits (id 6): in the chosen unit
    await w.go(6); await w.waitFor('#step6Save');
    const maxDisp = cfg.unit === 'F' ? 2000 : 1100, rampDisp = cfg.unit === 'F' ? 180 : 100;
    for (let i = 0; i < cfg.zones.length; i++) {
      if (cfg.zones[i].kind === 'onoff') { await w.set('.s6maxtemp[data-zone="' + i + '"]', maxDisp); continue; }
      await w.set('.s6maxtemp[data-zone="' + i + '"]', maxDisp); await w.set('.s6ramp[data-zone="' + i + '"]', rampDisp);
    }
    await w.click('#step6Save'); await w.done(6);
    const z6 = await zonesNow(h);
    const wantC = cfg.unit === 'F' ? (maxDisp - 32) * 5 / 9 : maxDisp;
    check(z6.zones.slice(0, cfg.zones.length).every((z) => Math.abs(z.max_temp_c - wantC) < 0.01), label + ': the limits box typed in ' + cfg.unit + ' is stored in C (' + z6.zones[0].max_temp_c + ')');
    const p6 = await paramsNow(h);
    check(Math.abs(Number(p6[260].value) - wantC) < 0.01, label + ': the board raised the safety ceiling to the highest zone limit (' + p6[260].value + ')');
    // safety (id 7)
    await w.go(7); await w.waitFor('#step7Save'); await w.waitFor('#s7AbsMax');
    const ceilTxt = await w.ev('return document.getElementById("s7AbsMax").value;');
    check(/^\s*\d/.test(ceilTxt), label + ': the safety step keeps the ceiling in a hidden value and shows it as text (' + ceilTxt + ')');
    await w.set('#s7TcType', '3'); await w.set('#s7Mains', '240'); await w.set('#s7Power', '9000'); await w.set('#s7CtInstalled', '0');
    // how the heater power is split between the heating zones (ZONEPOWER): asked with two or more heating zones only
    const heaters = cfg.zones.map((z, i) => i).filter((i) => cfg.zones[i].kind !== 'onoff');
    const splitShown = await w.ev('return document.getElementById("s7SplitWrap").style.display !== "none";');
    check(splitShown === (heaters.length >= 2), label + ': the split question is shown only with two or more heating zones (shown: ' + splitShown + ')');
    if (splitShown) {
      check((await w.ev('return document.getElementById("s7Split").value;')) === '', label + ': no answer is preselected when the board holds none');
      if (cfg.split === 'same') {
        // a change of mind: the half-typed sum of "different" must not stay in the whole-kiln box
        await w.set('#s7Split', 'diff'); await w.set('#s7ZP_' + heaters[0], '1200'); await w.set('#s7Split', 'same');
        check((await w.ev('return document.getElementById("s7Power").value + "/" + document.getElementById("s7Power").readOnly;')) === '9000/false', label + ': back from "different" the whole-kiln power is as it was');
      }
      else if (cfg.split === 'diff') {
        await w.set('#s7Split', 'diff');
        await w.set('#s7ZP_' + heaters[0], '6000'); await w.set('#s7ZP_' + heaters[1], '2500');
        check((await w.ev('return document.getElementById("s7Power").value + "/" + document.getElementById("s7Power").readOnly;')) === '8500/true', label + ': the whole-kiln box shows the sum and is read-only');
      }
    }
    await w.click('#step7Save'); await w.done(7, 30000);
    const z7 = await zonesNow(h), p7b = await paramsNow(h);
    const share = (i) => z7.zones[i].coil_power_w;
    if (cfg.split === 'same') check(heaters.every((i) => Math.abs(share(i) - 3000) < 0.05) && Number(p7b[793].value) === 9000, label + ': "the same" stores whole / heating zones for each (' + heaters.map(share).join(', ') + ')');
    else if (cfg.split === 'diff') check(Math.abs(share(heaters[0]) - 6000) < 0.05 && Math.abs(share(heaters[1]) - 2500) < 0.05 && Number(p7b[793].value) === 8500, label + ': "different" stores the typed watts and their sum (' + heaters.map(share).join(', ') + ', whole ' + p7b[793].value + ')');
    else check(heaters.every((i) => share(i) === 0) && Number(p7b[793].value) === 9000, label + ': no question, no zone power written (' + heaters.map(share).join(', ') + ')');
    check(cfg.zones.every((z, i) => z.kind !== 'onoff' || share(i) === 0), label + ': an on/off zone keeps a power of 0');
    const p7 = await paramsNow(h);
    check(Math.abs(Number(p7[260].value) - wantC) < 0.01, label + ': the safety step left the ceiling as the limits step set it (' + p7[260].value + ')');
    // emergency stop (id 11)
    await w.go(11); await w.waitFor('#step11Save');
    await h.get('/__pressed?v=1'); await w.waitFor('#s11Ack:not([disabled])', 8000); await h.get('/__pressed?v=0');
    await w.set('#s11Ack', true); await w.click('#step11Save'); await w.done(11);
    // gains (id 8): PID zones
    await w.go(8); await w.waitFor('#stepBody8 *');
    // as a person does: the numbers of every zone are typed first, then saved one by one; a save must not wipe the others
    const pid = cfg.zones.map((z, i) => i).filter((i) => cfg.zones[i].kind !== 'onoff');
    for (const i of pid) { await w.set('.s9kp[data-zone="' + i + '"]', 10 + i); await w.set('.s9ki[data-zone="' + i + '"]', 1); await w.set('.s9kd[data-zone="' + i + '"]', 2); }
    for (const i of pid) {
      await w.click('.s9save[data-zone="' + i + '"]');
      for (let t = 0; t < 20000 && !/^Saved/.test(await w.text('.s9result[data-zone="' + i + '"]') || ''); t += 200) await E_wait(w, 200);
    }
    const z8 = await zonesNow(h);
    check(pid.every((i) => z8.zones[i].pid_kp === 10 + i && z8.zones[i].pid_ki === 1 && z8.zones[i].pid_kd === 2), label + ': the numbers typed for every zone are stored, none wiped by saving another (' + pid.map((i) => z8.zones[i].pid_kp).join(', ') + ')');
    await w.done(8);   // no swallowed failure: the gains step must end Done
    await w.go(10); await w.waitFor('#step10Skip'); await w.click('#step10Skip'); await E_wait(w, 600);
    await w.go(9); await E_wait(w, 1500);
    const gateOk = await w.ev('return !!document.querySelector(".gate-complete");');
    const gateTxt = await w.ev('var g=document.querySelector(".gate"); return g ? g.innerText.slice(0,300) : "(no gate box)";');
    const openItems = (await h.get('/api/readiness')).json.items.filter((i) => i.status !== 'ok' && i.status !== 'deliberately_off').map((i) => i.key + ':' + i.status);
    const hasOnOff = cfg.zones.some((z) => z.kind === 'onoff');
    if (hasOnOff && !A1_MERGED) {
      // until WIZ-A1: readiness counts the on/off zone in "gains set" (ruling 12); the page is right to say not complete, and only that item may be open
      check(gateOk === false && openItems.length === 1 && /^autotune:/.test(openItems[0]), label + ': (A1 not merged) only the gains item is open because it still counts the on/off zone (' + openItems.join(',') + ')');
    } else {
      check(gateOk === true, label + ': the page says "Setup complete" (open items: ' + openItems.join(',') + '; gate: ' + String(gateTxt).replace(/\s+/g, ' ').slice(0, 200) + ')');
    }
  } catch (e) { check(false, label + ': EXCEPTION ' + e.message); console.log(e.stack); }
  finally { w.stop(); }
}
const E_wait = (w, ms) => w.E.sleep(ms);
killAllEdgeProfiles();
await Promise.all([walk('one zone in F', 9341, { unit: 'F', zones: [{ name: 'Top', tc: '1' }] }),
  walk('three zones in F, one on the safety thermocouple', 9342, { unit: 'F', split: 'same', zones: [{ name: 'Top', tc: '1' }, { name: 'Mid', tc: '2' }, { name: 'Bot', tc: '8' }] }),
  walk('two zones plus an on/off zone in C', 9343, { unit: 'C', split: 'diff', zones: [{ name: 'Top', tc: '1' }, { name: 'Mid', tc: '2' }, { name: 'Vent', kind: 'onoff' }] })]); // side by side: own host, own Edge port and profile each
killAllEdgeProfiles();
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

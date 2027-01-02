// WIZ-A2 walks (d) and (e) in headless Edge, loopback host only.
// (d) a fully set-up kiln (maximum 1355 C, type K, one zone on the safety thermocouple, display F): Save pressed in every step with
//     nothing changed leaves the stored configuration bit-identical, and the safety ceiling still equals the highest zone maximum.
// (e) a walk that is interrupted and resumed: a new page load starts at the first step not saved, in the shown order.
// Usage: node walk_configured.mjs <wizdrive_host.exe>
import { openWalk, check, paramsNow, zonesNow } from './edgewalk.mjs';
import { failCount } from './hostlib.mjs';
import { loadWizard, zoneFor } from './pagevm.mjs';
import { killAllEdgeProfiles } from './cdp.mjs';
const exe = process.argv[2];
const snap = async (h) => {
  const z = (await h.get('/api/zones')).json; delete z.generation;
  const p = (await h.get('/api/safety/commissioning')).json.params.map((q) => q.id + ':' + q.set + ':' + q.value).join(' ');
  return JSON.stringify(z) + '|' + p;
};
async function ownerKiln(h, shares) {
  const ctx = loadWizard(h, '', 'f');
  const d = (await h.get('/api/zones')).json;
  // three heater zones (the bottom one reads the safety thermocouple on J7, the top one sits in a ceramic tube) and an on/off
  // zone that has a thermocouple of its own (input 1): Save in every step must leave all of it as it is
  const zones = [2, 0, 2].map((m, i) => Object.assign(zoneFor(i, ['Top', 'Vent', 'Bot'][i], 1355), { control_mode: m, relay_type: 1 },
    i === 0 ? { tc_sheath_tau_s: 60 } : {}, i === 2 ? { thermo_mask: 8, tc_sheath_tau_s: 60 } : {}, i === 1 ? { zone_type: 1, thermo_mask: 2, max_ramp_c_per_hr: 0, hyst_c: 2, min_on_s: 30, min_off_s: 30 } : {}));
  await ctx.submitZonesConfig({ thermo_count: 3, relay_count: 8, max_simultaneous_relays: 3, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones }, zones);
  if (shares) {   // stored shares of the two heating zones (the on/off zone in the middle keeps 0)
    const extra = Object.keys(shares).map((i) => 'z' + i + '_coilpower=' + shares[i]);
    await ctx.submitZonesConfig({ thermo_count: 3, relay_count: 8, max_simultaneous_relays: 3, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones }, zones, extra);
    const z = (await h.get('/api/zones')).json;
    check(Object.keys(shares).every((i) => Math.abs(z.zones[i].coil_power_w - shares[i]) < 0.01) && z.zones[1].coil_power_w === 0, 'owner kiln: the stored shares are in place');
  }
  const base = [[261, 3], [266, 0], [260, 1355], [267, 60], [265, 0], [782, 240], [793, 9000], [516, 0], [257, 0], [258, 0], [259, 0], [800, 0], [801, 1], [802, 2]];
  const w = await h.post('/api/safety/commissioning', base.map(([i, v]) => 'id=' + i + '&value=' + v).join('&') + '&commit=1');
  check(w.status === 200, 'owner kiln: the safety processor values are stored');
  await h.post('/api/unit_pref', 'unit=F');
  for (const s of [0, 1, 2, 3, 4, 5, 6, 7, 8]) await ctx.postStepState(s, 'done');
  for (const i of [0, 2]) await h.post('/api/zones/pid', `zone=${i}&kp=10&ki=1&kd=0`);
  await h.get('/__estop?v=1'); await ctx.postStepState(11, 'done');
}
async function untouched(port, shares, expectSplit, tag, onlyIds) {
  const label = 'owner kiln in F, Save pressed untouched' + tag;
  const w = await openWalk(exe, port, label); const { h } = w;
  try {
    await ownerKiln(h, shares);
    const before = await snap(h);
    await w.nav();
    const ceilClean = async (what) => {
      const zz = await zonesNow(h); const top = Math.max(...zz.zones.slice(0, zz.thermo_count).map((x) => x.max_temp_c));
      const cc = Number((await paramsNow(h))[260].value);
      check(cc === top && cc === 1355, label + ': ' + what + ': ceiling ' + cc + ' = highest zone maximum ' + top);
    };
    for (const [id, btn, shown] of [[1, '#step1Save', 2], [2, '#step2Save', 3], [3, '#step3Save', 4], [4, '#step4Save', 5], [5, '#step5Save', 6], [6, '#step6Save', 7], [7, '#step7Save', 8], [11, '#step11Save', 9]]) {
      if (onlyIds && !onlyIds.includes(id)) continue;   // the stored-shares kilns press Save in the zone steps and the safety step only
      if (id === 11) {
        // M2: already verified, so the step shows the confirmation and the live line, with no tick box and no Save.
        await w.go(11); await w.waitFor('#s11Live');
        await h.get('/__pressed?v=1'); await w.E.sleep(2600); await h.get('/__pressed?v=0');
        check(await w.ev('return !document.getElementById("step11Save") && !document.getElementById("s11Ack") && !document.getElementById("s11AckWire");'), label + ': step 9 on a verified board has no tick box and no Save');
        check(/confirmation/.test(await w.text('#stepBody11') || ''), label + ': step 9 on a verified board shows the confirmation text');
        continue;
      }
      await w.go(id); await w.waitFor(btn);
      if (id === 11) { await h.get('/__pressed?v=1'); await w.waitFor('#s11Ack:not([disabled])', 8000); await h.get('/__pressed?v=0'); await w.set('#s11Ack', true); }
      if (id === 7) {
        await w.waitFor('#s7AbsMax'); await w.E.sleep(800);
        const split = await w.ev('return document.getElementById("s7SplitWrap").style.display === "none" ? "hidden" : document.getElementById("s7Split").value;');
        check(split === expectSplit, label + ': the split question shows ' + JSON.stringify(expectSplit) + ' for what the board holds (got ' + JSON.stringify(split) + ')');
      }
      const gen0 = (await zonesNow(h)).generation;
      await w.click(btn);
      for (let t = 0; t < 12; t++) { await w.answerConfirm(); await w.E.sleep(400); }
      const after = await snap(h);
      if ([2, 3, 5, 6].includes(id)) check((await zonesNow(h)).generation > gen0, label + ': step ' + shown + ' really saved (the zones generation moved), so the identical result is not an idle button');
      const err = await w.text('#step' + id + 'Err');
      if (after !== before) { const A = before.split(/[,|]/), B = after.split(/[,|]/); console.log('DIFF step ' + shown + ': ' + B.filter((x, k) => x !== A[k]).slice(0, 8).join(' ; ') + ' <- ' + A.filter((x, k) => x !== B[k]).slice(0, 8).join(' ; ')); }
      check(after === before, label + ': Save in step ' + shown + ' with nothing changed leaves the stored configuration bit-identical' + (err ? ' (page says: ' + err.slice(0, 120) + ')' : ''));
      await ceilClean('after step ' + shown);
    }
  } catch (e) { check(false, label + ': EXCEPTION ' + e.message); console.log(e.stack); }
  finally { w.stop(); }
}
async function resumed(port) {
  const label = 'interrupted and resumed';
  const w = await openWalk(exe, port, label); const { h } = w;
  try {
    await w.nav();
    await w.go(0); await w.waitFor('#step0Continue'); await w.click('#step0Continue'); await w.done(0);
    await w.go(1); await w.waitFor('#step1Save'); await w.click('#step1Save'); await w.done(1);
    await w.go(2); await w.waitFor('#step2Save');
    await w.set('.s2name[data-zone="0"]', 'Top'); await w.set('.s2tc[data-zone="0"]', '1'); await w.click('#step2Save'); await w.done(2);
    // the browser is closed in the middle of step 4 of the list (thermocouples): a new page opens at the first step not saved
    await w.nav();
    const resumeId = await w.ev('var r = pickResumeStep(latestMerged); return r && typeof r === "object" ? r.id : r;');
    check(resumeId === 3, label + ': a new page resumes at the first step not saved, in the shown order: thermocouples, id 3 (got ' + resumeId + ')');
    const done = (await h.get('/api/setup/progress')).json.steps;
    check(done[1].state === 'done' && done[2].state === 'done' && done[3].state !== 'done', label + ': the saved steps stayed saved and the next one is open');
  } catch (e) { check(false, label + ': EXCEPTION ' + e.message); console.log(e.stack); }
  finally { w.stop(); }
}
killAllEdgeProfiles();
const only = process.env.WALK_ONLY || 'abcr';   // a debugging aid: run a subset of the walks
const runs = { a: () => untouched(9344, null, '', ''), b: () => untouched(9346, { 0: 5000.04, 2: 3999.96 }, 'diff', ' (shares stored)', [5, 6, 7]),
  c: () => untouched(9347, { 0: 4500 }, '', ' (one share stored, one 0)', [5, 6, 7]), r: () => resumed(9345) };
for (const k of ['a', 'b', 'c', 'r']) if (only.includes(k)) await runs[k]();   // one after the other: the other walks of the check run side by side already
killAllEdgeProfiles();
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

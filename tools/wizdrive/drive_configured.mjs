// WIZ2-R1: a kiln that is ALREADY set up. Opening and saving a wizard step without touching anything must change nothing that is stored,
// in C and in F, with control modes 2/0/2, with current sensors mapped, with a map and no sensors, and from an older firmware's wizard
// progress (steps 4 and 7 never marked done). Runs the page's own functions (step 4 choice and zone list, step 7 fill/read/commit with the
// confirm box and read-back) against the real handlers and the fake safety processor. Typed values in F (M2) are checked as well.
// Usage: node drive_configured.mjs <wizdrive_host.exe>
import { startHost, check, failCount } from './hostlib.mjs';
import { loadWizard, zoneFor, evalIn } from './pagevm.mjs';
const exe = process.argv[2];
const snap = async (h) => {
  const z = (await h.get('/api/zones')).json; delete z.generation;
  const p = (await h.get('/api/safety/commissioning')).json.params.map((q) => q.id + ':' + q.set + ':' + q.value).join(' ');
  return { z: JSON.stringify(z), p };
};
const post = (h, pairs) => h.post('/api/safety/commissioning', pairs.map(([i, v]) => 'id=' + i + '&value=' + v).join('&') + '&commit=1');
async function scenario(label, o) {
  for (const unit of ['c', 'f']) {
    const L = label + ' (' + unit.toUpperCase() + ')';
    const h = await startHost(exe);
    try {
      await h.get('/__pico_refetch');
      const ctx = loadWizard(h, '', unit);
      const d = (await h.get('/api/zones')).json;
      // ruling 1: the one ceiling is the highest zone maximum, as the board keeps it; this kiln's zone maxima equal it
      const MAX = o.max || 1300;
      const zones = o.modes.map((m, i) => Object.assign(zoneFor(i, 'Zone' + (i + 1), MAX), { control_mode: m }, (o.j7 && i === 2) ? { thermo_mask: 8 } : {}));
      await ctx.submitZonesConfig({ thermo_count: 3, relay_count: 8, max_simultaneous_relays: 3, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones }, zones);
      const base = [[261, 3], [266, 0], [260, MAX], [267, 0], [265, o.ct], [782, 208], [793, 9000], [516, 33.3], [257, 0], [258, 0], [259, 0], [800, o.map[0]], [801, o.map[1]], [802, o.map[2]]];
      if (o.ct) base.push([262, 0], [263, 1], [264, 2]);
      let w = await post(h, base);
      if (o.ct) w = await post(h, [[794, 11.5], [795, 12.5], [796, 13.5]]);   // after the map: a map that moves a zone clears its normal current
      check(w.status === 200 && w.json && w.json.ok, L + ': set up as on /settings/zones and /safety/commissioning ' + w.text.slice(0, 80));
      const before = await snap(h);
      // ceiling comparison: the stored safety ceiling and the highest zone maximum stay identical after every step (config_divergence is exact)
      const ceilingClean = async (what) => {
        const zz = (await h.get('/api/zones')).json; const top = Math.max(...zz.zones.slice(0, zz.thermo_count).map((x) => x.max_temp_c));
        const cc = Number((await h.get('/api/safety/commissioning')).json.params.find((p) => p.id === 260).value);
        check(cc === top && cc === MAX, L + ': ' + what + ': safety ceiling ' + cc + ' equals the highest zone maximum ' + top + ' (exact)');
      };
      await ceilingClean('as set up');
      check(/"control_mode":2/.test(before.z) && (o.modes.indexOf(0) < 0 || /"control_mode":0/.test(before.z)), L + ': stored modes are ' + o.modes.join('/'));
      // older firmware's progress: steps 0 to 3 done, 4 and 7 never marked; the page shows them done because readiness is ok
      for (let s = 0; s <= 3; s++) await ctx.postStepState(s, 'done');
      const items = (await h.get('/api/readiness')).json.items; const by = {}; items.forEach((i) => { by[i.key] = i; });
      const prog = (await h.get('/api/setup/progress')).json; ctx.__by = by; ctx.__prog = prog;
      const st = evalIn(ctx, 'WIZARD_STEPS.map(function (s) { return s.id + ":" + computeStepState(s, __prog.steps[s.id], __by).state; }).join(" ")');
      // ruling 5: set on another page but never saved here is "check", not done; saving it makes it done
      check(/4:check/.test(st) && /0:done 1:done 2:done 3:done/.test(st), L + ': the older progress shows step 4 as "Already set, please check" (' + st + ')');
      await ctx.postStepState(4, 'done');
      const prog2 = (await h.get('/api/setup/progress')).json; ctx.__prog = prog2;
      const st2 = evalIn(ctx, 'WIZARD_STEPS.map(function (s) { return s.id + ":" + computeStepState(s, __prog.steps[s.id], __by).state; }).join(" ")');
      check(/4:done/.test(st2), L + ': after saving, step 4 is done (' + st2 + ')');
      // steps 2, 3, 5, 6: the whole-page zone save with every zone echoed back
      for (const step of [2, 3, 5, 6]) {
        const cur = (await h.get('/api/zones')).json;
        const dc = Object.assign({}, cur); const mz = cur.zones.slice(0, cur.thermo_count).map((x) => Object.assign({}, x));
        await ctx.submitZonesConfig(dc, mz, []);
        const a = await snap(h);
        check(a.z === before.z && a.p === before.p, L + ': an untouched save of step ' + step + ' changes nothing stored');
        await ceilingClean('after step ' + step);
      }
      // step 4: stored 0 next to modes that are set must be chosen; after the choice (as stored) nothing changes
      const d4 = (await h.get('/api/zones')).json;
      const anyMode = d4.zones.slice(0, 3).some((z) => z.zone_type !== 1 && z.control_mode > 0);
      const picks = d4.zones.slice(0, 3).map((z) => ctx.step4ModeChoiceFor(z, false, anyMode));
      check(picks.every((p, i) => (o.modes[i] === 0 ? p === '' : p === '2')), L + ': step 4 open: a zone at Off next to others is not preselected, the others show On (' + picks.join(',') + ')');
      const needChoice = picks.indexOf('') >= 0;
      check(needChoice === (o.modes.indexOf(0) >= 0), L + ': the page refuses to save step 4 until the Off zone is chosen');
      const picksDone = d4.zones.slice(0, 3).map((z) => ctx.step4ModeChoiceFor(z, true, anyMode));
      const live = ctx.step4BuildLiveZones(d4.zones, 3, (i) => ({ type: 0, mode: picksDone[i] }));
      await ctx.submitZonesConfig(d4, live);
      const a4 = await snap(h);
      check(a4.z === before.z && a4.p === before.p, L + ': saving step 4 with the choices as stored (Off stays Off) changes nothing');
      await ceilingClean('after step 4');
      // step 7: fill the form from the stored values, read it back, save with the page's own commit
      const fresh = (await h.get('/api/safety/commissioning')).json.params; const byId = {}; fresh.forEach((p) => { byId[p.id] = p; });
      const topo = ctx.step7FillLoaded(byId);
      const f = ctx.step7ReadFields();
      const v = ctx.validateStep7(f, [MAX, MAX, MAX]);
      check(v.valid, L + ': step 7 untouched is valid ' + v.errors.join(' | ').slice(0, 120));
      const n0 = ctx.__confirms.length;
      const r7 = await ctx.step7Commit(f, topo, () => {});
      check(r7.ok && ctx.__confirms.length === n0, L + ': step 7 untouched is saved without a confirm box (' + r7.message.slice(0, 60) + ')');
      const a7 = await snap(h);
      check(a7.z === before.z && a7.p === before.p, L + ': an untouched save of step 7 leaves every zone and safety value identical');
      await ceilingClean('after step 7');
      check(!ctx.step7BuildBodyPairs(f, topo, byId).some((p) => p.id === 260), L + ': step 7 does not send the ceiling (ruling 1)');
      if (o.ct === 0) {
        // switching to "no sensors" on a board that has a map keeps it; no write of 800-802
        const w0 = ctx.step7BuildBodyPairs(f, topo, byId).filter((p) => p.id >= 800 && p.id <= 802);
        check(w0.length === 0, L + ': "no current sensors" does not write the zone channel map (' + w0.length + ' pairs)');
      }
      if (unit === 'f') {
        // typed in F: rate guard 40 and 60 per minute, offset 3 F: each is read back at 6 digits (M2); the ceiling box is read-only
        for (const [ceil, rate] of [[MAX, 40], [MAX, 60]]) {
          ctx.step7FillLoaded(byId);
          const e = (id) => ctx.document.getElementById(id);
          e('s7MaxRate').value = String(rate); e('s7TcOffset').value = '3';
          const ft = ctx.step7ReadFields();
          const rt = await ctx.step7Commit(ft, topo, () => {});
          const sp = (await h.get('/api/safety/commissioning')).json.params; const g = (id) => Number(sp.find((p) => p.id === id).value);
          check(rt.ok, L + ': typed ' + rate + ' per min is accepted, not reported as failed (' + rt.message.slice(0, 70) + ')');
          check(g(260) === MAX && Math.abs(g(516) - rate * 5 / 9) < 0.01 && Math.abs(g(266) - 3 * 5 / 9) < 0.01, L + ': the stored values are the converted ones (' + g(260) + ' ' + g(516) + ' ' + g(266) + ')');
        }
      }
      // an old rate guard under 15 is told what to do
      if (unit === 'c' && o.ct === 1) {
        await post(h, [[516, 10]]);
        const fr = (await h.get('/api/safety/commissioning')).json.params; const bi = {}; fr.forEach((p) => { bi[p.id] = p; });
        ctx.step7FillLoaded(bi); const vf = ctx.validateStep7(ctx.step7ReadFields(), [1200]);
        check(!vf.valid && /switch it off/.test(vf.errors.join(' ')) && /from 15/.test(vf.errors.join(' ')), L + ': an old rate guard of 10 is refused with the choice off or at least 15');
      }
      // M4: a heater zone that is switched off is named by the readiness item; not_done only while step 4 carries the "zone added" mark
      const cm0 = (await h.get('/api/readiness')).json.items.find((i) => i.key === 'control_mode');
      const offN = o.modes.map((m, i) => (m === 0 ? i + 1 : 0)).filter((x) => x);
      check(offN.length === 0 ? /3 of 3 zones can heat/.test(cm0.detail) : (cm0.status === 'ok' && new RegExp('^Zone ' + offN[0] + ' is switched off and will not heat$').test(cm0.detail)), L + ': readiness names a switched-off zone, ok without the mark (' + cm0.status + ' ' + cm0.detail + ')');
      await ctx.postStepState(4, 'pending', 'zone added');
      const cm1 = (await h.get('/api/readiness')).json.items.find((i) => i.key === 'control_mode');
      check(offN.length === 0 ? cm1.status === 'ok' : cm1.status === 'not_done', L + ': with the "zone added" mark an Off zone makes the item not_done (' + cm1.status + ')');
      await ctx.postStepState(4, 'done');
      const cm2 = (await h.get('/api/readiness')).json.items.find((i) => i.key === 'control_mode');
      check(cm2.status === 'ok', L + ': once step 4 is saved again the item is ok (' + cm2.status + ')');
    } catch (e) { console.log('EXCEPTION ' + L + ' ' + e.stack); process.exitCode = 1; } finally { h.stop(); }
  }
}
await scenario('modes 2/0/2, no sensors', { modes: [2, 0, 2], ct: 0, map: [0, 1, 2] });
await scenario('modes 2/0/2, sensors mapped 1/2/0', { modes: [2, 0, 2], ct: 1, map: [1, 2, 0] });
await scenario('modes 2/2/2, no sensors but a stored map 1/2/0', { modes: [2, 2, 2], ct: 0, map: [1, 2, 0] });
// the owner-like kiln: maximum 1355 C (above the old 1350 line), type K, one zone on the safety thermocouple
await scenario('modes 2/2/2, max 1355, zone 3 on the safety thermocouple', { modes: [2, 2, 2], ct: 0, map: [0, 1, 2], max: 1355, j7: true });
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

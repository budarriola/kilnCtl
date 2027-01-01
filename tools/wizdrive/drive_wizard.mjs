// WIZDRIVE step 3: blank board to a start, through the real zones, safety commissioning, PID, readiness and start handlers, with a small
// fake safety processor behind the real safety_cfg_store/write code (firmware/KilnFW/App/test/wizdrive_pico_fake.c) and a stand-in executor.
// Usage: node drive_wizard.mjs <wizdrive_host.exe> [verbose]
import { startHost, check, failCount } from './hostlib.mjs';
import { loadWizard, zoneFor, evalIn } from './pagevm.mjs';
const A1_MERGED = true;   // flip to true once WIZ-A1 (board side) is merged: one-zone guard_cross_zone deliberately_off, guard_max_ramp item, boolean blocks_start
const exe = process.argv[2]; const verbose = process.argv[3] === 'verbose';
const notOk = async (h) => (await h.get('/api/readiness')).json.items.filter((i) => i.status !== 'ok' && i.status !== 'deliberately_off').map((i) => i.key + ':' + i.status);
async function stepStates(h) {
  const ctx = loadWizard(h);
  const items = (await h.get('/api/readiness')).json.items; const by = {}; items.forEach((i) => { by[i.key] = i; });
  const prog = (await h.get('/api/setup/progress')).json;
  ctx.__by = by; ctx.__prog = prog;
  return evalIn(ctx, 'WIZARD_STEPS.map(function (s) { var r = computeStepState(s, __prog.steps[s.id], __by); return s.id + ":" + r.state; }).join(" ")');
}
const unsetPico = async (h) => (await h.get('/api/safety/commissioning')).json.params.filter((p) => !p.set).map((p) => p.name);
async function scenario(label, o) {
  const h = await startHost(exe);
  try {
    await h.get('/__pico_refetch');
    const d = (await h.get('/api/zones')).json;
    const ctx = loadWizard(h);
    const zones = []; for (let i = 0; i < o.n; i++) { const z = zoneFor(i, 'Zone' + (i + 1), 0); if (o.j7 && i === o.n - 1) z.thermo_mask = 8; zones.push(z); }
    await ctx.submitZonesConfig({ thermo_count: o.n, relay_count: 8, max_simultaneous_relays: o.n, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones }, zones);
    const z1 = (await h.get('/api/zones')).json;
    check(z1.thermo_count === o.n, label + ': zones saved (' + z1.thermo_count + ')');
    // step 4: the page's own choice and save code. A blank board has every zone at control mode OFF; the page preselects On
    const d4 = (await h.get('/api/zones')).json;
    check(d4.zones.slice(0, o.n).every((z) => z.control_mode === 0), label + ': a blank board starts with every zone at mode OFF');
    const anyMode = d4.zones.slice(0, o.n).some((z) => z.control_mode > 0);
    check(!anyMode, label + ': on a blank board no heater zone has a mode, so the page preselects On');
    const live = ctx.step4BuildLiveZones(d4.zones, o.n, (i) => ({ type: 0, mode: o.off ? '0' : ctx.step4ModeChoiceFor(d4.zones[i], false, anyMode) }));
    await ctx.submitZonesConfig(d4, live);
    const z4 = (await h.get('/api/zones')).json;
    const wantMode = o.off ? 0 : 2;
    // M2: switching a zone from Off to On is listed in the confirm box; with every zone Off and step 4 never done On is preselected
    const lines4 = ctx.step4ModeConfirmLines(d4.zones, live, o.n);
    const names4 = o.n === 1 ? 'Zone 1' : (o.n === 2 ? 'Zones 1 and 2' : 'Zones 1, 2 and 3');
    check(o.off ? lines4.length === 0 : (lines4.length === 1 && lines4[0] === names4 + ': temperature control switched on (it was off)'), label + ': the confirm box lists the zones switched On (' + JSON.stringify(lines4) + ')');
    check(o.off || ctx.step4ModeChoiceFor(d4.zones[0], true, false) === '0', label + ': with step 4 done the same stored Off stays Off');
    check(z4.zones.slice(0, o.n).every((z) => z.control_mode === wantMode), label + ': step 4 saved control mode ' + wantMode + ' for every heater zone (' + z4.zones.slice(0, o.n).map((z) => z.control_mode) + ')');
    // step 6 (limits) comes after step 4: until then a zone's maximum temperature is 0, as on a real board
    const z6 = (await h.get('/api/zones')).json;
    check(z6.zones.slice(0, o.n).every((z) => z.max_temp_c === 0), label + ': before step 6 every zone maximum temperature is 0 (' + z6.zones.slice(0, o.n).map((z) => z.max_temp_c) + ')');
    const live6 = z6.zones.slice(); for (let i = 0; i < o.n; i++) live6[i] = Object.assign({}, z6.zones[i], { max_temp_c: 1200 });
    await ctx.submitZonesConfig(z6, live6);
    // step 7: the pairs the page's Stage & commit posts (built by the page's own function, with the values it pre-fills)
    const f7 = { tcType: 3, tcOffsetC: 0, absMaxTempC: 1300, tcSheath: 'bare', tcSheathTauS: 0, ctInstalled: o.ct ? 1 : 0, ctTopology: o.ct ? 0 : -1,
      mainsV: evalIn(ctx, 'STEP7_MAINS_SUGGESTED_V'), powerW: 10000, maxRateCPerMin: 0 };
    check(evalIn(ctx, 'validateStep7').call(null, f7, [1200]).valid, label + ': the page accepts the pre-filled step 7 values');
    // M3: values not read from the safety processor yet (link just came up, or no link) are never written; "not set" is a different answer
    for (const [q, why] of [['up=1&peer=0', 'link up, peer version not known yet'], ['up=0', 'link down']]) {
      await h.get('/__link?' + q);
      const cc0 = (await h.get('/api/safety/commissioning')).json;
      check(!evalIn(ctx, 'step7ValuesRead').call(null, cc0), label + ': ' + why + ': the page counts the values as not read (link_up ' + cc0.link_up + ', reliable ' + cc0.unset_reporting_reliable + ')');
      const before7 = JSON.stringify((await h.get('/api/safety/commissioning')).json.params);
      const refused7 = await ctx.step7Commit(f7, null, () => {});
      check(refused7 && refused7.ok === false && /not read the safety processor/.test(refused7.message), label + ': ' + why + ': step 7 writes nothing and says so (' + (refused7 && refused7.message || '').slice(0, 70) + ')');
      check(JSON.stringify((await h.get('/api/safety/commissioning')).json.params) === before7 && ctx.__confirms.length === 0, label + ': ' + why + ': nothing stored changed, no confirm box');
    }
    await h.get('/__link?up=1');
    const cc1 = (await h.get('/api/safety/commissioning')).json;
    check(evalIn(ctx, 'step7ValuesRead').call(null, cc1), label + ': link up and reliable: the values count as read, "not set" is a real answer (link_up ' + cc1.link_up + ')');
    const res7 = await ctx.step7Commit(f7, null, () => {});
    let r;
    check(res7 && res7.ok, label + ': step 7 save (the page\'s own commit and read-back) accepted: ' + (res7 && res7.message || '').slice(0, 100));
    check(ctx.__confirms.length === 1 && /Supply voltage: 240 V/.test(ctx.__confirms[0]), label + ': the confirm box lists the pre-filled mains voltage (' + ctx.__confirms.length + ' box)');
    const rd7 = (await h.get('/api/readiness')).json.items.find((i) => i.key === 'safety_commissioned');
    if (o.ct) {
      // CTs fitted: the clamp-meter CT setup (not step 7's form) still has to write gains, normal currents and the zone map
      const un = await unsetPico(h);
      check(un.length > 0 && un.every((n) => /^(ct_channel_map|i_normal_a|zone_ct_channel)/.test(n)), label + ': with CTs fitted only the CT-setup fields are left for the clamp-meter step (' + un.join(',') + ')');
    } else {
      check(rd7 && rd7.status === 'ok', label + ': after step 7 readiness safety_commissioned is ok (' + (rd7 && rd7.status + ' ' + rd7.detail) + ')');
    }
    if (verbose) console.log('  steps after 7:', await stepStates(h));
    if (verbose) console.log('  after step 7 not ok:', JSON.stringify(await notOk(h)), 'unset:', JSON.stringify(await unsetPico(h)));
    // step 8: gains by hand for every zone
    for (let i = 0; i < o.n; i++) { r = await h.post('/api/zones/pid', `zone=${i}&kp=10&ki=1&kd=0`); check(r.status === 200, label + ': gains zone ' + i + ' ' + r.text.slice(0, 60)); }
    if (verbose) console.log('  after step 8 not ok:', JSON.stringify(await notOk(h)), '\n  steps:', await stepStates(h));
    // reload in the middle: step 3 marked done, then a NEW page instance reads the same state back
    const pr = await ctx.postStepState(2, 'done');
    check(pr && pr.ok, label + ': the page saves step 3 as done (' + JSON.stringify(pr && pr.body).slice(0, 60) + ')');
    const again = await stepStates(h);
    check(/2:done/.test(again), label + ': after a reload step 3 is still done (' + again.slice(0, 60) + ')');
    const prof = (await h.get('/api/profiles')).json;
    const id = (prof.profiles || prof)[0].id;
    const bad = await h.post('/api/profile_exec/start', 'id=abc');
    check(bad.status === 400, label + ': a start without a valid id is refused (' + bad.status + ')');
    // the readiness interlock in the start handler: an unconfirmed e-stop refuses, naming the item; confirming it lets the start through
    await h.get('/__estop?v=0');
    const blocked = await h.post('/api/profile_exec/start', 'id=' + id);
    check(blocked.status === 409 && blocked.json && blocked.json.readiness_item === 'estop_verified', label + ': start refused while the e-stop is not confirmed (' + blocked.status + ' ' + blocked.text.slice(0, 90) + ')');
    await h.get('/__estop?v=1');
    if (o.ct) {
      // CTs fitted: a real safety processor refuses heat until CT setup has written the map and the gains
      const refused0 = await h.post('/api/profile_exec/start', 'id=' + id);
      check(refused0.status !== 200 && /not commissioned/.test(refused0.text), label + ': CTs fitted and no CT setup yet: the safety processor refuses heat (' + refused0.status + ' ' + refused0.text.slice(0, 70) + ')');
      const cc = (await h.get('/api/safety/commissioning')).json.params.filter((p) => !p.set);
      const body = cc.map((p) => 'id=' + p.id + '&value=' + (/(?:zone_ct_channel|ct_channel_map)\[(\d)\]/.exec(p.name) ? /\[(\d)\]/.exec(p.name)[1] : 10)).join('&') + '&commit=1';
      const rr = await h.post('/api/safety/commissioning', body);   // stand-in for CT setup (the clamp-meter flow is not driven)
      check(rr.status === 200 && rr.json && rr.json.ok, label + ': stand-in for CT setup writes the map and normal currents');
    }
    // the all-zones autotune start, real handler and real exclusion rule (the rest of the engine is a stand-in)
    const at = await h.post('/api/autotune/start', 'scope=all');
    const atMask = Number((await h.get('/__at_started')).text);
    if (o.off) {
      check(at.status === 400 && /no zone can be tuned/.test(at.text) && /zone 1 control mode is off/.test(at.text) && atMask === 0, label + ': autotune start with every zone Off is refused naming the reason (' + at.status + ' ' + at.text.slice(0, 100) + ')');
    } else {
      check(at.status === 200 && atMask === (1 << o.n) - 1, label + ': autotune start after the wizard alone accepts every heater zone (' + at.status + ' ' + at.text.slice(0, 80) + ' mask ' + atMask + ')');
    }
    if (o.off) {
      const refused = await h.post('/api/profile_exec/start', 'id=' + id);
      check(refused.status !== 200 && /control mode OFF/.test(refused.text), label + ': a start with every zone chosen Off is refused with the executor\'s reason (' + refused.status + ' ' + refused.text.slice(0, 90) + ')');
      return { h };
    }
    // double click: two starts at once, one runs
    const two = await Promise.all([h.post('/api/profile_exec/start', 'id=' + id), h.post('/api/profile_exec/start', 'id=' + id)]);
    const okc = two.filter((t) => t.status === 200).length;
    check(okc === 1 && two.length === 2, label + ': double click gives exactly one accepted start (' + two.map((t) => t.status).join('/') + ') [stand-in executor]');
    const left = await notOk(h);
    check(!left.some((k) => (o.ct ? /^control_mode:/ : /^(control_mode|safety_commissioned):/).test(k)), label + ': the wizard leaves neither control_mode nor safety_commissioned open (' + left.join(', ') + ')');
    // an unfinished checklist fails the drive: save every step the way the page does, then the page's own gate must say "Setup complete"
    for (const sid of [0, 1, 2, 3, 4, 5, 6, 7, 8, 11]) await ctx.postStepState(sid, 'done');
    await ctx.postStepState(10, 'skipped', 'login left off');
    const rdy = (await h.get('/api/readiness')).json;
    const zi = evalIn(ctx, 'zonesInfoFrom').call(null, (await h.get('/api/zones')).json);
    ctx.__rd = evalIn(ctx, 'normaliseReadiness').call(null, rdy, zi); ctx.__prog = (await h.get('/api/setup/progress')).json; ctx.__zi = zi;
    const gate = evalIn(ctx, 'computeCompleteness(mergeAllSteps(__prog, __rd, __zi), __rd)');
    check(gate.complete === true, label + ': the checklist is finished and the page says Setup complete (' + JSON.stringify((gate.reasons || []).map((x) => x.text)).slice(0, 200) + ')');
    const oneZone = o.n === 1;
    const gcz = rdy.items.find((i) => i.key === 'guard_cross_zone');
    // A1_MERGED: the board side (WIZ-A1) reports the cross-zone guard of a one-zone kiln as deliberately off. Until that is merged the page
    // does it itself (normaliseReadiness); flip A1_MERGED to true at the merge so the board's own answer is required.
    check(!oneZone || !A1_MERGED || gcz.status === 'deliberately_off', label + ': one zone: the board reports the cross-zone guard deliberately off' + (A1_MERGED ? '' : ' (not required yet, A1_MERGED is false)'));
    if (o.n >= 1) notes.add(label + ' | start accepted with these readiness items still open: ' + left.join(', '));
    return { h };
  } catch (e) { console.log('EXCEPTION ' + label + ' ' + e.stack); process.exitCode = 1; }
}
const notes = new Set();
for (const [k, o] of Object.entries({ 'one zone, no CT': { n: 1, ct: false }, 'three zones, no CT': { n: 3, ct: false }, 'three zones, CT fitted': { n: 3, ct: true }, 'two zones, safety TC as zone 2': { n: 2, ct: false, j7: true }, 'one zone, control chosen Off': { n: 1, ct: false, off: true } })) {
  const x = await scenario(k, o); if (x) x.h.stop();
}
notes.forEach((n) => console.log('NOTE: ' + n));
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

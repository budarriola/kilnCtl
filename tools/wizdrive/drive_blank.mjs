// WIZDRIVE H1 on a run: a blank board, and a board after the REAL factory reset, take their first zone save (one and three zones)
// through the wizard page's own submitZonesConfig(). Usage: node drive_blank.mjs <wizdrive_host.exe>
import { startHost, check, failCount } from './hostlib.mjs';
import { loadWizard, zoneFor } from './pagevm.mjs';
const exe = process.argv[2];
async function firstSave(h, n, label) {
  let r = await h.get('/api/zones');
  const d = r.json;
  check(d.timing_profiles && d.timing_profiles.length === 1 && d.timing_profiles[0].name === 'Default', label + ': GET lists the Default profile ' + JSON.stringify((d.timing_profiles || []).map((t) => t.name)));
  const ctx = loadWizard(h);
  const zones = []; for (let i = 0; i < n; i++) zones.push(zoneFor(i, 'Zone' + (i + 1), 0));
  const data = { thermo_count: n, relay_count: 8, max_simultaneous_relays: n, continue_on_zone_trip: false, timing_profiles: d.timing_profiles, zones };
  let res; try { res = await ctx.submitZonesConfig(data, zones); } catch (e) { res = { ok: false, status: 0, err: String(e) }; }
  const after = (await h.get('/api/zones')).json;
  check(after.thermo_count === n && after.zones.length >= n && after.zones[0].name === 'Zone1', label + ': first save accepted with ' + n + ' zone(s) (thermo_count ' + after.thermo_count + ')' + (res && res.err ? ' ' + res.err : ''));
  return after;
}
for (const n of [1, 3]) {
  const h = await startHost(exe);
  try {
    await firstSave(h, n, 'new board');
    // factory reset through factory_reset_execute(), then the same save again
    const fr = await h.get('/__factory_reset');
    check(fr.json && (fr.json.err === 0 || fr.json.err === -1001) && fr.json.tp === 1, 'factory reset ran, erase done (-1001 = the host has no reboot task) ' + fr.text);
    const z = (await h.get('/api/zones')).json;
    check(z.thermo_count === 0, 'after the reset no zones are left (thermo_count ' + z.thermo_count + ')');
    await firstSave(h, n, 'after factory reset');
  } catch (e) { console.log('EXCEPTION ' + e.stack); process.exitCode = 1; }
  const lg = h.log(); h.stop();
  if (failCount()) console.log(lg.split('\n').slice(-15).join('\n'));
}
if (failCount()) { console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

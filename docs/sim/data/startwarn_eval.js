// startwarn evaluation (docs/sim/CAPG4_STUDY.md, startwarn section). Runs the page's own computeSlowKilnWarn / slowKilnModelAt (sliced out of
// main_page.html) on each harness row's stored models: the RXZ lines of the row's plant file (g1slow_plants/R_<variant>_<ctot>.txt) and the plan's
// segments (RXPROF line). A row's stored model is that of the UNPERTURBED kiln: the perturbations (thermal mass, weak element, gains, seeds, start) change
// the plant, never the stored model. brtf6slow rows have no RXZ of their own (phase 1 row, fixed gains): their stored model is the slow plant's R_2_22000.
// usage: node startwarn_eval.js [rateFrac] > rows.csv     (prints one CSV row per harness row: set,label,cap,end,cones,frac_max,zone,tempC,frac per zone)
'use strict';
const fs = require('fs'), vm = require('vm'), path = require('path');
const here = __dirname;
const SRC = fs.readFileSync(path.join(here, '../../../firmware/KilnFW/App/drivers/http/main_page.html'), 'utf8');
const a = SRC.indexOf('var SLOWKILN_RATE_FRAC'), b = SRC.indexOf('function slowKilnBodyHtml');
const ctx = {Math, isFinite, Number};
vm.createContext(ctx);
vm.runInContext(SRC.slice(a, b), ctx);
const rateFrac = process.argv[2] ? parseFloat(process.argv[2]) : null;
if (rateFrac) vm.runInContext('SLOWKILN_RATE_FRAC = ' + rateFrac, ctx);

function load(file) {
  const t = fs.readFileSync(path.join(here, 'g1slow_plants', file), 'latin1').split(/\r?\n/);
  const zones = [], diags = [], profs = {};
  for (const l of t) {
    let m;
    if ((m = /^RXZ (\d) (.*)$/.exec(l))) {
      const w = m[2].split(/\s+/), o = {};
      for (let i = 0; i + 1 < w.length; i += 2) o[w[i]] = parseFloat(w[i + 1]);
      const zi = +m[1];
      zones[zi] = {name: 'Z' + zi, zone_type: 0, relay_mask: 1, control_mode: 2, model_k_dc: o.ffon ? o.k : 0, model_tau_s: o.ffon ? o.tau : 0,
                   model_dead_time_s: o.ffon ? o.dead : 0, max_temp_c: 1300};
      diags[zi] = {loss_source: o.fzon ? o.lsrc : 0, loss_alpha: o.alpha, loss_beta: o.beta, loss_t_amb_c: o.tamb, loss_t_lo_c: o.tlo, loss_t_hi_c: o.thi,
                   model_fit_temp_c: o.fit_t, model_fit_ambient_c: o.fit_a};
    } else if ((m = /^RXPROF (\d+) .*\| (.*) \| (.*)$/.exec(l))) {
      const nums = m[2].trim().split(/\s+/).map(Number), segs = [];
      for (let i = 0; i + 2 < nums.length; i += 3) segs.push({seg_kind: 0, ramp_c_per_hr: nums[i], target_c: nums[i + 1], dwell_min: nums[i + 2] / 60});
      profs[+m[1]] = {name: m[3], segs};
    }
  }
  return {zones, diags, profs};
}
function csv(f) { return fs.readFileSync(path.join(here, f), 'utf8').split(/\r?\n/).filter(Boolean).slice(1).map((l) => l.split(',')); }

const rows = [];
function add(set, label, plantFile, prof, cap, end, cones) {
  const L = load(plantFile), p = L.profs[prof];
  const pd = {zone_mask: 7, segments: p.segs};
  ctx.Z = L.zones; ctx.D = L.diags; ctx.P = pd;
  const per = [];
  for (let zi = 0; zi < 3; zi++) {
    ctx.one = [L.zones[zi]]; ctx.oned = [L.diags[zi]];
    // one zone at a time, threshold 0, so the fraction of every zone is reported
    ctx.pdz = {zone_mask: 1, segments: p.segs};
    const r = vm.runInContext('(function(){var s=SLOWKILN_BUDGET_FRAC;SLOWKILN_BUDGET_FRAC=0;var w=computeSlowKilnWarn(one,oned,pdz,undefined,100,20);SLOWKILN_BUDGET_FRAC=s;return w;})()', ctx);
    per.push(r ? {f: r.frac, t: r.tempC || 0} : {f: 0, t: 0});
  }
  const mx = per.reduce((m, x, i) => (x.f > m.f ? {f: x.f, t: x.t, z: i} : m), {f: -1, t: 0, z: 0});
  rows.push({set, label, cap, end, cones, f: mx.f, z: mx.z, t: mx.t, per});
}
// brtf6slow set: stored model = the unperturbed slow plant (R_2_22000), plan RXPROF 5 (BRTF6); nominal row: R_0_22000
for (const r of csv('capg4b_A_pert_dev.csv')) {
  if (r[1] === 'refused') continue;
  const cap = /(^|\+)3(\+|$)/.test(r[r.length - 1]);
  add('brtf6slow', r[0], r[0] === 'nominal' ? 'R_0_22000.txt' : 'R_2_22000.txt', 5, cap, r[1], r.slice(3, 6).join('/'));
}
for (const r of csv('capg4b_A_alt21_dev.csv')) {
  const cap = /(^|\+)3(\+|$)/.test(r[r.length - 1]);
  add('C6IRED400', r[0], 'R_2_33000.txt', 21, cap, r[1], r.slice(3, 6).join('/'));
}
// the 48-row matrix: capg4_matrix_dev.csv (cones) joined with capg4_matrix_dev_releases.txt ("3m1" = reason 3)
const rel = {};
for (const l of fs.readFileSync(path.join(here, 'capg4_matrix_dev_releases.txt'), 'utf8').split(/\r?\n/).filter(Boolean)) {
  const m = /^(\d)_(\d+)_(\d+)\.txt\s*(\S*)\s*(\S*)$/.exec(l);
  if (m) rel[m[1] + '_' + m[2] + '_' + m[3]] = m[4];
}
const PIDX = {C10COOL60: 11, C10COOL150: 12, C10RPL: 13, C6DHSC: 18, C5DHSC: 19, QICA: 20, C6IRED: 21, FSCG1: 22};
for (const r of csv('capg4_matrix_dev.csv')) {
  const m = /^(\w+)_v(\d)_(\d+)$/.exec(r[0]);
  const key = m[2] + '_' + m[3] + '_' + PIDX[r[1]];
  const cap = /(^|\+)3m/.test(rel[key] || '');
  add('matrix48', r[0], 'R_' + m[2] + '_' + m[3] + '.txt', PIDX[r[1]], cap, r[2], r.slice(4, 7).join('/'));
}
if (require.main === module) {
  console.log('set,label,cap_path,end,cones,frac_max,zone,tempC,frac_z0,frac_z1,frac_z2');
  for (const r of rows) console.log([r.set, r.label, r.cap ? 1 : 0, r.end, r.cones, r.f.toFixed(3), r.z, r.t.toFixed(0), ...r.per.map((x) => x.f.toFixed(3))].join(','));
}
module.exports = {rows};

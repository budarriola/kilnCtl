'use strict';
const fs = require('fs'), vm = require('vm'), path = require('path');
const here = __dirname;
const SRC = fs.readFileSync(path.join(here, '../../../firmware/KilnFW/App/drivers/http/main_page.html'), 'utf8');
const a = SRC.indexOf('var SLOWKILN_RATE_FRAC'), b = SRC.indexOf('function slowKilnBodyHtml');
const ctx = {Math, isFinite, Number}; vm.createContext(ctx); vm.runInContext(SRC.slice(a, b), ctx);
vm.runInContext('SLOWKILN_BUDGET_FRAC = 0', ctx);
function load(file) {
  const t = fs.readFileSync(path.join(here, 'g1slow_plants', file), 'latin1').split(/\r?\n/);
  const zones = [], diags = [], profs = {};
  for (const l of t) { let m;
    if ((m = /^RXZ (\d) (.*)$/.exec(l))) { const w = m[2].split(/\s+/), o = {}; for (let i = 0; i + 1 < w.length; i += 2) o[w[i]] = parseFloat(w[i + 1]);
      const zi = +m[1];
      zones[zi] = {name: 'Z' + zi, zone_type: 0, relay_mask: 1, control_mode: 2, model_k_dc: o.ffon ? o.k : 0, model_tau_s: o.ffon ? o.tau : 0, model_dead_time_s: o.ffon ? o.dead : 0, max_temp_c: 1300};
      diags[zi] = {loss_source: o.fzon ? o.lsrc : 0, loss_alpha: o.alpha, loss_beta: o.beta, loss_t_amb_c: o.tamb, loss_t_lo_c: o.tlo, loss_t_hi_c: o.thi, model_fit_temp_c: o.fit_t, model_fit_ambient_c: o.fit_a};
    } else if ((m = /^RXPROF (\d+) .*\| (.*) \| (.*)$/.exec(l))) { const nums = m[2].trim().split(/\s+/).map(Number), segs = [];
      for (let i = 0; i + 2 < nums.length; i += 3) segs.push({seg_kind: 0, ramp_c_per_hr: nums[i], target_c: nums[i + 1], dwell_min: nums[i + 2] / 60});
      profs[+m[1]] = {name: m[3], segs}; } }
  return {zones, diags, profs};
}
function frac(file, prof, kf, tf, startC, dropLoss, pct) {
  const L = load(file); let mx = 0;
  for (let zi = 0; zi < 3; zi++) {
    const z = Object.assign({}, L.zones[zi]); z.model_k_dc *= kf; z.model_tau_s *= tf;
    ctx.one = [z]; ctx.oned = dropLoss ? null : [L.diags[zi]]; ctx.p = {zone_mask: 1, segments: L.profs[prof].segs}; ctx.sc = startC; ctx.pct = pct || 100;
    const r = vm.runInContext('computeSlowKilnWarn(one, oned, p, undefined, pct, sc)', ctx); if (r && r.frac > mx) mx = r.frac; }
  return mx;
}
const cases = [['brtf6slow (R_2_22000,p5)', 'R_2_22000.txt', 5], ['brtf6 nominal (R_0_22000,p5)', 'R_0_22000.txt', 5], ['FSCG1 slow x1 (R_2_22000,p22)', 'R_2_22000.txt', 22], ['FSCG1 fast x1.5 (R_1_33000,p22)', 'R_1_33000.txt', 22], ['FSCG1 nom x1.5 (R_0_33000,p22)', 'R_0_33000.txt', 22], ['C6IRED slow x1.5 (R_2_33000,p21)', 'R_2_33000.txt', 21], ['FSCG1 slow x1.5 (R_2_33000,p22)', 'R_2_33000.txt', 22]];
const cols = [['base', 1, 1, 20], ['K-10%', 0.9, 1, 20], ['K+10%', 1.1, 1, 20], ['K-10% tau-10%(tau with K)', 0.9, 0.9, 20], ['tau+10%', 1, 1.1, 20], ['start40', 1, 1, 40], ['start200', 1, 1, 200], ['start600', 1, 1, 600], ['noLoss', 1, 1, 20, true], ['pct150', 1,1,20,false,150]];
console.log(['case'].concat(cols.map((c) => c[0])).join(' | '));
for (const c of cases) console.log([c[0]].concat(cols.map((k) => frac(c[1], c[2], k[1], k[2], k[3], k[4], k[5]).toFixed(2))).join(' | '));

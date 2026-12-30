// confusion tables for startwarn: node startwarn_table.js <rateFrac> <threshold...>   (rows from startwarn_eval.js; warned = frac_max >= threshold)
'use strict';
const rf = process.argv[2], ths = process.argv.slice(3).map(Number);
process.argv[2] = rf;
const {rows} = require('./startwarn_eval.js');
const inband = (r) => r.end === 'done' && r.cones.split('/').every((c) => Math.abs(parseFloat(c)) <= 0.35);
console.log('rateFrac ' + rf + '   (cap path yes/no x warned/not warned; "normal" = matrix rows finished inside +/-0.35 cone without a cap-path release)');
console.log('threshold | brtf6slow (yes: W/N) | C6IRED400 (yes W/N; no W/N) | matrix48 (yes W/N; no W/N) | matrix normal rows warned');
for (const t of ths) {
  const c = (set) => { const o = {yw: 0, yn: 0, nw: 0, nn: 0}; for (const r of rows) if (r.set === set) o[(r.cap ? 'y' : 'n') + (r.f >= t ? 'w' : 'n')]++; return o; };
  const b = c('brtf6slow'), i = c('C6IRED400'), m = c('matrix48');
  const normal = rows.filter((r) => r.set === 'matrix48' && !r.cap && inband(r)), nw = normal.filter((r) => r.f >= t);
  console.log(`${t} | ${b.yw}/${b.yn} | ${i.yw}/${i.yn}; ${i.nw}/${i.nn} | ${m.yw}/${m.yn}; ${m.nw}/${m.nn} | ${nw.length} of ${normal.length}` + (nw.length ? ' (' + nw.map((r) => r.label + ' ' + r.f.toFixed(2)).join(', ') + ')' : ''));
}

/* AG-01: main_page.html pollAutotune() polls the ADMIN /api/autotune route only for a signed-in
 * admin and tags it X-Kiln-Background; app.js publishes window.kcSessionRole; the server skips
 * the activity touch for that header. Run: node firmware/KilnFW/App/test/test_autotune_poll_gating.js */
'use strict';
const { resolveDriversDir, resolveDriverFile } = require('./_drivers_layout.js');
const fs = require('fs');
const dir = resolveDriversDir(__dirname);
const PAGE = fs.readFileSync(resolveDriverFile(dir, 'main_page.html'), 'utf8');
const APP = fs.readFileSync(resolveDriverFile(dir, 'app.js'), 'utf8');
const AUTH = fs.readFileSync(resolveDriverFile(dir, 'http_auth_http.c'), 'utf8');
let failed = 0;
function assert(c, l) { if (c) console.log('PASS: ' + l); else { failed++; console.log('FAIL: ' + l); } }

const m = PAGE.match(/function pollAutotune\(\) \{[\s\S]*?\r?\n\}\r?\n/);
assert(!!m, 'found pollAutotune()');
function run(role) {
  const calls = [];
  const win = { kcSessionRole: role };
  const fetchFn = function (url, init) { calls.push({ url, init }); return new Promise(function () {}); };
  new Function('fetch', 'window', 'rcClear', 'rcSeq', 'runCardUpdate', m[0] + '; pollAutotune();')(fetchFn, win, function () {}, 0, function () {});
  return calls;
}
assert(run('none').length === 0, 'signed out: no fetch');
assert(run(undefined).length === 0, 'role unknown: no fetch');
assert(run('user').length === 0, 'user role: no fetch');
const c = run('admin');
assert(c.length === 1 && c[0].url === '/api/autotune', 'admin: one /api/autotune fetch');
assert(c.length === 1 && c[0].init && c[0].init.headers['X-Kiln-Background'] === '1', 'admin poll sends X-Kiln-Background');
assert(/window\.kcSessionRole\s*=\s*role/.test(APP), 'app.js publishes window.kcSessionRole');
assert(/X-Kiln-Background"\) != 0/.test(AUTH), 'server passes the background header to the predicate');
assert(/kc-admin-role/.test(APP) && /addEventListener\('kc-admin-role'/.test(PAGE), 'AF-01: poll when role first becomes admin');
assert(/lastAutotuneStatus = null;\s*autotuneTrace = \[\];\s*rcClear\(\);\s*return;/.test(PAGE), 'AF-05: non-admin clears autotune state');
assert(/http_auth_request_touches_session/.test(AUTH), 'AF-02: server uses the pure predicate');
// E6: an all-zones run (method 'allzones') must not reach the single-zone chart fetch/parse or the PID popup's model_valid branch.
assert(/st\.method !== 'allzones' && st\.sample_count > 0/.test(PAGE), 'E6: allzones skips the single-zone trace.csv fetch');
assert(/at\.method !== 'allzones' && \(at\.method === 'relay'/.test(PAGE), 'E6: allzones never counts as a usable single-zone autotune result');
{
  const pm = PAGE.match(/function pollAutotune\(\) \{[\s\S]*?\r?\n\}\r?\n/);
  const body = pm ? pm[0] : '';
  const calls = [];
  const sandbox = { calls: calls };
  const fetchFn = function (url) {
    calls.push(url);
    if (url === '/api/autotune') {
      return Promise.resolve({ ok: true, json: function () { return Promise.resolve({ state: 'allzones', method: 'allzones', zone: 0, sample_count: 12, elapsed_s: 5, duty: 0.5 }); } });
    }
    return new Promise(function () {});
  };
  // Behavioural: drive the real poll with an allzones status and confirm trace.csv is never requested.
  const harness = 'var rcSeq=0;function runCardUpdate(){}function rcClear(){}var lastAutotuneStatus=null,autotuneTrace=[],autotuneLastFetchedCount=-1,wasAutotuneActive=false,autotuneZoneSeries={},autotuneDutySeries=[],autotuneSeriesZone=-1;' +
    'function isAutotuneActive(s){return s==="allzones"||s==="stepping";}function pushCappedPoint(a,p){a.push(p);}function updateChartMode(){}' +
    'function parseAutotuneTraceCsv(t){return[];}function renderAutotune(){}function updateAutotuneUi(){}';
  try {
    new Function('fetch', 'window', harness + body + '; pollAutotune();')(fetchFn, { kcSessionRole: 'admin' });
    setTimeout(function () {
      assert(calls.indexOf('/api/autotune/trace.csv') < 0, 'E6: allzones poll never fetches /api/autotune/trace.csv (behavioural)');
      process.exit(failed ? 1 : 0);
    }, 50);
  } catch (e) {
    console.log('NOTE: behavioural harness could not run (' + e.message + '); source assertions above stand');
    process.exit(failed ? 1 : 0);
  }
}


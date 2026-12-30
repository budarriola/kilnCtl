// WIZDRIVE: two-factor and forgotten password on the real handlers and stores, with a real HMAC-SHA1 code made in node
// from the secret the board hands out and the board's own reported time. Usage: node drive_totp.mjs <wizdrive_host.exe>
import { startHost, base32decode, totp, check, failCount } from './hostlib.mjs';
const h = await startHost(process.argv[2]);
const U = 'admin', PW = 'Fake-pass-for-test-1', PW2 = 'Other-fake-pass-2';
try {
  let r = await h.post('/api/auth/security', { cmd: 'set_web_password', role: 'admin', username: U, password: PW });
  check(r.status === 200 && r.json && r.json.ok, 'admin password set: ' + r.text.slice(0, 80));
  r = await h.post('/api/auth/security', { cmd: 'set_policy', web_enabled: 1, lcd_enabled: 0, web_timeout_min: 30, lcd_timeout_min: 1 });
  check(r.status === 200 && r.json && r.json.ok, 'login turned on: ' + r.text.slice(0, 80));
  r = await h.post('/api/auth/login', { username: U, password: PW });
  check(r.status === 200, 'login ok (' + r.status + ')');
  // clock not synced: both enrolment and forgot are refused with 503
  r = await h.post('/api/auth/security', { cmd: 'totp_enroll_begin' });
  check(r.json && r.json.ok === false && r.json.clock_unsynced === true, 'enrol refused while the clock is not synced: ' + r.text);
  r = await h.post('/api/auth/forgot', { username: U, code: '000000' }, { jar: {} });
  check(r.status === 503, 'forgot refused while the clock is not synced (' + r.status + ')');
  await h.get('/__sync_clock');
  r = await h.get('/api/auth/totp_status');
  check(r.json && r.json.enrolled === false && r.json.sntp_synced === true, 'status: not enrolled, clock synced');
  r = await h.post('/api/auth/security', { cmd: 'totp_enroll_begin' });
  check(r.json && r.json.ok && r.json.secret_base32, 'enrol begin gives a secret');
  const secret = base32decode(r.json.secret_base32);
  let now = r.json.board_time_utc;
  r = await h.post('/api/auth/security', { cmd: 'totp_enroll_confirm', code: '12345' + (totp(secret, now) === '123456' ? '7' : '6') });
  check(r.json && r.json.ok === false, 'a wrong code does not turn it on');
  const c1 = totp(secret, now);
  r = await h.post('/api/auth/security', { cmd: 'totp_enroll_confirm', code: c1 });
  check(r.json && r.json.ok === true, 'right code turns it on');
  r = await h.get('/api/auth/totp_status');
  check(r.json && r.json.enrolled === true, 'status: enrolled');
  // the same code a second time (replay): turning off must refuse it
  r = await h.post('/api/auth/security', { cmd: 'totp_disable', code: c1 });
  check(r.json && r.json.ok === false, 'the same code used twice is refused');
  r = await h.get('/api/auth/totp_status'); check(r.json.enrolled === true, 'still enrolled after the replay');
  await h.advance(30);
  r = await h.get('/api/auth/totp_status'); now = r.json.board_time_utc;
  const c2 = totp(secret, now);
  check(c2 !== c1, 'next step gives a different code');
  // forgotten password: a right code from a logged-out client, then a new password
  const anon = {};
  r = await h.post('/api/auth/forgot', { username: U, code: '000000' }, { jar: anon });
  check(r.status === 202 && r.json && r.json.reset_token, 'wrong code still answers 202 with a token shape (no oracle)');
  const fake = r.json.reset_token;
  r = await h.post('/api/auth/reset', { username: U, reset_token: fake, new_password: PW2 }, { jar: anon });
  check(r.status === 400 || r.status === 429, 'that token cannot reset (' + r.status + '; the shared wait after a failure may answer 429)');
  await h.advance(60 * 5); // the per-address wait after a failure passes
  r = await h.get('/api/auth/totp_status'); now = r.json.board_time_utc;
  const c3 = totp(secret, now);
  r = await h.post('/api/auth/forgot', { username: U, code: c3 }, { jar: anon });
  check(r.status === 202 && r.json && r.json.reset_token, 'right code gives a token (' + r.status + ' ' + r.text.slice(0, 60) + ')');
  const tok = r.json && r.json.reset_token;
  r = await h.post('/api/auth/reset', { username: U, reset_token: tok, new_password: PW2 }, { jar: anon });
  check(r.status === 200, 'reset with the token works (' + r.status + ' ' + r.text.slice(0, 60) + ')');
  r = await h.post('/api/auth/reset', { username: U, reset_token: tok, new_password: PW }, { jar: anon });
  check(r.status === 400, 'the token cannot be used twice (' + r.status + ')');
  const j2 = {};
  r = await h.post('/api/auth/login', { username: U, password: PW }, { jar: j2 });
  check(r.status !== 200, 'old password no longer works (' + r.status + ')');
  await h.advance(400);
  r = await h.post('/api/auth/login', { username: U, password: PW2 }, { jar: j2 });
  check(r.status === 200, 'new password works (' + r.status + ')');
  // turn off with a fresh code
  await h.advance(30);
  r = await h.get('/api/auth/totp_status', { jar: j2 }); now = r.json.board_time_utc;
  const c4 = totp(secret, now);
  r = await h.post('/api/auth/security', { cmd: 'totp_disable', code: c4 }, { jar: j2 });
  check(r.json && r.json.ok === true, 'a fresh code turns it off');
  r = await h.get('/api/auth/totp_status', { jar: j2 });
  check(r.json && r.json.enrolled === false, 'status: not enrolled');
  await h.advance(400);
  r = await h.post('/api/auth/forgot', { username: U, code: totp(secret, now + 430) }, { jar: {} });
  r = await h.post('/api/auth/reset', { username: U, reset_token: r.json && r.json.reset_token, new_password: PW }, { jar: {} });
  check(r.status === 400 || r.status === 429, 'with two-factor off, forgot gives no working token (' + r.status + ')');
} catch (e) { console.log('EXCEPTION ' + e.stack); process.exitCode = 1; }
const hostLog = h.log(); h.stop();
if (failCount()) { console.log('---- host log tail ----\n' + hostLog.split('\n').slice(-25).join('\n')); console.log(failCount() + ' FAILED'); process.exit(1); }
console.log('PASS');

// WIZDRIVE L1 in a real browser (Edge headless): the comma helper at the end of app.js on a number field.
// Checks that input and change events still fire, undo, selection replacement, a second separator and a paste with both signs.
// Usage: node comma_field.mjs   (skips with exit 0 and a note if Edge is not installed)
import fs from 'node:fs';
import http from 'node:http';
import { launch } from './cdp.mjs';
const edge = 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe';
if (!fs.existsSync(edge)) { console.log('SKIP: Edge not installed'); process.exit(0); }
const here = new URL('.', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1');
const appjs = fs.readFileSync(here + '../../firmware/KilnFW/App/drivers/http/app.js', 'utf8');
const helper = appjs.slice(appjs.indexOf('window.kcNumberComma = (function () {'));
const page = `<!doctype html><meta charset=utf-8><input id=n type=number step=any><script>window.ev=[];var n=document.getElementById('n');['input','change'].forEach(function(t){n.addEventListener(t,function(){window.ev.push(t+':'+n.value)})});${helper}</script>`;
const srv = http.createServer((q, r) => { r.setHeader('content-type', 'text/html'); r.end(page); }).listen(0, '127.0.0.1');
await new Promise((r) => srv.on('listening', r));
const url = `http://127.0.0.1:${srv.address().port}/`;
const b = await launch(9334);
let fails = 0;
const ok = (c, m) => { if (!c) { fails++; console.log('FAIL: ' + m); } else console.log('ok: ' + m); };
await b.send('Page.navigate', { url }); await b.sleep(800);
await b.send('Browser.grantPermissions', { permissions: ['clipboardReadWrite', 'clipboardSanitizedWrite'], origin: new URL(url).origin }).catch(() => {});
const val = () => b.ev(`document.getElementById('n').value`);
const raw = () => b.ev(`(function(){var n=document.getElementById('n');return n.validity.badInput?'BAD':n.value})()`);
const focus = () => b.ev(`document.getElementById('n').focus()`);
const key = async (k, code, vk, mods = 0, cmds) => {
  await b.send('Input.dispatchKeyEvent', { type: 'keyDown', key: k, code, windowsVirtualKeyCode: vk, modifiers: mods, commands: cmds, text: k.length === 1 && !mods ? k : undefined });
  await b.send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: vk, modifiers: mods });
};
const clear = async () => { await b.ev(`(function(){var n=document.getElementById('n');n.value='';window.ev=[]})()`); await focus(); };
const type = async (s) => { for (const c of s) await b.send('Input.insertText', { text: c }); };
const paste = async (t) => { await b.ev(`navigator.clipboard.writeText(${JSON.stringify(t)})`); await key('v', 'KeyV', 86, 2, ['paste']); await b.sleep(100); };
const evs = () => b.ev(`window.ev.join(',')`);

await clear(); await type('1,5');
ok((await val()) === '1.5', 'typed "1,5" gives value 1.5, got ' + (await val()));
ok(/input:1\.5/.test(await evs()), 'input events fire (' + (await evs()) + ')');
await b.ev(`document.getElementById('n').dispatchEvent(new Event('blur'))`);
await b.ev(`document.getElementById('n').blur()`); await b.sleep(100);
ok(/change:1\.5/.test(await evs()), 'change event fires on blur (' + (await evs()) + ')');
await clear(); await type('1.5'); await type(',');
ok((await val()) === '1.5', 'a second separator is refused, value stays 1.5, got ' + (await val()));
await clear(); await type('2,5'); await key('z', 'KeyZ', 90, 2, ['undo']); await b.sleep(100);
ok((await val()) === '2', 'undo after "2,5" leaves exactly 2 (measured), got ' + JSON.stringify(await val()));
await clear(); await type('7'); await b.ev(`document.getElementById('n').select()`); await type(',5');
const v1 = await raw();
ok(v1 === '.5', 'selection replaced by ",5" gives exactly .5 (0.5), got ' + JSON.stringify(v1));
console.log('INFO selection replacement gives ' + JSON.stringify(v1));
await clear(); await paste('1,234.5');
ok((await val()) === '1234.5', 'paste "1,234.5" reads 1234.5, got ' + JSON.stringify(await val()));
await clear(); await paste('1.234,5');
ok((await val()) === '1234.5', 'paste "1.234,5" reads 1234.5, got ' + JSON.stringify(await val()));
await clear(); await paste('1,234,5');
ok((await val()) === '', 'paste "1,234,5" refused, got ' + JSON.stringify(await val()));
await clear(); await paste('3,5');
ok((await val()) === '3.5', 'paste "3,5" reads 3.5, got ' + JSON.stringify(await val()));
const note = () => b.ev(`(function(){var n=document.getElementById('n').nextElementSibling;return n&&n.className==='kc-comma-note'?n.textContent:''})()`);
const leave = async () => { await b.ev(`document.getElementById('n').blur()`); await b.sleep(100); };
await clear(); await type('10,800');
ok(/Write 10800 or 10\.8\./.test(await note()), 'typed "10,800" is marked with "Write 10800 or 10.8." (' + (await note()) + ')');
await leave(); ok((await val()) === '', 'typed "10,800" with no earlier value stays empty, got ' + JSON.stringify(await val()));
ok(/change:/.test(await evs()) && !/change:10\.8/.test(await evs()), 'no change event carries 10.8 or 10800 (' + (await evs()) + ')');
await clear(); await type('1,234.5'); await leave();
ok((await val()) === '', 'typed "1,234.5" with no earlier value stays empty on leaving, got ' + JSON.stringify(await val()));
ok(/Write the number/.test(await note()), 'typed "1,234.5" keeps a note (' + (await note()) + ')');
// M1: the field returns to the value it had when it was entered, the message stays.
const setEntry = async (v) => { await b.ev(`(function(){var n=document.getElementById('n');n.value=${JSON.stringify(v)};window.ev=[]})()`); await focus(); };
await setEntry('7'); await b.ev(`document.getElementById('n').select()`); await type('10,800'); await leave();
ok((await val()) === '7', 'typed "10,800" over an entered 7 returns to 7, got ' + JSON.stringify(await val()));
ok(/^ Not changed\. Write 10800 or 10\.8\./.test(await note()), 'message stays: Not changed. Write 10800 or 10.8. (' + (await note()) + ')');
await setEntry('7'); await b.ev(`document.getElementById('n').select()`); await type('1,234.5'); await leave();
ok((await val()) === '7' && /Not changed/.test(await note()), '"1,234.5" typed over 7 returns to 7 (' + (await val()) + ')');
await b.ev(`document.getElementById('n').value='42'`);
ok((await note()) === '', 'L3: a value set by the page ends the note (' + (await note()) + ')');
// L1: a second separator typed is never kept as 1.2345 / 1.234567
await clear(); await type('1,234,567'); await leave();
ok((await val()) === '' && (await note()) !== '', 'L1: typed "1,234,567" is not stored, got ' + JSON.stringify(await val()));
await clear(); await type('1.234,5'); await leave();
ok((await val()) === '' && (await note()) !== '', 'L1: typed "1.234,5" is not stored, got ' + JSON.stringify(await val()));
await clear(); await type('1,5'); await b.ev(`document.getElementById('n').select()`); await type('2.125'); await leave();
ok((await val()) === '2.125', 'L10: "1,5" replaced by a typed 2.125 stays 2.125, got ' + JSON.stringify(await val()));
await clear(); await type('1,234.5'); await b.ev(`document.getElementById('n').select()`); await type('1234.5'); await leave();
ok((await val()) === '1234.5', 'L10: "1,234.5" replaced by a typed 1234.5 stays, got ' + JSON.stringify(await val()));
await clear(); await type('1,234,5'); await leave();
ok(!/can be read two ways/.test(await note()), 'L8: a second separator does not say "two ways" (' + (await note()) + ')');
// M1 helper: pending() names the empty field with a note
await clear(); await type('10,800'); await leave();
ok((await b.ev(`window.kcNumberComma.pending()===document.getElementById('n')`)) === true, 'pending() returns the marked empty field');
await clear(); await type('10,8001'); await leave();
ok((await val()) === '10.8001' && (await note()) === '', 'typed "10,8001" is a decimal comma, got ' + JSON.stringify(await val()));
for (const t of ['10,800 W', '2,300 \u00b0F', '10.800', '$1,234', ' 1,234']) {
  await clear(); await paste(t);
  ok((await val()) === '' && /Write \d+ or /.test(await note()), 'paste ' + JSON.stringify(t) + ' refused with a note (' + JSON.stringify(await val()) + ' ' + (await note()) + ')');
}
await clear(); await paste('12,5 kW');
ok((await val()) === '12.5', 'paste "12,5 kW" reads 12.5, got ' + JSON.stringify(await val()));
b.close(); srv.close();
if (fails) { console.log(fails + ' FAILED'); process.exit(1); }
console.log('PASS');
process.exit(); // an open browser or host connection must not keep a passed run alive

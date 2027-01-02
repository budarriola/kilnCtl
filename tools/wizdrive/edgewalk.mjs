// WIZ-A2: walks of the REAL setup wizard page in headless Edge against the loopback host (127.0.0.1 only). The page is driven
// through its own DOM: set a box, press the button, wait for the board to store it. Nothing here touches a real device.
import { startHost } from './hostlib.mjs';
import { launch } from './cdp.mjs';
import { check } from './hostlib.mjs';

export async function openWalk(exe, port, label) {
  const h = await startHost(exe);
  await h.get('/__pico_refetch');
  const E = await launch(port);
  const w = { h, E, label, errors: [] };
  E.send('Runtime.enable');
  w.q = (s) => JSON.stringify(s);
  w.ev = (code) => E.ev('(function(){' + code + '})()');
  w.go = async (id) => { await w.ev(`location.hash='#step=${id}'; return 1;`); await E.sleep(400); };
  w.exists = (sel) => w.ev(`return !!document.querySelector(${w.q(sel)});`);
  // a busy PC draws a step late: a control that is not there yet gets up to 20 s, one that never comes still fails the walk
  const act = async (code) => { let r; for (let t = 0; t < 20000; t += 200) { r = await w.ev(code); if (r !== 'missing') break; await E.sleep(200); } return r; };
  const where = () => w.ev('var o=""; document.querySelectorAll("[id^=stepBody]").forEach(function(e){ if(!e.hidden) o+=" "+e.id+": "+e.innerText; }); return location.hash+o.replace(/\\s+/g," ").slice(0,400);');
  w.waitFor = async (sel, ms = 20000) => { for (let t = 0; t < ms; t += 200) { if (await w.exists(sel)) return true; await E.sleep(200); } throw new Error('never appeared: ' + sel); };
  w.set = async (sel, v) => {
    const r = await act(`var e=document.querySelector(${w.q(sel)}); if(!e) return 'missing'; if(e.type==='checkbox'){e.checked=${JSON.stringify(v)};} else {e.value=${JSON.stringify(String(v))};} e.dispatchEvent(new Event('input',{bubbles:true})); e.dispatchEvent(new Event('change',{bubbles:true})); return 'ok';`);
    if (r !== 'ok') throw new Error('cannot set ' + sel + ' (' + r + '); the page shows: ' + await where());
  };
  w.click = async (sel) => { const r = await act(`var e=document.querySelector(${w.q(sel)}); if(!e) return 'missing'; e.click(); return 'ok';`); if (r !== 'ok') throw new Error('cannot click ' + sel + ' (' + r + '); the page shows: ' + await where()); };
  w.text = (sel) => w.ev(`var e=document.querySelector(${w.q(sel)}); return e ? e.textContent : null;`);
  // the page's own confirm box (a panel, not window.confirm): press OK when one is open, as a person would
  w.answerConfirm = async () => w.ev(`var p=document.querySelector('.kc-confirm-panel'); if(!p) return 0; var b=Array.prototype.filter.call(p.querySelectorAll('button'),function(x){return /^ok$/i.test(x.textContent.trim());})[0]; if(b){b.click(); return 1;} return 0;`);
  w.done = async (id, ms = 30000) => {
    for (let t = 0; t < ms; t += 300) {
      await w.answerConfirm();
      const p = (await h.get('/api/setup/progress')).json;
      if (p && p.steps && p.steps[id] && p.steps[id].state === 'done') return true;
      await E.sleep(300);
    }
    const err = await w.text('#step' + id + 'Err');
    throw new Error('step id ' + id + ' not stored as done in time; page says: ' + (err || '').slice(0, 200));
  };
  w.nav = async () => { await E.send('Page.navigate', { url: h.base + '/setup' }); await w.waitFor('#stepRows'); await E.sleep(500); };
  w.stop = () => { try { E.close(); } catch {} h.stop(); };
  return w;
}
export const zonesNow = async (h) => (await h.get('/api/zones')).json;
export const paramsNow = async (h) => { const p = (await h.get('/api/safety/commissioning')).json.params; const o = {}; p.forEach((x) => { o[x.id] = x; }); return o; };
export { check };

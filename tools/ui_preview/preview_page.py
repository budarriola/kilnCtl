"""The start page /preview. This is the only page that says the data is made up."""

PAGES = [("/", "Dashboard"), ("/profiles", "Profiles"), ("/live_profile", "Live profile"), ("/readiness", "Readiness"), ("/setup", "Setup wizard"),
         ("/settings", "Settings"), ("/settings/zones", "Zones"), ("/settings/safety", "Safety settings"), ("/settings/display", "Display"),
         ("/settings/rates", "Energy rates"), ("/settings/kiln_configs", "Kiln configs"), ("/settings/backup", "Backup"),
         ("/settings/security", "Security"), ("/safety", "Safety"), ("/safety/commissioning", "Safety commissioning"),
         ("/diagnostics", "Diagnostics"), ("/ota", "Update"), ("/wifi", "Wi-Fi"), ("/login", "Login")]

HTML = r"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Kiln UI preview</title>
<style>
body{font:15px system-ui,Segoe UI,sans-serif;margin:0;background:#f3f3f3;color:#222}
header{background:#7a2a00;color:#fff;padding:10px 16px}
header b{font-size:17px}
.bar{display:flex;flex-wrap:wrap;gap:10px 18px;padding:10px 16px;background:#fff;border-bottom:1px solid #ccc;align-items:center}
.bar label{display:flex;gap:6px;align-items:center}
select,button{font:inherit;padding:4px 8px}
main{display:flex;flex-direction:column;gap:16px;padding:12px 16px;align-items:flex-start}
#lcdbox{order:-1}
@media (min-width:1700px){main{flex-direction:row}#lcdbox{order:0}}
#links{display:flex;flex-wrap:wrap;gap:6px;padding:0 16px 8px}
#links a{background:#fff;border:1px solid #bbb;border-radius:4px;padding:3px 8px;text-decoration:none;color:#036;cursor:pointer}
#links a.on{background:#036;color:#fff}
iframe{border:1px solid #888;background:#fff;height:760px}
#lcdbox{text-align:center}
#lcd{width:480px;height:320px;border:6px solid #222;border-radius:6px;background:#000;cursor:pointer;image-rendering:pixelated;display:block}
#nolcd{width:480px;padding:30px 10px;border:6px solid #aaa;color:#555;text-align:center;box-sizing:border-box}
</style></head><body>
<header><b>Kiln UI preview</b> &nbsp; The data on every page and on the LCD is made up. No kiln is connected, and nothing you press here can reach one.</header>
<div class="bar">
<label>Example state <select id="scen"></select></label>
<label>Unit <select id="unit"><option>C</option><option>F</option></select></label>
<label>Signed in <select id="login"><option value="1">logged in</option><option value="0">logged out</option></select></label>
<label>Screen <select id="width"><option value="390">phone</option><option value="768">tablet</option><option value="1200" selected>desktop</option></select></label>
<label>Time <select id="speed"><option value="1">x1</option><option value="60">x60</option><option value="0">paused</option></select></label>
<button id="reload">Reload page</button>
</div>
<div id="links"></div>
<main>
<iframe id="frame" src="about:blank"></iframe>
<div id="lcdbox"><div>LCD, 480 x 320 (click it)</div>
<img id="lcd" alt="LCD" style="display:none"><div id="nolcd" style="display:none"></div></div>
</main>
<script>
var PAGES=__PAGES__, cur="/";
function post(u,b){return fetch(u,{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(b)}).then(function(r){return r.json()});}
function go(p){cur=p;var f=document.getElementById("frame");f.src=p;
  Array.prototype.forEach.call(document.querySelectorAll("#links a"),function(a){a.className=a.getAttribute("data-p")===p?"on":""});}
function size(){document.getElementById("frame").style.width=document.getElementById("width").value+"px";}
PAGES.forEach(function(p){var a=document.createElement("a");a.textContent=p[1];a.setAttribute("data-p",p[0]);a.onclick=function(){go(p[0])};document.getElementById("links").appendChild(a);});
function state(){return fetch("/preview/state").then(function(r){return r.json()});}
state().then(function(s){var sel=document.getElementById("scen");
  s.scenarios.forEach(function(c){var o=document.createElement("option");o.value=c.name;o.textContent=c.title;sel.appendChild(o);});
  sel.value=s.scenario;document.getElementById("unit").value=s.unit;document.getElementById("login").value=s.logged_in?"1":"0";
  document.getElementById("speed").value=String(s.speed);
  if(!s.lcd){var n=document.getElementById("nolcd");n.textContent=s.lcd_reason;n.style.display="block";}else{document.getElementById("lcd").style.display="block";tick();}
  size();go("/");});
function setp(o){return post("/preview/set",o);}
document.getElementById("scen").onchange=function(){setp({scenario:this.value}).then(function(){go(cur)})};
document.getElementById("unit").onchange=function(){setp({unit:this.value}).then(function(){go(cur)})};
document.getElementById("login").onchange=function(){setp({logged_in:this.value==="1"}).then(function(){go(cur)})};
document.getElementById("speed").onchange=function(){setp({speed:Number(this.value)})};
document.getElementById("width").onchange=size;
document.getElementById("reload").onclick=function(){go(cur)};
var lcd=document.getElementById("lcd"),busy=false;
function tick(){if(busy){return setTimeout(tick,200);}busy=true;
  fetch("/preview/lcd/frame").then(function(r){return r.ok?r.blob():null}).then(function(b){busy=false;if(b){var o=lcd.src;lcd.src=URL.createObjectURL(b);if(o&&o.indexOf("blob:")===0)URL.revokeObjectURL(o);}setTimeout(tick,500);}).catch(function(){busy=false;setTimeout(tick,1000);});}
function pos(e){var r=lcd.getBoundingClientRect();return {x:Math.max(0,Math.min(479,Math.round((e.clientX-r.left-6)*480/(r.width-12)))),y:Math.max(0,Math.min(319,Math.round((e.clientY-r.top-6)*320/(r.height-12))))};}
var down=false;
lcd.onmousedown=function(e){down=true;var p=pos(e);post("/preview/lcd/input",{type:"press",x:p.x,y:p.y});e.preventDefault();};
document.onmouseup=function(){if(!down)return;down=false;post("/preview/lcd/input",{type:"release"});};
</script></body></html>
"""

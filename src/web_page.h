#pragma once

// The circuit setup page, served while the setup panel is open: at http://192.168.4.1 on the
// screen's own network, or at its address on your Wi-Fi once it has joined one.
// Plain HTML and JavaScript, no outside files, so it works with no internet.

static const char WEB_PAGE[] = R"HTML(<!doctype html>
<html lang=en><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>Switch panel setup</title>
<style>
body{font-family:system-ui,-apple-system,sans-serif;margin:0;background:#0b0f14;color:#dfe6ee}
main{max-width:920px;margin:auto;padding:12px 12px 0}
h1{font-size:1.35em;margin:.4em 0}
h2{font-size:1.1em;margin:1.6em 0 .5em;border-bottom:1px solid #2a333d;padding-bottom:4px}
h3{font-size:1em;margin:1em 0 .3em}
input,select,button{font:inherit;padding:7px 9px;border-radius:7px;border:1px solid #3a4652;background:#141a21;color:inherit}
input[type=checkbox]{width:1.3em;height:1.3em;padding:0}
button{cursor:pointer}
button:disabled,select:disabled,input:disabled{opacity:.4}
button.primary{background:#2fb24c;color:#000;border:0;font-weight:600;padding:10px 22px}
table{border-collapse:collapse;width:100%}
td,th{padding:5px 4px;text-align:left;border-bottom:1px solid #1e252e;vertical-align:middle}
th{font-weight:500;color:#8a96a3;font-size:.9em}
.wrap{overflow-x:auto}
.muted{color:#8a96a3;font-size:.92em}
.st-on{color:#2fb24c}.st-fault{color:#ff6b5a;font-weight:600}.st-off,.st-\-{color:#8a96a3}
.rules{background:#141a21;padding:4px 12px;border-radius:8px}
.rules label{display:inline-block;margin:3px 14px 3px 0}
.row{display:flex;gap:6px;align-items:center;margin:4px 0}
.bar{position:sticky;bottom:0;background:#0b0f14;padding:10px 0;margin-top:20px;display:flex;gap:10px;align-items:center;border-top:1px solid #2a333d}
#msg{flex:1}
.err{color:#ff6b5a}.ok{color:#2fb24c}
</style></head><body><main>
<h1>Switch panel setup</h1>
<p class=muted>Layout changes show on the screen when you press Save. Sensing changes go to the switch unit straight away.</p>

<h2>Title</h2>
<input id=title maxlength=23 style="width:100%;box-sizing:border-box">

<h2>Groups</h2>
<p class=muted>Up to 4, shown in this order. A group with no circuits isn't shown.</p>
<div id=groups></div>
<button id=addg>Add group</button>

<h2>Switch units</h2>
<p class=muted>Give a channel a name to show it on the screen. Leave the name empty to hide it.
Untick Sensed for a channel with no sense wire, so it doesn't show as a fault.</p>
<div id=units>Loading…</div>

<h2>Order on screen</h2>
<div id=order></div>

<h2>Battery monitor</h2>
<p class=muted>Reads a Victron BMV-712 over Bluetooth, for the header bar and the battery page.
In VictronConnect, open the BMV, then the settings cog, Product info. Turn on Instant Readout via Bluetooth,
then tap Show next to Instant Readout details and copy the encryption key here.</p>
<div class=row><input id=bmvkey placeholder="32-character encryption key" maxlength=40 autocomplete=off style="flex:1;font-family:monospace">
<button id=bmvsave>Save key</button><button id=bmvoff>Turn off</button></div>
<p id=bmvstat class=muted></p>
<p>In the header bar show:
<label><input type=checkbox class=bshow value=1> charge %</label>
<label><input type=checkbox class=bshow value=2> volts</label>
<label><input type=checkbox class=bshow value=4> amps</label>
<label><input type=checkbox class=bshow value=8> watts</label>
<label><input type=checkbox class=bshow value=16> time left</label></p>

<h2>What each circuit draws</h2>
<p class=muted>Learned from the battery monitor each time a circuit switches on or off, when nothing else switches at the same moment.
Circuits that vary, like a fridge, settle on an average over time. Reset a circuit after changing what's on it.</p>
<div id=draws class=muted>Needs the battery monitor.</div>
<p><button id=drawall>Reset all</button></p>

<h2>Your Wi-Fi</h2>
<p class=muted>Join your home or boat Wi-Fi. The screen stays on it, and next time you open setup it shows a code
for this page on your Wi-Fi, so your phone or laptop keeps its internet. It's also used for updates.</p>
<div class=row><input id=wssid placeholder="Network name" maxlength=32 autocomplete=off style="flex:1">
<input id=wpass type=password placeholder="Password" maxlength=63 autocomplete=off style="flex:1"></div>
<div class=row><button id=wsave>Join</button><button id=wforget>Forget</button></div>
<p id=wstat class=muted></p>

<h2>Test data</h2>
<p class=muted>Shows made-up battery readings, tank levels and a year of history, to try the battery and tank pages.
Nothing made up is saved. It stays on after a restart until you turn it off here, and the screen shows TEST DATA while it's on.</p>
<p><label><input type=checkbox id=testdata> Show test data</label></p>

<h2>Backup</h2>
<p class=muted>Download keeps a copy of this layout, including unsaved changes. Loading a file replaces the layout on this page; press Save to use it.</p>
<div class=row><button id=dl>Download layout</button>
<label class=row>Load a layout file <input type=file id=ul accept=".json,application/json"></label></div>

<div class=bar><span id=msg class=muted></span><button id=save class=primary>Save</button></div>
</main>
<script>
let cfg=null,units=[],dirty=false,open={},drawsSeen='';
const $=id=>document.getElementById(id);
const esc=s=>String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const key=(u,c)=>u+'.'+c;
const split=k=>k.split('.').map(Number);
const find=(u,c)=>cfg.circuits.findIndex(k=>k.unit==u&&k.ch==c);
const circ=k=>{const[u,c]=split(k);const i=find(u,c);return i<0?null:cfg.circuits[i]};
const unitInfo=id=>units.find(u=>u.id==id);
function msg(t,cls){$('msg').textContent=t;$('msg').className=cls||'muted'}
function mark(){dirty=true;msg('Not saved yet')}
function unitList(){const s=new Set(units.map(u=>u.id));cfg.circuits.forEach(k=>s.add(k.unit));return[...s].sort((a,b)=>a-b)}
function nch(id){const u=unitInfo(id);let n=Math.max(8,u?u.ch.length:0);cfg.circuits.forEach(k=>{if(k.unit==id)n=Math.max(n,k.ch)});return n}
const ruleCount=k=>k.off.length+k.with.length+(k.timer?1:0)+(k.confirm?1:0)+(k.suntimer?1:0);

async function load(){
  fetch('/api/time',{method:'POST',body:JSON.stringify({t:Math.floor(Date.now()/1000)})}).catch(()=>{});
  try{const r=await fetch('/api/state');const s=await r.json();cfg=s.config;units=s.units;renderAll();bmvLive(s.bmv,s.test);wifiLive(s.wifi);renderDraws(s.draws||[],s.bmv.set);msg('')}
  catch(e){msg('Could not reach the screen. Is this phone on its Wi-Fi?','err')}
}
function renderAll(){$('title').value=cfg.title;renderGroups();renderUnits();renderOrder()}

function renderGroups(){
  $('groups').innerHTML=cfg.groups.map((g,i)=>`<div class=row>
    <input data-g=${i} value="${esc(g)}" maxlength=23 style="flex:1">
    <button data-gup=${i} ${i==0?'disabled':''}>↑</button>
    <button data-gdn=${i} ${i==cfg.groups.length-1?'disabled':''}>↓</button>
    <button data-gdel=${i}>Remove</button></div>`).join('')||'<p class=muted>No groups yet.</p>';
  $('addg').disabled=cfg.groups.length>=4;
}
function groupOptions(k){return cfg.groups.map((g,i)=>`<option value=${i} ${k&&k.group==i?'selected':''}>${esc(g)}</option>`).join('')}

function renderDraws(list,bmvSet){
  const j=JSON.stringify(list)+bmvSet;if(j==drawsSeen)return;drawsSeen=j;
  if(!bmvSet){$('draws').innerHTML='Needs the battery monitor.';return}
  const name=c=>{const k=cfg.circuits.find(k=>key(k.unit,k.ch)==c);return k?esc(k.name):c};
  $('draws').innerHTML='<table>'+list.map(d=>`<tr><td>${name(d.c)}</td><td>${!d.n?'not measured yet':
    d.varies?`${d.lo.toFixed(1)} to ${d.hi.toFixed(1)} A, average ${d.avg.toFixed(1)} A`:`about ${d.avg.toFixed(1)} A`}</td>
    <td class=muted>${d.n?d.n+' reading'+(d.n==1?'':'s'):''}</td><td>${d.n?`<button data-dreset="${d.c}">Reset</button>`:''}</td></tr>`).join('')+'</table>';
}
async function drawReset(o){
  try{const r=await fetch('/api/draw-reset',{method:'POST',body:JSON.stringify(o)});if(!r.ok)throw 0;drawsSeen='';poll()}
  catch(e){msg('Could not reset it','err')}
}

function renderUnits(){
  const ids=unitList();
  if(!ids.length){$('units').innerHTML='<p class=muted>No switch units heard yet. Check the NMEA 2000 cables and that the units have power.</p>';return}
  $('units').innerHTML=ids.map(id=>{
    let rows='';
    for(let c=1;c<=nch(id);c++){
      const k=circ(key(id,c)),d=k?'':'disabled',kk=key(id,c);
      rows+=`<tr><td>${c}</td><td id="now-${id}-${c}">—</td>
      <td><input type=checkbox id="sense-${id}-${c}" data-sense="${kk}" disabled></td>
      <td><input data-name="${kk}" value="${k?esc(k.name):''}" placeholder="hidden" maxlength=23 style="width:9em"></td>
      <td><select data-group="${kk}" ${d}>${groupOptions(k)}</select></td>
      <td><input type=checkbox data-bulb="${kk}" ${k&&k.bulb?'checked':''} ${d}></td>
      <td><button data-rules="${kk}" ${d}>Rules${k&&ruleCount(k)?' ('+ruleCount(k)+')':''}</button></td></tr>`;
      if(k&&open[kk])rows+=`<tr><td colspan=7>${rulesHtml(k)}</td></tr>`;
    }
    return `<h3 id="uh-${id}">Unit ${id}</h3><div class=wrap><table>
      <tr><th>Ch</th><th>Now</th><th>Sensed</th><th>Name</th><th>Group</th><th>Bulb</th><th></th></tr>${rows}</table></div>`;
  }).join('');
  live();
}

function rulesHtml(k){
  const kk=key(k.unit,k.ch),others=cfg.circuits.filter(o=>o!==k);
  const list=f=>others.map(o=>{const r=key(o.unit,o.ch);
    return `<label><input type=checkbox data-rule=${f} data-of="${kk}" value="${r}" ${k[f].includes(r)?'checked':''}> ${esc(o.name)}</label>`}).join('')
    ||'<span class=muted>No other circuits yet</span>';
  return `<div class=rules>
  <p><b>When ${esc(k.name)} comes on, switch these off</b><br>${list('off')}</p>
  <p><b>These follow ${esc(k.name)}, on and off</b><br>${list('with')}</p>
  <p><label>Switch ${esc(k.name)} off after <input type=number min=0 max=1440 data-timer="${kk}" value="${k.timer||0}" style="width:5em"> minutes (0 = never)</label></p>
  <p><label><input type=checkbox data-confirm="${kk}" ${k.confirm?'checked':''}> Ask before switching from the screen</label></p>
  <p><label><input type=checkbox data-suntimer="${kk}" ${k.suntimer?'checked':''}> Sunset timer: on before sunset, off after sunrise (set it on the screen: press and hold ${esc(k.name)})</label></p>
  <p class=muted>Rules run on the screen: if it's off, they don't.</p></div>`;
}

function renderOrder(){
  $('order').innerHTML=cfg.groups.map((g,gi)=>{
    const items=cfg.circuits.map((k,i)=>[k,i]).filter(([k])=>k.group==gi);
    return `<h3>${esc(g)}</h3>`+(items.length?items.map(([k,i],j)=>`<div class=row>
      <span style="flex:1">${k.bulb?'💡 ':''}${esc(k.name)} <span class=muted>unit ${k.unit} ch ${k.ch}</span></span>
      <button data-oup=${i} ${j==0?'disabled':''}>↑</button>
      <button data-odn=${i} ${j==items.length-1?'disabled':''}>↓</button></div>`).join('')
      :'<p class=muted>Empty, so not shown.</p>');
  }).join('');
}

function wifiLive(w){
  if(!w)return;
  $('wstat').textContent=!w.ssid?'Not joined to a network.':w.connected?`Joined ${w.ssid}: ${w.ip} (${w.host})`:`Joining ${w.ssid}… (check the name and password if this stays)`;
}
async function wifiSend(ssid,pass){
  try{const r=await fetch('/api/wifi',{method:'POST',body:JSON.stringify({ssid,pass})});
    if(r.ok){$('wpass').value='';msg(ssid?`Joining ${ssid}`:'Wi-Fi forgotten','ok')}else msg((await r.json()).error,'err')}
  catch(e){msg('Could not reach the screen','err')}
}
function bmvLive(b,test){
  if(test!=null&&document.activeElement!=$('testdata'))$('testdata').checked=test;
  if(!b)return;
  if(b.show!=null)document.querySelectorAll('.bshow').forEach(c=>{if(document.activeElement!=c)c.checked=!!(b.show&+c.value)});
  $('bmvstat').textContent=!b.set?'Not set up.':b.v!=null?`Receiving: ${b.v.toFixed(2)} V, ${b.a>0?'+':''}${b.a.toFixed(2)} A`:'Key saved. Waiting for the BMV… (it must be within Bluetooth range)';
}
async function bmvPost(o,ok){
  try{const r=await fetch('/api/bmv',{method:'POST',body:JSON.stringify(o)});
    if(r.ok)msg(ok,'ok');else msg((await r.json()).error,'err')}
  catch(e){msg('Could not reach the screen','err')}
}
document.addEventListener('change',e=>{
  const t=e.target;
  if(t.classList.contains('bshow')){let s=0;document.querySelectorAll('.bshow').forEach(c=>{if(c.checked)s|=+c.value});bmvPost({show:s},'Header items saved')}
  else if(t.id=='testdata')bmvPost({test:t.checked},t.checked?'Test data on':'Test data off');
});
async function bmvSend(key){
  try{const r=await fetch('/api/bmv',{method:'POST',body:JSON.stringify({key})});
    if(r.ok){$('bmvkey').value='';msg(key?'Battery monitor key saved':'Battery monitor turned off','ok')}else msg((await r.json()).error,'err')}
  catch(e){msg('Could not reach the screen','err')}
}

function live(){
  unitList().forEach(id=>{
    const u=unitInfo(id),h=$('uh-'+id),heard=u&&u.age<10;
    if(h)h.textContent=`Unit ${id}`+(!u?' · not heard':heard?'':` · not heard for ${Math.round(u.age)} s`)
      +(u&&u.jumper?' · sense-off jumper fitted, so sensing is off on every channel':'');
    for(let c=1;c<=nch(id);c++){
      const n=$(`now-${id}-${c}`);
      if(n){const s=heard?(u.ch[c-1]||'-'):'-';n.textContent=s=='-'?'—':s;n.className='st-'+s}
      const cb=$(`sense-${id}-${c}`);
      if(cb&&!cb.dataset.busy){const known=heard&&u.sense!=null&&c<=8;cb.disabled=!known;cb.checked=known&&!!((u.sense>>(c-1))&1)}
    }
  });
}

async function poll(){
  try{
    const s=await(await fetch('/api/state')).json();
    const before=unitList().join();units=s.units;bmvLive(s.bmv,s.test);wifiLive(s.wifi);renderDraws(s.draws||[],s.bmv.set);
    if(unitList().join()!=before){if(dirty)msg('Another switch unit was found. Save, then reload the page to see it.');else{cfg=s.config;renderAll()}}
    else live();
  }catch(e){msg('Lost contact with the screen. Is this phone still on its Wi-Fi?','err')}
}

// Enable or disable a row's controls after a circuit is added or removed
function syncRow(kk){
  const k=circ(kk);
  document.querySelectorAll(`[data-group="${kk}"],[data-bulb="${kk}"],[data-rules="${kk}"]`).forEach(e=>e.disabled=!k);
  const sel=document.querySelector(`[data-group="${kk}"]`);if(sel)sel.innerHTML=groupOptions(k);
}

function setName(kk,name){
  name=name.trim();const[u,c]=split(kk);let i=find(u,c);
  if(name&&i<0){
    if(!cfg.groups.length){msg('Add a group first','err');document.querySelector(`[data-name="${kk}"]`).value='';return}
    if(cfg.circuits.length>=32){msg('At most 32 circuits','err');return}
    cfg.circuits.push({name,bulb:false,unit:u,ch:c,group:0,timer:0,confirm:false,suntimer:false,off:[],with:[]});
  }else if(name){cfg.circuits[i].name=name}
  else if(i>=0){
    cfg.circuits.splice(i,1);delete open[kk];
    cfg.circuits.forEach(o=>{o.off=o.off.filter(r=>r!=kk);o.with=o.with.filter(r=>r!=kk)});
  }
  syncRow(kk);renderOrder();mark();
}

async function setSense(kk,on){
  const[id,c]=split(kk),u=unitInfo(id),cb=$(`sense-${id}-${c}`);
  if(!u||u.sense==null)return;
  const m=on?(u.sense|(1<<(c-1))):(u.sense&~(1<<(c-1)));
  cb.dataset.busy=1;
  try{
    const r=await fetch('/api/sense',{method:'POST',body:JSON.stringify({unit:id,mask:m})});
    if(r.ok){u.sense=m;msg(`Sensing ${on?'on':'off'} for unit ${id} channel ${c}`,'ok')}
    else{msg((await r.json()).error,'err');cb.checked=!on}
  }catch(e){msg('Could not reach the screen','err');cb.checked=!on}
  delete cb.dataset.busy;
}

function swapGroups(a,b){
  [cfg.groups[a],cfg.groups[b]]=[cfg.groups[b],cfg.groups[a]];
  cfg.circuits.forEach(k=>{if(k.group==a)k.group=b;else if(k.group==b)k.group=a});
}
function moveCircuit(i,dir){
  const g=cfg.circuits[i].group;let j=i+dir;
  while(j>=0&&j<cfg.circuits.length&&cfg.circuits[j].group!=g)j+=dir;
  if(j<0||j>=cfg.circuits.length)return;
  [cfg.circuits[i],cfg.circuits[j]]=[cfg.circuits[j],cfg.circuits[i]];
}

document.addEventListener('change',e=>{
  const t=e.target,d=t.dataset;
  if(t.id=='title'){cfg.title=t.value.trim();mark()}
  else if(d.g!=null){if(!t.value.trim()){t.value=cfg.groups[d.g];msg('A group needs a name','err');return}
    cfg.groups[d.g]=t.value.trim();renderUnits();renderOrder();mark()}
  else if(d.name!=null)setName(d.name,t.value);
  else if(d.group!=null){circ(d.group).group=+t.value;renderOrder();mark()}
  else if(d.bulb!=null){circ(d.bulb).bulb=t.checked;renderOrder();mark()}
  else if(d.sense!=null)setSense(d.sense,t.checked);
  else if(d.rule){const k=circ(d.of),l=k[d.rule];
    if(t.checked){if(l.length>=8){t.checked=false;msg('At most 8 circuits per rule','err');return}l.push(t.value)}
    else k[d.rule]=l.filter(r=>r!=t.value);mark()}
  else if(d.timer!=null){const v=Math.max(0,Math.min(1440,parseInt(t.value)||0));t.value=v;circ(d.timer).timer=v;mark()}
  else if(d.confirm!=null){circ(d.confirm).confirm=t.checked;mark()}
  else if(d.suntimer!=null){circ(d.suntimer).suntimer=t.checked;renderOrder();mark()}
  else if(t.id=='ul'&&t.files[0]){const f=new FileReader();f.onload=()=>{
    try{const c=JSON.parse(f.result);if(!Array.isArray(c.groups)||!Array.isArray(c.circuits))throw 0;
      c.circuits.forEach(k=>{k.off=k.off||[];k.with=k.with||[];k.timer=k.timer||0});
      cfg=c;open={};renderAll();mark();msg('Layout loaded. Press Save to use it.')}
    catch(x){msg('That file is not a layout file','err')}t.value=''};f.readAsText(t.files[0])}
});

document.addEventListener('click',e=>{
  const t=e.target.closest('button');if(!t)return;const d=t.dataset;
  if(t.id=='addg'){if(cfg.groups.length<4){cfg.groups.push('Group '+(cfg.groups.length+1));renderGroups();renderUnits();renderOrder();mark()}}
  else if(d.gup!=null){swapGroups(+d.gup,+d.gup-1);renderAll();mark()}
  else if(d.gdn!=null){swapGroups(+d.gdn,+d.gdn+1);renderAll();mark()}
  else if(d.gdel!=null){const i=+d.gdel;
    if(cfg.circuits.some(k=>k.group==i)){msg('Move or hide its circuits first','err');return}
    cfg.groups.splice(i,1);cfg.circuits.forEach(k=>{if(k.group>i)k.group--});renderAll();mark()}
  else if(d.rules!=null){open[d.rules]=!open[d.rules];renderUnits()}
  else if(d.dreset!=null){const [u,c]=d.dreset.split('.');drawReset({unit:+u,ch:+c})}
  else if(t.id=='drawall'){if(confirm('Forget what every circuit draws?'))drawReset({all:true})}
  else if(d.oup!=null){moveCircuit(+d.oup,-1);renderOrder();mark()}
  else if(d.odn!=null){moveCircuit(+d.odn,1);renderOrder();mark()}
  else if(t.id=='dl'){cfg.title=$('title').value.trim();
    const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([JSON.stringify(cfg,null,1)],{type:'application/json'}));
    a.download='switch-panel-layout.json';document.body.appendChild(a);a.click();a.remove()}
  else if(t.id=='save')save();
  else if(t.id=='bmvsave'){const k=$('bmvkey').value.replace(/\s/g,'');if(!/^[0-9a-fA-F]{32}$/.test(k)){msg('The key is 32 letters and digits (0-9, a-f)','err');return}bmvSend(k)}
  else if(t.id=='bmvoff')bmvSend('');
  else if(t.id=='wsave'){const n=$('wssid').value.trim();if(!n){msg('Enter the network name','err');return}wifiSend(n,$('wpass').value)}
  else if(t.id=='wforget')wifiSend('','');
});

async function save(){
  cfg.title=$('title').value.trim();msg('Saving…');
  try{
    const r=await fetch('/api/config',{method:'POST',body:JSON.stringify(cfg)});
    const j=await r.json();
    if(r.ok){dirty=false;msg('Saved. The screen has been updated.','ok')}else msg(j.error,'err');
  }catch(e){msg('Could not reach the screen. Nothing was saved.','err')}
}

window.addEventListener('beforeunload',e=>{if(dirty){e.preventDefault();e.returnValue=''}});
load();setInterval(poll,2000);
</script></body></html>
)HTML";

#pragma once

// The circuit setup page, served at http://192.168.4.1 while the setup panel is open.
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

<h2>Backup</h2>
<p class=muted>Download keeps a copy of this layout, including unsaved changes. Loading a file replaces the layout on this page; press Save to use it.</p>
<div class=row><button id=dl>Download layout</button>
<label class=row>Load a layout file <input type=file id=ul accept=".json,application/json"></label></div>

<div class=bar><span id=msg class=muted></span><button id=save class=primary>Save</button></div>
</main>
<script>
let cfg=null,units=[],dirty=false,open={};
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
const ruleCount=k=>k.off.length+k.with.length+(k.timer?1:0)+(k.confirm?1:0);

async function load(){
  try{const r=await fetch('/api/state');const s=await r.json();cfg=s.config;units=s.units;renderAll();msg('')}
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
    const before=unitList().join();units=s.units;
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
    cfg.circuits.push({name,bulb:false,unit:u,ch:c,group:0,timer:0,confirm:false,off:[],with:[]});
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
  else if(d.oup!=null){moveCircuit(+d.oup,-1);renderOrder();mark()}
  else if(d.odn!=null){moveCircuit(+d.odn,1);renderOrder();mark()}
  else if(t.id=='dl'){cfg.title=$('title').value.trim();
    const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([JSON.stringify(cfg,null,1)],{type:'application/json'}));
    a.download='switch-panel-layout.json';document.body.appendChild(a);a.click();a.remove()}
  else if(t.id=='save')save();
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

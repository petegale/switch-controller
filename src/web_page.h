#pragma once

// The circuit setup page, served while the setup panel is open: at http://192.168.4.1 on the
// screen's own network, or at its address on your Wi-Fi once it has joined one.
// Plain HTML and JavaScript, no outside files, so it works with no internet.

static const char WEB_PAGE[] = R"HTML(<!doctype html>
<html lang=en><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>Switch panel setup</title>
<script>document.documentElement.className=localStorage.mode||'dark'</script>
<style>
/* The same colours as the screen, in the mode it's in now: see the palettes in ui.cpp */
:root{--r:8px;color-scheme:dark;--list:var(--card);--rim:transparent;--bg:#070f0e;--card:#1e312f;--ctl:#2f4a47;--edge:#3b5956;--text:#e6eeeb;--quiet:#9db1ad;--line:#2f4a47;--on:#22903e;--on-text:#000;--go:#22903e;--bad:#ff8d8a;--fault:#e0413a;--err:#c4302b;--err-text:#fff;--wave:#7fb5ad}
:root.light{color-scheme:light;--list:#f1f2f1;--rim:#8c8e8c;--bg:#fff;--card:#fff;--ctl:#dedfde;--edge:#8c8e8c;--text:#14181a;--quiet:#545b5f;--line:#cfd1cf;--on:#93dda3;--on-text:#14181a;--go:#1b7f38;--bad:#c4302b;--fault:#c4302b;--err:#f7b0ab;--err-text:#14181a;--wave:#7f8a90}
:root.night{--bg:#000;--card:#1a0606;--ctl:#320c0a;--edge:#641a18;--text:#d84a3c;--quiet:#b83c32;--line:#3a0e0c;--on:#c82a1e;--on-text:#000;--go:#ff3020;--bad:#ff3020;--fault:#ff3020;--err:#4a0b08;--err-text:#ff8a70;--wave:#b03a30}
*{box-sizing:border-box}
#waves{position:fixed;inset:0;z-index:-1;opacity:.13}
body{font-family:"Avenir Next",system-ui,-apple-system,sans-serif;margin:0;background:var(--bg);color:var(--text);line-height:1.4}
html{background:var(--bg)}html body{background:none}
main{max-width:560px;margin:auto;padding:12px 16px 90px}
h1{font-size:1.4em;font-weight:600;margin:.5em 0}
h2{font-size:1em;font-weight:600;color:var(--quiet);margin:1.6em 0 .5em}
p{margin:.6em 0}
input,select,button{font:inherit;color:inherit;min-height:46px;border-radius:var(--r);border:0}
input[type=text],input[type=password],input[type=number],select{width:100%;padding:0 12px;background:var(--card);border:1px solid var(--edge)}
button{cursor:pointer;background:var(--ctl);border:1px solid var(--rim);padding:0 16px}
button:disabled,input:disabled{opacity:.4;cursor:default}
button.main{background:var(--on);color:var(--on-text);width:100%;font-weight:600}
button.wide{width:100%}
button.plain,.item>.open,.item .arrow,.top button{border:0}
button.plain{background:none;color:var(--quiet)}
button.bad{background:none;color:var(--bad)}
:focus-visible{outline:2px solid var(--go);outline-offset:2px}
.list{background:var(--list);border:1px solid var(--edge);border-radius:var(--r);overflow:hidden}
.item{display:flex;align-items:center;gap:4px;border-top:1px solid var(--line);padding-right:6px;min-height:54px}
.item:first-child{border-top:0}
.item>.open{flex:1;min-width:0;display:flex;align-items:center;gap:10px;background:none;border-radius:0;text-align:left;padding:0 8px 0 14px;min-height:54px}
.item .name{font-weight:500;flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.item .arrow{width:44px;padding:0;flex:none;background:none}
.item .say{flex:1;padding:8px 8px 8px 14px}
.go::after{content:"›";color:var(--quiet);font-size:1.3em}
.lamp{width:16px;height:16px;border-radius:4px;flex:none;border:1px solid var(--quiet)}.lamp.on{background:var(--on);border-color:var(--go)}.lamp.fault{background:var(--fault);border-color:var(--fault)}
.state{color:var(--quiet)}.state.on{color:var(--go);font-weight:600}.state.fault{color:var(--bad)}
.quiet{color:var(--quiet);font-size:.93em}
.warn{color:var(--bad)}
.tick{display:flex;align-items:center;gap:12px;min-height:48px;cursor:pointer}
.tick input{appearance:none;-webkit-appearance:none;width:28px;height:28px;min-height:0;flex:none;margin:0;border-radius:6px;background:var(--card);border:1px solid var(--edge);display:grid;place-content:center;cursor:pointer}
.tick input:checked{background:var(--on);border-color:var(--go)}
.tick input:checked::after{content:"";width:7px;height:13px;border:solid var(--on-text);border-width:0 3px 3px 0;transform:rotate(45deg) translate(-1px,-1px)}
.stack>*{margin:0 0 10px}
.pair{display:flex;gap:10px}.pair>*{flex:1}#alarmrow select{flex:3}
.top{display:flex;align-items:center;gap:6px;margin:0 0 .4em -10px}
.top button{background:none;font-size:1.5em;padding:0 12px}
.top h1{margin:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
#msg{position:fixed;left:16px;right:16px;bottom:16px;max-width:528px;margin:auto;padding:13px 16px;border-radius:var(--r);background:var(--ctl);box-shadow:0 4px 18px #000a}
#msg:empty{display:none}
#msg.err{background:var(--err);color:var(--err-text)}
</style></head><body><div id=waves></div><main id=app><p class=quiet>Loading…</p></main>
<div id=msg role=status></div>
<script>
const AT=location.pathname.replace(/\/$/,'');   // the page's private address: requests go to the same place
// The same faint waves as the screen, as a picture that fills the window
{let p='';for(let k=-1;k<47;k++){const n=k*1.5;let d='M';for(let x=0;x<=800;x+=10)d+=`${x} ${(n*13-60+34*Math.sin(x/118+n*.055)+20*Math.sin(x/61-n*.09)+x*.06).toFixed(1)} `;p+=`<path d="${d}"/>`}
document.getElementById('waves').innerHTML=`<svg width="100%" height="100%" viewBox="0 0 800 850" preserveAspectRatio="xMidYMid slice" fill=none stroke=var(--wave) stroke-width=1.3>${p}</svg>`}
let cfg=null,rev=0,saves=0,units=[],info={},draft=null,draftKey=null,view='',busy=false,orderTimer=0,msgTimer=0,scanOn=false,sense={},testUntil=0,alarmHold=0;
const $=id=>document.getElementById(id),app=$('app');
const esc=s=>String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const key=k=>k.unit+'.'+k.ch;
const split=k=>k.split('.').map(Number);
const get=(c,kk)=>c.circuits.find(k=>key(k)==kk);
const nameOf=(c,kk)=>{const k=get(c,kk);return k?k.name||'This circuit':'Unit '+split(kk)[0]+' channel '+split(kk)[1]};
const unitInfo=id=>units.find(u=>u.id==id);
const heard=u=>u&&u.age<10;
const copy=o=>JSON.parse(JSON.stringify(o));
const where=kk=>{const[u,c]=split(kk);return`Unit ${u}, channel ${c}`};

function msg(t,bad){clearTimeout(msgTimer);$('msg').textContent=t||'';$('msg').className=bad?'err':'';if(t&&!bad)msgTimer=setTimeout(()=>msg(''),2500)}
async function post(url,o){
  let r;
  try{r=await fetch(AT+url,{method:'POST',body:JSON.stringify(o||{})})}
  catch(e){throw Error("Couldn't reach the screen. Is this phone still on its Wi-Fi?")}
  let j={};try{j=await r.json()}catch(x){}
  if(!r.ok){const e=Error(j.error||'Something went wrong');e.old=r.status==409;throw e}
  return j;
}
// Saves a layout. If it was changed somewhere else since this page read it, the screen says no:
// show the new one instead of undoing it.
async function save(c){
  saves++;
  try{rev=(await post('/api/config?rev='+rev,c)).rev;cfg=c}
  catch(e){
    if(!e.old)throw e;
    try{await reload()}catch(x){}
    throw Error("The layout was changed somewhere else, so this wasn't saved. This page now shows the new layout.");
  }finally{saves++}
}
async function reload(){const s=await(await fetch(AT+'/api/state')).json();adopt(s)}
function adopt(s){   // take the screen's layout, and draw the open page again
  units=s.units;info=s;cfg=s.config;rev=s.rev;clearTimeout(orderTimer);orderTimer=0;
  if(draft&&!get(cfg,draftKey)){draft=null;sense={};history.replaceState(null,'','#');show('')}
  else if(!view||draft||view=='more')show(view);
}
// The state shown for a channel: on, off, fault, or why it isn't known
function stateOf(kk){
  const[u,c]=split(kk),i=unitInfo(u);
  if(!heard(i))return'no signal';
  const s=i.ch[c-1];return!s||s=='-'?'not there':s;
}
const stateHtml=kk=>{const s=stateOf(kk);return`<span class="state ${s}" data-state="${kk}">${s}</span>`};

// Follows each circuit coming on through the rules. The screen makes the same check when saving.
function conflict(c){
  for(const s of c.circuits){
    const want={[key(s)]:1},q=[key(s)];
    while(q.length){
      const k=get(c,q.shift());if(!k)continue;const on=want[key(k)];
      const next=[...(on>0?k.off.map(r=>[r,-1]):[]),...k.with.map(r=>[r,on])];
      for(const[r,v]of next){
        if(!get(c,r)||want[r]==v)continue;
        if(want[r])return r==key(s)?`When ${s.name||'this'} comes on, the rules would turn it straight off again`
          :`When ${s.name||'this'} comes on, the rules would turn ${nameOf(c,r)} both on and off`;
        want[r]=v;q.push(r);
      }
    }
  }
  return null;
}

// ---- pages ----
function home(){
  const row=(k,list,j)=>`<div class=item><button class="open go" data-go="c/${key(k)}"><i class="lamp" data-lamp="${key(k)}"></i><span class=name>${esc(k.name)}</span>${stateHtml(key(k))}</button>
    <button class=arrow data-move="${key(k)}" data-dir=-1 aria-label="Move ${esc(k.name)} up" ${j?'':'disabled'}>↑</button>
    <button class=arrow data-move="${key(k)}" data-dir=1 aria-label="Move ${esc(k.name)} down" ${j<list.length-1?'':'disabled'}>↓</button></div>`;
  const block=(t,light)=>{const l=cfg.circuits.filter(k=>!!k.bulb==light);
    return l.length?`<h2>${t}</h2><div class=list>${l.map((k,j)=>row(k,l,j)).join('')}</div>`:''};
  app.innerHTML=`<h1>Switch panel setup</h1><div id=warn></div>
    ${cfg.circuits.length?block('Lights',true)+block('Everything else',false):'<p>No circuits yet. Add the first one below.</p>'}
    <p><button class=wide data-go=add>Add a circuit</button></p>
    <h2>Settings</h2><div class=list>
    <div class=item><button class="open go" data-go=battery><span class=name>Battery monitor</span><span class=state id=sumbmv></span></button></div>
    <div class=item><button class="open go" data-go=wifi><span class=name>Your Wi-Fi</span><span class=state id=sumwifi></span></button></div>
    <div class=item><button class="open go" data-go=more><span class=name>More</span><span class=state id=summore></span></button></div></div>`;
}
const top_=t=>`<div class=top><button data-back aria-label=Back>‹</button><h1>${esc(t)}</h1></div>`;
const tick=(id,label,on,dis)=>`<label class=tick><input type=checkbox id=${id} ${on?'checked':''} ${dis?'disabled':''}><span>${label}</span></label>`;

const isAlarm=(u,c)=>u.alarm&&u.alarm.unit==u.id&&u.alarm.ch==c;   // the relay used as the fault alarm
function free(){
  const out=[];
  units.filter(heard).forEach(u=>u.ch.forEach((s,i)=>{const kk=u.id+'.'+(i+1);if(s!='-'&&!get(cfg,kk)&&!isAlarm(u,i+1))out.push(kk)}));
  return out;
}
function addPage(){
  const f=free();
  app.innerHTML=top_('Add a circuit')+(f.length?`<p class=quiet>These channels aren't in use. Test turns one on for 3 seconds, so you can see what it is.</p>
    <div class=list>${f.map(kk=>`<div class=item><button class="open go" data-go="c/${kk}"><span class=name>${where(kk)}</span>${stateHtml(kk)}</button>
    <button data-test="${kk}">Test</button></div>`).join('')}</div>`
    :`<p>${units.some(heard)?'Every channel is in use.':'No switch units heard. Check their power and the NMEA 2000 cables.'}</p>`);
  app.dataset.free=f.join();
}

function rulesOf(kk){   // every rule that involves this circuit, from both ends
  const k=get(draft,kk),n=r=>esc(nameOf(draft,r)),out=[];
  k.off.forEach(r=>out.push([`Turns ${n(r)} off when it comes on`,kk,'off',r]));
  k.with.forEach(r=>out.push([`${n(r)} goes on and off with it`,kk,'with',r]));
  draft.circuits.forEach(o=>{if(o==k)return;
    if(o.with.includes(kk))out.push([`Follows ${esc(o.name)}, on and off`,key(o),'with',kk]);
    if(o.off.includes(kk))out.push([`Goes off when ${esc(o.name)} comes on`,key(o),'off',kk])});
  if(k.timer)out.push([`Turns off after ${esc(k.timer)} minute${k.timer==1?'':'s'}`,kk,'timer','']);
  return out;
}
function rulesHtml(){
  const r=rulesOf(draftKey);
  return(r.length?`<div class=list>${r.map(x=>`<div class=item><span class=say>${x[0]}</span><button class="arrow plain" data-unrule="${esc(x[1]+'|'+x[2]+'|'+x[3])}" aria-label="Remove this rule">✕</button></div>`).join('')}</div>`
    :'<p class=quiet>None.</p>')+'<p id=addrule><button data-addrule>Add a rule</button></p>';
}
function ruleForm(){
  const others=draft.circuits.filter(o=>key(o)!=draftKey);
  $('addrule').innerHTML=`<div class=stack><select id=rkind aria-label="Kind of rule">
    ${others.length?`<option value=off>When it comes on, turn off…</option><option value=with>Make another circuit follow it…</option><option value=follow>Make it follow another circuit…</option>`:''}
    <option value=timer>Turn it off after a time…</option></select>
    <select id=rwho aria-label=Circuit>${others.map(o=>`<option value="${key(o)}">${esc(o.name)}</option>`).join('')}</select>
    <input id=rmin type=number inputmode=numeric min=1 max=1440 placeholder=Minutes aria-label=Minutes>
    <div class=pair><button data-cancelrule>Cancel</button><button class=main data-saverule>Add</button></div></div>`;
  ruleKind();
}
function ruleKind(){const t=$('rkind').value=='timer';$('rwho').hidden=t;$('rmin').hidden=!t}

function circuitPage(kk){
  let k=get(cfg,kk);const isNew=!k;
  draft=copy(cfg);draftKey=kk;sense={};
  if(isNew){const[u,c]=split(kk);draft.circuits.push(k={name:'',bulb:false,unit:u,ch:c,timer:0,confirm:false,suntimer:false,off:[],with:[]})}
  k=get(draft,kk);
  app.innerHTML=top_(isNew?'New circuit':k.name)+`
    <div class=list><div class=item><span class=say>${where(kk)}, ${stateHtml(kk)}</span><button data-test="${kk}">Test</button></div></div>
    <p class=quiet id=testnote></p>
    <h2><label for=cname>Name</label></h2><input type=text id=cname maxlength=23 autocomplete=off value="${esc(k.name)}">
    <h2>Options</h2>
    ${tick('cbulb',"It's a light",k.bulb)}
    ${tick('cconfirm','Ask before switching',k.confirm)}
    ${tick('csun','Turn off 30 minutes after sunrise',k.suntimer)}
    <div id=senserow></div>
    <h2>Rules</h2><div id=rules>${rulesHtml()}</div>
    <p style="margin-top:28px"><button class=main data-back>Done</button></p>
    <p id=undo hidden><button class="wide plain" data-discard>Leave without saving</button></p>
    ${isNew?'':'<p><button class="wide bad" data-remove>Remove from the screen</button></p>'}`;
  if(isNew)$('cname').focus();
}
function senseRow(){   // appears once the unit has said what it senses
  const r=$('senserow');if(!r)return;
  const[u,c]=split(draftKey),i=unitInfo(u);
  if(!heard(i)||i.sense==null||c>8||i.jumper){r.innerHTML=i&&i.jumper?'<p class=quiet>Sensing is off on this unit: its jumper is fitted.</p>':'';return}
  if(!r.innerHTML)r.innerHTML=tick('csense',"Check for faults <span class=quiet>(untick if it has no sense wire)</span>",(i.sense>>(c-1))&1);
}

function batteryPage(){
  app.innerHTML=top_('Battery monitor')+`<p id=bmvstat></p>
    <h2>Show in the header</h2>${[[1,'Charge %'],[2,'Volts'],[4,'Amps'],[8,'Watts'],[16,'Time left']].map(([v,t])=>tick('bs'+v,t,info.bmv&&info.bmv.show&v)).join('')}
    <h2><label for=bmvkey>Encryption key</label></h2><div class=stack>
    <input type=text id=bmvkey placeholder="32 letters and numbers" maxlength=40 autocomplete=off autocapitalize=off>
    <button class=wide data-bmvsave>Save key</button><button class="wide bad" id=bmvoff data-bmvoff hidden>Turn off the battery monitor</button></div>
    <p class=quiet>For a Victron BMV-712. In VictronConnect, open the BMV, then the settings cog, then Product info. Turn on Instant Readout via Bluetooth, tap Show and copy the key.</p>`;
}
function wifiPage(){
  app.innerHTML=top_('Your Wi-Fi')+`<p id=wstat></p>
    <h2>Join a network</h2><div class=stack>
    <select id=wpick aria-label="Networks in range"><option value="">Looking for networks…</option></select>
    <input type=text id=wssid placeholder="Network name" maxlength=32 autocomplete=off autocapitalize=off hidden>
    <input type=password id=wpass placeholder=Password maxlength=63 autocomplete=off>
    <div class=pair><button data-scan>Look again</button><button class=main data-join>Join</button></div>
    <button class="wide bad" id=wforget data-forget hidden>Forget this network</button></div>
    <p class=quiet>The screen stays on this Wi-Fi, so your phone keeps its internet while you use this page. It's also used for updates.</p>`;
  scan();
}
function alarmRow(){
  const r=$('alarmrow');if(!r||Date.now()<alarmHold)return;
  const able=units.filter(u=>heard(u)&&u.alarm),used=kk=>cfg.circuits.some(k=>key(k)==kk||k.off.includes(kk)||k.with.includes(kk));
  if(!able.length){r.dataset.has='';r.innerHTML=`<p class=quiet>${units.some(heard)?'The switch units need newer firmware for this.':'No switch units heard.'}</p>`;return}
  const own=able.find(u=>isAlarm(u,u.alarm.ch)),far=able.find(u=>u.alarm.ch!=9),now=own||far,cur=now?now.alarm.unit+'.'+now.alarm.ch:'0.9';
  const l=[];able.forEach(u=>u.ch.forEach((s,i)=>{const kk=u.id+'.'+(i+1);if(i<8&&!used(kk)&&(s!='-'||kk==cur))l.push(kk)}));
  if(cur!='0.9'&&!l.includes(cur))l.push(cur);
  const has=cur+'|'+l;if(r.dataset.has==has)return;r.dataset.has=has;
  const t=cur=='0.9'?able[0].id+'.9':cur;
  r.innerHTML=`<div class=pair><select id=alarm aria-label="Fault alarm"><option value="0.9">Internal alarm (channel 9)</option>${l.map(kk=>`<option value="${kk}" ${kk==cur?'selected':''}>${where(kk)}</option>`).join('')}</select>
    <button data-test="${t}" data-sure=1>Test</button></div>`;
  live();
}
function morePage(){
  app.innerHTML=top_('More')+`
    <h2><label for=title>Title on the screen</label></h2><input type=text id=title maxlength=23 autocomplete=off value="${esc(cfg.title)}">
    <h2>Night mode</h2>${tick('autonight','Turn on when it gets dark',info.night)}
    <p class=quiet>It goes back at sunrise. To change it for one night, use the screen's settings.</p>
    <h2>Fault alarm</h2><div id=alarmrow></div>
    <p class=quiet>Sounds for 30 seconds when a circuit is on but has no power. Resetting the fault stops it sooner. For an external alarm, choose the channel it's wired to.</p>
    <h2>Test data</h2>${tick('testdata','Show made-up battery and tank readings',info.test)}
    <p class=quiet>For trying the battery and tank pages. The screen shows an alert while it's on.</p>
    <h2>Backup</h2><div class=stack><button class=wide data-download>Download the layout</button>
    <button class=wide data-upload>Load a layout file</button><input type=file id=file accept=".json,application/json" hidden></div>`;
  alarmRow();
}

// ---- moving between pages: the address changes, so the phone's Back button works ----
function show(v){
  view=v;draft=null;draftKey=null;scanOn=false;
  if(v.startsWith('c/')&&/^c\/\d+\.\d+$/.test(v))circuitPage(v.slice(2));
  else if(v=='add')addPage();else if(v=='battery')batteryPage();else if(v=='wifi')wifiPage();else if(v=='more')morePage();
  else{view='';home()}
  live();scrollTo(0,0);
}
const changed=()=>draft?JSON.stringify(draft)!=JSON.stringify(cfg)||Object.keys(sense).length>0:view=='more'&&$('title').value.trim()!=cfg.title;
function readForm(){
  if(draft){const k=get(draft,draftKey);if(k&&$('cname'))k.name=$('cname').value.trim()}
}
// Saves what the open page has changed. False, with a message, if it can't.
async function leave(){
  readForm();
  if(!changed())return true;
  try{
    if(draft){
      const k=get(draft,draftKey),untouched=!get(cfg,draftKey)&&JSON.stringify({...k,name:''})==JSON.stringify({name:'',bulb:false,unit:k.unit,ch:k.ch,timer:0,confirm:false,suntimer:false,off:[],with:[]});
      if(!k.name){
        if(untouched&&!Object.keys(sense).length)return true;   // opened from Add, nothing entered
        throw Error('Give it a name first');
      }
      if(draft.circuits.length>32)throw Error('The screen has room for 32 circuits');
      const c=conflict(draft);if(c)throw Error(c);
      if(JSON.stringify(draft)!=JSON.stringify(cfg))await save(draft);
      for(const s in sense){
        const[u,ch]=split(s),i=unitInfo(u);if(!i||i.sense==null)continue;
        const m=sense[s]?i.sense|1<<(ch-1):i.sense&~(1<<(ch-1));
        if(m!=i.sense){await post('/api/sense',{unit:u,mask:m});i.sense=m}
      }
    }else{
      const c={...cfg,title:$('title').value.trim()};await save(c);
    }
    msg('Saved');return true;
  }catch(e){msg(e.message,true);if($('undo'))$('undo').hidden=false;return false}
}
const hash=()=>decodeURIComponent(location.hash.slice(1));
let leaving=false;
async function route(){
  if(hash()==view||leaving)return;
  leaving=true;const ok=await leave();leaving=false;
  if(ok)show(hash());else history.pushState(null,'','#'+view);   // stay here
}
addEventListener('hashchange',route);
const back=()=>{location.hash=''};

// ---- the screen's news, every 2 seconds ----
function live(){
  document.querySelectorAll('[data-state]').forEach(e=>{const s=stateOf(e.dataset.state);e.textContent=s;e.className='state '+s});
  document.querySelectorAll('[data-lamp]').forEach(e=>e.className='lamp '+stateOf(e.dataset.lamp));
  document.querySelectorAll('[data-test]').forEach(b=>{
    const kk=b.dataset.test,s=stateOf(kk),ask=draft?$('cconfirm').checked:false,run=Date.now()<testUntil;
    b.disabled=run||s!='off'||ask;
    if(b.dataset.running&&!run){delete b.dataset.running;b.textContent='Test'}
    if($('testnote'))$('testnote').textContent=ask?'Test is off for circuits that ask before switching.':s=='off'||run?'Test turns it on for 3 seconds.':'';
  });
  if($('warn')){
    const ids=[...new Set([...units.map(u=>u.id),...cfg.circuits.map(k=>k.unit)])].sort((a,b)=>a-b),w=[];
    if(!units.length)w.push('No switch units heard. Check their power and the NMEA 2000 cables.');
    else ids.forEach(id=>{const u=unitInfo(id);
      if(!heard(u))w.push(`Unit ${id} isn't being heard. Check its power and NMEA 2000 cable.`);
      else if(u.duplicate)w.push(`Two units have ID ${id}. Give one of them a different ID.`)});
    if(info.clockbatt)w.push("The screen's clock battery is flat or missing. If you have just replaced the battery, restart the screen to get rid of this message.");
    $('warn').innerHTML=w.map(t=>`<p class=warn>${t}</p>`).join('');
  }
  const b=info.bmv||{},f=info.wifi||{};
  const volts=b.v!=null?`${b.v.toFixed(2)} V`:'';
  if($('sumbmv'))$('sumbmv').textContent=!b.set?'not set up':volts||'set up';
  if($('sumwifi'))$('sumwifi').textContent=!f.ssid?'not joined':f.connected?f.ssid:'not in range';
  if($('summore'))$('summore').textContent=info.test?'test data on':'';
  if($('bmvstat')){$('bmvstat').textContent=!b.set?'Not set up.':volts?`Receiving: ${volts}, ${b.a>0?'+':''}${b.a.toFixed(2)} A`:'Key saved. Close setup on the screen to see the readings.';$('bmvoff').hidden=!b.set}
  if($('wstat')){$('wstat').textContent=!f.ssid?'Not joined to a network.':f.connected?`Joined ${f.ssid}, at ${f.host}`:`Trying to join ${f.ssid}. If this stays, check the password.`;$('wforget').hidden=!f.ssid}
  if(view=='add'&&free().join()!=app.dataset.free&&Date.now()>testUntil)addPage();
  if(draft)senseRow();
  alarmRow();
}
async function poll(){
  const n=saves;
  try{const s=await(await fetch(AT+'/api/state')).json();units=s.units;info=s;
    if(s.mode&&s.mode!=document.documentElement.className)document.documentElement.className=localStorage.mode=s.mode;
    if(!cfg){cfg=s.config;rev=s.rev;show(hash())}
    // Changed on another phone: take it, unless something here isn't saved yet
    else if(s.rev!=rev&&n==saves&&!(saves%2)&&!orderTimer&&!leaving&&!$('rkind')&&(readForm(),!changed()))adopt(s);
    else live();
    if(poll.lost){poll.lost=false;msg('')}}
  catch(e){poll.lost=true;msg("Lost contact with the screen. Is this phone still on its Wi-Fi?",true)}
}
async function scan(){
  if(scanOn)return;scanOn=true;const p=$('wpick');p.innerHTML='<option value="">Looking for networks…</option>';let nets=[];
  try{await post('/api/scan');
    for(let i=0;i<12&&scanOn;i++){await new Promise(r=>setTimeout(r,1000));
      try{const s=await(await fetch(AT+'/api/scan')).json();if(s.state!='scanning'){nets=s.nets;break}}catch(e){}}   // the setup network can drop out for a moment
  }catch(e){msg(e.message,true)}
  if(!scanOn||!$('wpick'))return;scanOn=false;
  p.innerHTML=(nets.length?'<option value="">Choose a network</option>':'<option value="">No networks found</option>')
    +nets.map(n=>`<option value="${esc(n.ssid)}">${esc(n.ssid)}${n.open?' (no password)':''}</option>`).join('')+'<option value="*">Another name…</option>';
}

// ---- taps and typing ----
let alive=0;
function use(){if(Date.now()-alive>60000){alive=Date.now();fetch(AT+'/api/alive',{method:'POST'}).catch(()=>{})}}   // so setup doesn't close while in use
addEventListener('input',use);addEventListener('click',use);

const act=async(f,ok)=>{try{await f();if(ok)msg(ok);await poll()}catch(e){msg(e.message,true)}};
document.addEventListener('change',e=>{
  const t=e.target,k=draft&&get(draft,draftKey);
  if(t.id=='cbulb')k.bulb=t.checked;
  else if(t.id=='cconfirm'){k.confirm=t.checked;live()}
  else if(t.id=='csun')k.suntimer=t.checked;
  else if(t.id=='csense')sense[draftKey]=t.checked;
  else if(t.id=='rkind')ruleKind();
  else if(t.id.startsWith('bs')){let s=0;[1,2,4,8,16].forEach(v=>{if($('bs'+v).checked)s|=v});act(()=>post('/api/bmv',{show:s}),'Saved')}
  else if(t.id=='alarm'){const[unit,ch]=split(t.value);alarmHold=Date.now()+2500;act(()=>post('/api/alarm',{unit,ch}),'Saved')}
  else if(t.id=='autonight')act(()=>post('/api/night',{on:t.checked}),'Saved');
  else if(t.id=='testdata')act(()=>post('/api/bmv',{test:t.checked}),t.checked?'Test data on':'Test data off');
  else if(t.id=='wpick')$('wssid').hidden=t.value!='*';
  else if(t.id=='file'&&t.files[0]){const f=new FileReader();f.onload=()=>{t.value='';loadFile(f.result)};f.readAsText(t.files[0])}
});
async function loadFile(text){
  let c;
  try{c=JSON.parse(text);if(!Array.isArray(c.circuits))throw 0;
    c.circuits.sort((a,b)=>(a.group||0)-(b.group||0));delete c.groups;   // older files had groups: keep their order
    c.circuits.forEach(k=>{delete k.group;k.off=k.off||[];k.with=k.with||[];k.timer=k.timer||0});
  }catch(x){msg('That file is not a layout file',true);return}
  if(!confirm(`Replace the layout on the screen with this file (${c.circuits.length} circuits)?`))return;
  await act(async()=>{await save(c);await reload()},'Layout loaded');
}
function move(kk,dir){
  const a=cfg.circuits,i=a.findIndex(k=>key(k)==kk),light=!!a[i].bulb;let j=i+dir;
  while(a[j]&&!!a[j].bulb!=light)j+=dir;
  if(!a[j])return;[a[i],a[j]]=[a[j],a[i]];
  home();live();
  const b=document.querySelector(`[data-move="${kk}"][data-dir="${dir}"]`);if(b)b.focus();
  clearTimeout(orderTimer);orderTimer=setTimeout(saveOrder,1200);   // once, after the last tap
}
async function saveOrder(){orderTimer=0;try{await save(cfg);msg('Saved')}catch(e){msg(e.message,true)}}

document.addEventListener('click',async e=>{
  const t=e.target.closest('button');if(!t||t.disabled)return;const d=t.dataset;
  if(d.go){if(orderTimer){clearTimeout(orderTimer);await saveOrder()}location.hash=d.go}
  else if('back'in d)back();
  else if('discard'in d){draft=null;sense={};view='';msg('');history.pushState(null,'','#');show('')}
  else if(d.move)move(d.move,+d.dir);
  else if(d.test){
    const[unit,ch]=split(d.test);if(draft)readForm();
    if(!d.sure&&!get(cfg,d.test)&&!confirm("This turns on whatever is wired to this channel for 3 seconds. Is that safe?"))return;
    try{await post('/api/test',{unit,ch});testUntil=Date.now()+4500;t.dataset.running=1;t.textContent='On…';t.disabled=true;setTimeout(live,4600)}
    catch(x){msg(x.message,true)}
  }
  else if('addrule'in d)ruleForm();
  else if('cancelrule'in d)$('rules').innerHTML=rulesHtml();
  else if('saverule'in d){
    readForm();const next=copy(draft),k=get(next,draftKey),kind=$('rkind').value,who=$('rwho').value;
    if(kind=='timer'){const m=parseInt($('rmin').value);if(!(m>=1&&m<=1440)){msg('Enter 1 to 1440 minutes',true);return}k.timer=m}
    else{
      const from=kind=='follow'?get(next,who):k,to=kind=='follow'?draftKey:who,l=from[kind=='off'?'off':'with'];
      if(!l.includes(to)){if(l.length>=8){msg('At most 8 circuits per rule',true);return}l.push(to)}
      const c=conflict(next);if(c){msg(c+'. Not added.',true);return}
    }
    draft=next;msg('');$('rules').innerHTML=rulesHtml();
  }
  else if(d.unrule){const[kk,kind,r]=d.unrule.split('|'),k=get(draft,kk);if(kind=='timer')k.timer=0;else k[kind]=k[kind].filter(x=>x!=r);$('rules').innerHTML=rulesHtml()}
  else if('remove'in d){
    const kk=draftKey,n=nameOf(cfg,kk);if(!confirm(`Remove ${n} from the screen? Its rules go too.`))return;
    const c=copy(cfg);c.circuits=c.circuits.filter(k=>key(k)!=kk);c.circuits.forEach(k=>{k.off=k.off.filter(r=>r!=kk);k.with=k.with.filter(r=>r!=kk)});
    try{await save(c);draft=null;sense={};view='';history.pushState(null,'','#');show('');msg(`${n} removed`)}catch(x){msg(x.message,true)}
  }
  else if('bmvsave'in d){const k=$('bmvkey').value.replace(/\s/g,'');if(!/^[0-9a-f]{32}$/i.test(k)){msg('The key is 32 characters: 0 to 9 and A to F',true);return}act(async()=>{await post('/api/bmv',{key:k});$('bmvkey').value=''},'Key saved')}
  else if('bmvoff'in d){if(confirm('Turn off the battery monitor? You would need the key to set it up again.'))act(()=>post('/api/bmv',{key:''}),'Battery monitor turned off')}
  else if('scan'in d)scan();
  else if('join'in d){const p=$('wpick').value,ssid=p=='*'?$('wssid').value.trim():p;if(!ssid){msg('Choose a network first',true);return}
    act(async()=>{await post('/api/wifi',{ssid,pass:$('wpass').value});$('wpass').value=''},`Joining ${ssid}`)}
  else if('forget'in d){if(confirm('Forget this network?'))act(()=>post('/api/wifi',{ssid:'',pass:''}),'Network forgotten')}
  else if('download'in d){const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([JSON.stringify(cfg,null,1)],{type:'application/json'}));
    a.download='switch-panel-layout.json';document.body.appendChild(a);a.click();a.remove()}
  else if('upload'in d)$('file').click();
});
addEventListener('beforeunload',e=>{if(!cfg)return;readForm();if(changed()||orderTimer){e.preventDefault();e.returnValue=''}});
fetch(AT+'/api/time',{method:'POST',body:JSON.stringify({t:Math.floor(Date.now()/1000)})}).catch(()=>{});
poll();setInterval(poll,2000);
</script></body></html>
)HTML";

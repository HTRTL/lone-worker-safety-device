const root=document.querySelector('#root'), toast=document.querySelector('#toast');
const ctx={csrf:null,data:null,page:'Overview',sim:'SIM-001',busy:false,evidence:[],evidenceSig:"",locationRuns:[]};
const esc=x=>String(x??'—').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
const time=x=>x?new Date(x*1000).toLocaleTimeString('en-GB',{hour:'2-digit',minute:'2-digit',second:'2-digit'}):'—';
const age=x=>x?Math.max(0,Math.round(Date.now()/1000-x))+'s ago':'Never';
const badge=(s,c='')=>`<span class="pill ${c}">${esc(s)}</span>`;
const btn=(text,action,serial='',id='',cls='')=>`<button class="${cls}" data-action="${action}" data-serial="${esc(serial)}" data-id="${esc(id)}">${esc(text)}</button>`;
const label=k=>({'alert.concern':'Welfare concern','alert.sos_test':'TEST SOS','visit.started':'Checked in','visit.ended':'Checked out','visit.overdue_local':'Overdue visit'}[k]||k);
async function api(path,body){
 const o={headers:{'Content-Type':'application/json','X-CSRF-Token':ctx.csrf||''}};
 if(body!==undefined){o.method='POST';o.body=JSON.stringify(body)}
 const r=await fetch(path,o);const data=await r.json();
 if(!r.ok){const e=new Error(data.error||'Request failed');e.status=r.status;throw e}return data;
}
let timer;function notify(t){toast.textContent=t;toast.classList.add('show');clearTimeout(timer);timer=setTimeout(()=>toast.classList.remove('show'),3500)}
function login(err=''){ctx.csrf=null;ctx.locationRuns=[];ctx.evidence=[];ctx.evidenceSig="";ctx.data=null;ctx.page="Overview";root.innerHTML=`<div class="login"><div class="brand"><span class="brandmark"></span> Lone worker</div><h1 class="login-title">Operations workspace</h1><p>Sign in to your test management portal.</p><div class="warning">TEST MODE · No emergency response</div><form id="login"><label>Username<input name="username" value="owner" autocomplete="username" required></label><label>Password<input name="password" type="password" autocomplete="current-password" required></label><p class="error">${esc(err)}</p><button class="primary">Sign in</button></form></div>`;}
function locationText(x){let l=x.location;return l?`<p><strong>GNSS snapshot:</strong> ${Number(l.lat).toFixed(6)}, ${Number(l.lon).toFixed(6)} · ${time(l.fix_utc)} · ${l.delay_seconds}s after button press · ${age(l.fix_utc)}</p>`:'<p>Location unavailable / awaiting fix (no live tracking)</p>'}
function incidents(d){return d.incidents.length?d.incidents.map(i=>`<article class="alert ${i.severity==='sos'?'sos':''}"><div class="row"><h3>${esc(i.worker)} · ${i.severity==='sos'?'TEST SOS':'Welfare concern'}</h3>${badge(i.unacknowledged?'Awaiting acknowledgement':'Acknowledged',i.unacknowledged?'warn':'ok')}</div><p>${esc(i.serial)} · ${esc(i.team)} · received ${time(i.opened)}</p>${locationText(i)}<div class="actions">${d.pending.filter(e=>e.serial===i.serial&&e.incident===i.id).map(e=>btn('Acknowledge #'+e.id,'ack',e.serial,e.id,'primary small')).join('')}${i.unacknowledged?'':btn('Resolve incident','resolve',i.serial,i.id,'small')}</div></article>`).join(''):'<div class="empty">No open incidents. Incoming test alerts appear here.</div>'}
function visits(d){return d.visits.length?d.visits.map(v=>`<div class="item"><div><strong>${esc(v.worker)}</strong><p>${esc(v.serial)} · ${esc(v.team)} · received ${time(v.received)}</p>${locationText(v)}</div><div>${badge(v.overdue?'Overdue':'In progress',v.overdue?'warn':'ok')}<p>Due ${time(v.due)}</p></div></div>`).join(''):'<div class="empty">No active visits.</div>'}
function events(d,limit=60){return d.events.length?`<div class="tablewrap"><table><thead><tr><th>Event</th><th>Worker / device</th><th>Received</th><th>Status</th></tr></thead><tbody>${d.events.slice(0,limit).map(e=>`<tr><td>${esc(label(e.kind))} #${e.id}</td><td>${esc(e.worker)} · ${esc(e.serial)}</td><td>${time(e.received)}</td><td>${badge(e.incident?(e.ack_at?'Acknowledged':'Awaiting ack'):'API recorded',e.incident&&!e.ack_at?'warn':'ok')}</td></tr>`).join('')}</tbody></table></div>`:'<div class="empty">No events recorded yet.</div>'}
function simulator(d){let sim=d.devices.find(x=>x.serial===ctx.sim);if(!sim)sim=d.devices.find(x=>x.transport==='simulator');if(!sim)return '';return `<div class="card"><div class="sectionhead"><h2>Device simulator</h2>${badge('Virtual')}</div><div class="sim-controls"><select id="sim-select" aria-label="Simulator device">${d.devices.filter(x=>x.transport==='simulator').map(x=>`<option value="${x.serial}" ${x.serial===sim.serial?'selected':''}>${esc(x.worker)} · ${x.serial}</option>`).join('')}</select><div class="row">${badge(d.visits.some(v=>v.serial===sim.serial)?'Checked in':'Checked out','ok')}${badge(sim.online?'Online':'Offline',sim.online?'ok':'warn')}</div><div class="devicevisual"><div class="unit"><span class="led"></span>${btn('↪','green',sim.serial,'','green')}${btn('!','amber',sim.serial,'','amber')}${btn('SOS','red',sim.serial,'','red')}</div><div class="legend"><strong>Check in / out</strong><strong>Welfare concern</strong><strong>TEST SOS</strong></div></div><p>Simulated buttons use the same event processor as the physical device.</p><div class="split">${btn(sim.online?'Mark offline':'Mark online',sim.online?'offline':'online',sim.serial)}${btn(sim.privacy?'Privacy on':'Privacy off','privacy',sim.serial)}</div><label>Battery status <input id="sim-battery" type="number" min="0" max="100" value="${sim.battery??95}"></label>${btn('Send battery update','battery',sim.serial)}</div></div>`}
function deviceCard(x,settings){return `<div class="card"><div class="sectionhead"><div><h2>${esc(x.serial)}</h2><p>${esc(x.label)} · ${esc(x.worker)}</p></div>${badge(x.online?'Online':'Offline',x.online?'ok':'warn')}</div><div class="kv"><small>Team</small><strong>${esc(x.team)}</strong></div><div class="kv"><small>Battery</small><strong>${x.battery==null?'Unknown':Math.round(x.battery)+'%'}${x.volts==null?'':' · '+x.volts.toFixed(3)+' V'}</strong></div><div class="kv"><small>Last seen</small><strong>${age(x.last_seen)}</strong></div><div class="kv"><small>Transport</small><strong>${esc(x.transport==='wifi'?'Wi-Fi':x.transport==='cellular'?'4G':x.transport)}</strong></div><div class="kv"><small>Firmware</small><strong>${esc(x.firmware)}</strong></div><div class="kv"><small>Privacy / location</small><strong>${x.privacy==null?'Unknown':x.privacy?'On':'Off'} · ${x.transport==="simulator"?"Simulated":(x.firmware?.startsWith("0.3.")||x.firmware?.startsWith("0.4."))?"Event-only GNSS":"GPS not enabled"}</strong></div><div class="kv"><small>Storage / queue</small><strong>${esc(x.storage)} / ${esc(x.queue_count)}</strong></div><div class="kv"><small>Recording</small><strong>${x.transport==='simulator'?'Not simulated':x.recording==null?'Unknown':x.recording?'Active':'Idle'}</strong></div><div class="kv"><small>Config version</small>${badge(x.applied_version===x.config_version?'Applied v'+x.config_version:'Pending v'+x.config_version,x.applied_version===x.config_version?'ok':'warn')}</div>${settings?`<form class="settings-form" data-serial="${x.serial}"><label>Visit duration (seconds)<input name="seconds" type="number" min="60" max="10800" required value="${x.visit_seconds}"></label><p>Applies to new visits. Local audio limit 30 seconds; GNSS snapshots for check-in and alerts only; no continuous tracking.</p><button class="primary">Save configuration</button></form>`:''}</div>`}
function evidenceView(){
 const items=ctx.evidence;
 return `<section class="card"><div class="sectionhead"><h2>Events &amp; evidence</h2>${badge('TEST ONLY','warn')}</div>
 <div class="warning">For ease of testing only. Audio copies and alert locations are retained in the prototype database. Do not use real client recordings. Production retrieval permissions and retention policy will be enforced separately. Routine visit locations are not archived here.</div>
 ${btn('Refresh evidence','evidence','','','small')}
 ${items.length?items.map(p=>`<article class="evidence-item"><div class="row"><h3>${esc(label(p.kind))} #${p.id} · ${esc(p.worker)}</h3>${badge(p.resolved?'Resolved':p.ack_at?'Acknowledged':'Awaiting acknowledgement',p.ack_at?'ok':'warn')}</div>
 <p>${esc(p.serial)} · Incident #${p.incident} · ${p.visit?'Visit #'+p.visit:'No visit'}</p>
 <div class="kv"><small>API received</small><strong>${esc(new Date(p.received*1000).toLocaleString('en-GB'))}</strong></div>
 <div class="kv"><small>Device uptime at event</small><strong>${(p.uptime/1000).toFixed(1)}s (not UTC)</strong></div>
 <div class="kv"><small>Acknowledged</small><strong>${p.ack_at?esc(new Date(p.ack_at*1000).toLocaleString('en-GB')):'Not yet'}</strong></div>
 <div class="kv"><small>Incident resolved</small><strong>${p.resolved?esc(new Date(p.resolved*1000).toLocaleString('en-GB')):'Not yet'}</strong></div>
 ${p.location?`<div class="kv"><small>GNSS snapshot</small><strong>${p.location.lat.toFixed(6)}, ${p.location.lon.toFixed(6)}</strong></div><p>Fix UTC: ${esc(new Date(p.location.fix_utc*1000).toISOString())} · ${p.location.delay_seconds}s after event</p>`:'<p>No archived GNSS fix available.</p>'}
 ${p.audio.length?p.audio.map(a=>`<div class="evidence-audio"><strong>${esc(a.name)}</strong><p>${((a.size-44)/32000).toFixed(1)}s · ${Math.round(a.size/1024)} KB · Recording session #${a.session}</p><audio controls preload="none" src="/portal/evidence/audio/${encodeURIComponent(a.name)}"></audio><p><a download="${esc(a.name)}" href="/portal/evidence/audio/${encodeURIComponent(a.name)}">Download WAV</a></p><small class="audio-hash">SHA-256: ${esc(a.sha256)}</small></div>`).join(''):'<p>No test audio copy available. Arm recording via serial R before triggering a new alert.</p>'}
 <p><a href="/portal/evidence/packet/${p.id}.zip" download>Download evidence packet (ZIP)</a></p></article>`).join(''):'<div class="empty">No physical-device alert evidence recorded yet.</div>'}</section>`
}
function distance(a,b){
 if(!a||!b||a.lat==null||b.lat==null)return null;
 const rad=x=>x*Math.PI/180,dLat=rad(b.lat-a.lat),dLon=rad(b.lon-a.lon);
 const h=Math.sin(dLat/2)**2+Math.cos(rad(a.lat))*Math.cos(rad(b.lat))*Math.sin(dLon/2)**2;
 return 6371000*2*Math.asin(Math.sqrt(Math.min(1,Math.max(0,h))));
}
function fixCard(name,f,ref){
 const error=distance(f,ref);
 return `<div class="loc-fix"><div class="row"><strong>${name}</strong>${badge(f.status,f.status==='fix'?'ok':'warn')}</div>
 <div class="kv"><small>Time to result</small><strong>${(f.elapsed_ms/1000).toFixed(1)}s</strong></div>
 <div class="kv"><small>Coordinates</small><strong>${f.lat==null?'—':f.lat.toFixed(6)+', '+f.lon.toFixed(6)}</strong></div>
 <div class="kv"><small>Reported accuracy</small><strong>${f.accuracy_m==null?'Not provided':f.accuracy_m+'m'}</strong></div>
 ${name==='GNSS'?'<div class="kv"><small>Satellite count / HDOP</small><strong>'+esc(f.satellites??'—')+' / '+esc(f.hdop??'—')+'</strong></div>':''}
 <div class="kv"><small>Distance from reference</small><strong>${error==null?'—':Math.round(error)+'m'}</strong></div>
 ${name==='Cellular'&&error!=null&&f.accuracy_m!=null?badge(error<=f.accuracy_m?'Within reported radius':'Outside reported radius',error<=f.accuracy_m?'ok':'warn'):''}</div>`;
}
function comparisonPlot(r){
 if(!r.reference)return '';
 const ref=r.reference;const rad=Math.PI/180;
 const points=[['GNSS',r.gnss,'#198754'],['Cellular',r.lbs,'#d38e23']].filter(x=>x[1].lat!=null).map(([name,f,color])=>({name,color,x:(f.lon-ref.lon)*111320*Math.cos(ref.lat*rad),y:(f.lat-ref.lat)*111320,r:f.accuracy_m||0}));
 if(!points.length)return '';
 const scale=Math.max(30,...points.map(p=>Math.max(Math.abs(p.x),Math.abs(p.y))+p.r))*1.15;
 const k=95/scale;
 return `<svg class="loc-plot" viewBox="0 0 340 235" role="img" aria-label="Relative location comparison, north up"><rect x="60" y="5" width="220" height="220" rx="8" fill="#eef1ed"/><path d="M170 15V215M70 115H270" stroke="#c3cbc2" stroke-dasharray="4 4"/><text x="170" y="14" text-anchor="middle" font-size="10">N</text>${points.map(p=>`<circle cx="${170+p.x*k}" cy="${115-p.y*k}" r="${p.r*k}" fill="${p.color}" opacity=".13" stroke="${p.color}"/>`).join('')}<circle cx="170" cy="115" r="4" fill="#2563eb"/>${points.map(p=>`<circle cx="${170+p.x*k}" cy="${115-p.y*k}" r="5" fill="${p.color}" stroke="white"/>`).join('')}<text x="70" y="221" font-size="10">${Math.round(scale)}m from centre to edge (approx.)</text></svg><p>Blue = reference · Green = GNSS · Orange = cellular estimate and reported radius. Local approximation, not a street map.</p>`;
}
function locationsView(){
 const runs=ctx.locationRuns;
 return `<section class="card"><div class="sectionhead"><h2>Location testing</h2>${badge('OPT-IN TEST','warn')}</div>
 <div class="warning">Stay at a known reference position for one run. On an idle device with privacy off, send <strong>M</strong>, then <strong>LOC</strong> in serial monitor. The modem performs one vendor cellular lookup followed by a GNSS attempt. Results upload over Wi-Fi; no continuous tracking. Samples are volatile (up to 24 hours or server restart), separate from incident evidence.</div>
 <div class="actions">${btn('Refresh results','locations')}${btn('Clear all test results','clear-locations')}${btn('Export JSON','export-locations')}</div>
 ${runs.length?runs.map(r=>`<article class="evidence-item"><div class="row"><h3>${esc(r.label||'Test #'+r.run_id)}</h3><small>${esc(new Date(r.received*1000).toLocaleString('en-GB'))} received · ${esc(r.serial)}</small></div>
 <div class="loc-grid">${fixCard('GNSS',r.gnss,r.reference)}${fixCard('Cellular',r.lbs,r.reference)}</div>
 ${comparisonPlot(r)}
 <form class="location-reference" data-id="${r.run_id}"><label>Test label <input name="label" maxlength="100" value="${esc(r.label)}" placeholder="e.g. indoors, handbag"></label><div class="loc-grid"><label>Reference latitude <input name="lat" type="number" step="any" min="-90" max="90" value="${r.reference?.lat??''}" required></label><label>Reference longitude <input name="lon" type="number" step="any" min="-180" max="180" value="${r.reference?.lon??''}" required></label></div><button class="primary small">Save reference</button></form></article>`).join(''):'<div class="empty">No location tests received yet.</div>'}</section>`;
}

function render(){const d=ctx.data;if(!d)return;const stats=[['Active visits',d.visits.length],['Open incidents',d.incidents.length],['Overdue visits',d.visits.filter(v=>v.overdue).length],['Devices online',d.devices.filter(x=>x.online).length+'/'+d.devices.length]];
 let content='';
 if(ctx.page==='Overview')content=`<div class="stats">${stats.map(([s,v],i)=>`<div class="stat ${i===1&&v?'red':''}"><small>${s}</small><div class="num">${v}</div></div>`).join('')}</div><div class="dashboard"><div class="column"><section class="card"><div class="sectionhead"><h2>Open incidents</h2><small>Manager response</small></div>${incidents(d)}</section><section class="card"><div class="sectionhead"><h2>Visits in progress</h2></div>${visits(d)}</section><section class="card"><div class="sectionhead"><h2>Recent activity</h2>${btn('View all','nav','','Activity','small')}</div>${events(d,5)}</section></div>${simulator(d)}</div>`;
 if(ctx.page==='Devices'||ctx.page==='Settings')content=`<div class="devicegrid">${d.devices.map(x=>deviceCard(x,ctx.page==='Settings')).join('')}</div>`;
 if(ctx.page==='Evidence')content=evidenceView();
 if(ctx.page==='Location tests')content=locationsView();
 if(ctx.page==='Activity')content=`<section class="card"><div class="sectionhead"><h2>Recent test events</h2><small>Latest 60 · receipt time, not occurrence time</small></div>${events(d)}</section>`;
 root.innerHTML=`<div class="shell"><aside class="side"><div class="brand"><span class="brandmark"></span> Lone worker</div><nav class="nav">${['Overview','Devices','Activity','Evidence','Location tests','Settings'].map(p=>btn(p,'nav','',p,ctx.page===p?'active':'')).join('')}</nav><div class="foot">Test prototype<br>Owner workspace<br>No external monitoring</div></aside><section class="content"><header class="bar"><div><strong>Prototype organisation</strong> <small> / Account owner</small></div>${btn('Sign out','logout')}</header><div class="warning">TEST MODE · No emergency response · Restricted engineering test</div><div class="heading"><div><h1>${ctx.page==='Overview'?'Team overview':ctx.page}</h1><p>${ctx.page==='Overview'?'Visits, incidents and connected devices.':ctx.page==='Settings'?'Versioned bench configuration.':ctx.page==='Devices'?'Physical and simulated device status.':ctx.page==='Evidence'?'Retained test alert packets.':ctx.page==='Location tests'?'Compare deliberate GNSS and cellular samples.':'Test operational event log.'}</p></div><small>Updated ${time(d.now)}</small></div>${content}</section></div>`;
}
async function refresh(force=false){if(!ctx.csrf||ctx.busy&&!force)return;try{ctx.data=await api('/portal/snapshot');if(ctx.page==='Evidence'){
 const packets=(await api('/portal/evidence')).packets;const sig=JSON.stringify(packets);
 if(force||(sig!==ctx.evidenceSig&&!Array.from(root.querySelectorAll('audio')).some(a=>!a.paused&&!a.ended))){ctx.evidence=packets;ctx.evidenceSig=sig;render()}
 }else if(ctx.page==='Location tests'){
 const runs=(await api('/portal/location-tests')).runs;
 if(force||(!document.activeElement?.matches('input,select,button')&&JSON.stringify(runs)!==JSON.stringify(ctx.locationRuns))){ctx.locationRuns=runs;render()}
 }else if(force||!document.activeElement?.matches('input,select,button'))render()}catch(e){if(e.status===401)login();else notify(e.message)}}
root.addEventListener('submit',async e=>{e.preventDefault();const f=e.target;const data=Object.fromEntries(new FormData(f));ctx.busy=true;try{
 if(f.id==='login'){const r=await api('/portal/login',data);ctx.csrf=r.csrf;await refresh(true)}
 else if(f.classList.contains('location-reference')){await api('/portal/location-tests/reference',{run_id:Number(f.dataset.id),lat:Number(data.lat),lon:Number(data.lon),label:data.label});notify('Reference saved');await refresh(true)}
 else if(f.classList.contains('settings-form')){await api('/portal/config',{serial:f.dataset.serial,visit_seconds:Number(data.seconds)});notify('Configuration saved');await refresh(true)}
 }catch(e){if(f.id==='login')login(e.message);else notify(e.message)}finally{ctx.busy=false}});
root.addEventListener('change',e=>{if(e.target.id==='sim-select'){ctx.sim=e.target.value;render()}});
root.addEventListener('click',async e=>{const b=e.target.closest('[data-action]');if(!b||ctx.busy)return;let {action,serial,id}=b.dataset;if(action==='nav'){ctx.page=id;render();if(id==='Evidence'||id==='Location tests')await refresh(true);return}
 if(action==='evidence'||action==='locations'){await refresh(true);return}
 if(action==='export-locations'){
  const blob=new Blob([JSON.stringify({test:true,runs:ctx.locationRuns},null,2)],{type:'application/json'});
  const url=URL.createObjectURL(blob),a=document.createElement('a');a.href=url;a.download='location-tests.json';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);return;
 }
 if(action==='clear-locations'){if(confirm('Delete all location test results?')){ctx.busy=true;try{await api('/portal/location-tests/clear',{});await refresh(true)}catch(e){notify(e.message)}finally{ctx.busy=false}}return}
 ctx.busy=true;b.disabled=true;try{
 if(action==='logout'){await api('/portal/logout',{});login();return}
 if(action==='ack'||action==='resolve')await api('/portal/'+action,{serial,id:Number(id)});
 else {const payload={serial,action};if(action==='battery')payload.battery=Number(document.querySelector('#sim-battery').value);await api('/portal/simulate',payload)}
 notify(action==='ack'?'Acknowledged in test portal':action==='resolve'?'Incident resolved':'Test event updated');await refresh(true)
 }catch(e){notify(e.message)}finally{ctx.busy=false;b.disabled=false}});
(async()=>{try{ctx.csrf=(await api('/portal/session')).csrf;await refresh(true)}catch{login()}setInterval(refresh,2500)})();

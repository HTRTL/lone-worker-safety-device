/* Geographic field-test map. No third-party code or tile requests by default. */
const fieldMap = (() => {
 const W=480,H=340,TILE=256,MAX_LAT=85.05112878,R=6371000,rad=Math.PI/180;
 const colours={Cellular:'#c77b14',GNSS:'#198754',Reference:'#2563eb'};
 const valid=f=>f&&Number.isFinite(f.lat)&&Number.isFinite(f.lon)&&Math.abs(f.lat)<=MAX_LAT&&Math.abs(f.lon)<=180;
 const wrap=(x,near)=>x+Math.round(near-x);
 function project(lat,lon,near){
  const p=Math.max(-MAX_LAT,Math.min(MAX_LAT,lat))*rad;
  let x=(lon+180)/360;
  if(near!==undefined)x=wrap(x,near);
  return {x,y:(1-Math.asinh(Math.tan(p))/Math.PI)/2};
 }
 function destination(f,metres,bearing){
  const p=f.lat*rad,l=f.lon*rad,d=metres/R,b=bearing*rad;
  const q=Math.asin(Math.max(-1,Math.min(1,Math.sin(p)*Math.cos(d)+Math.cos(p)*Math.sin(d)*Math.cos(b))));
  return {lat:q/rad,lon:(l+Math.atan2(Math.sin(b)*Math.sin(d)*Math.cos(p),Math.cos(d)-Math.sin(p)*Math.sin(q)))/rad};
 }
 function geometry(run,delta=0){
  const points=[['Cellular',run.lbs],['GNSS',run.gnss],['Reference',run.reference]].filter(([,f])=>valid(f));
  if(!points.length)return null;
  const near=project(points[0][1].lat,points[0][1].lon).x;
  const marks=points.map(([name,f])=>({...project(f.lat,f.lon,near),name,colour:colours[name]}));
  const lbs=run.lbs;
  const radius=valid(lbs)&&Number.isFinite(lbs.accuracy_m)&&lbs.accuracy_m>0?lbs.accuracy_m:0;
  const ring=radius?Array.from({length:96},(_,i)=>{
   const p=destination(lbs,radius,i*360/96);return project(p.lat,p.lon,near);
  }):[];
  const all=marks.concat(ring), minX=Math.min(...all.map(p=>p.x)),maxX=Math.max(...all.map(p=>p.x));
  const minY=Math.min(...all.map(p=>p.y)),maxY=Math.max(...all.map(p=>p.y));
  const fit=Math.floor(Math.log2(Math.min((W-65)/Math.max(maxX-minX,1e-9),(H-65)/Math.max(maxY-minY,1e-9))/TILE));
  const baseZoom=Math.max(0,Math.min(19,fit)),zoom=Math.max(0,Math.min(19,baseZoom+delta));
  const size=TILE*2**zoom,centre={x:(minX+maxX)/2,y:(minY+maxY)/2};
  const left=centre.x*size-W/2,top=centre.y*size-H/2;
  const px=p=>({x:p.x*size-left,y:p.y*size-top});
  const tiles=[],n=2**zoom;
  for(let y=Math.floor(top/TILE);y<=Math.floor((top+H-1)/TILE);y++){
   if(y<0||y>=n)continue;
   for(let x=Math.floor(left/TILE);x<=Math.floor((left+W-1)/TILE);x++){
    tiles.push({z:zoom,x:((x%n)+n)%n,y,px:x*TILE-left,py:y*TILE-top});
   }
  }
  const centreLat=Math.atan(Math.sinh(Math.PI*(1-2*centre.y)));
  const metresPerPixel=2*Math.PI*R*Math.cos(centreLat)/size;
  const target=90*metresPerPixel,pow=10**Math.floor(Math.log10(target));
  const scaleM=[1,2,5,10].map(i=>i*pow).filter(v=>v<=target).pop()||pow;
  return {zoom,baseZoom,marks:marks.map(p=>({...p,...px(p)})),ring:ring.map(px),radius,tiles,scaleM,scalePx:scaleM/metresPerPixel};
 }
 const n=x=>Number(x.toFixed(2));
 function markup(run,street=false,delta=0){
  const g=geometry(run,delta),id=Number(run.run_id);
  if(!g)return '<p class="field-map-empty">No mappable location fix yet.</p>';
  // Coordinates are projected locally. Tile images only are requested when the user opts in.
  const tiles=street?g.tiles.map(t=>`<image href="https://tile.openstreetmap.org/${t.z}/${t.x}/${t.y}.png" x="${n(t.px)}" y="${n(t.py)}" width="256" height="256"/>`).join(''):'';
  const grid=Array.from({length:9},(_,i)=>`<path d="M${i*60} 0V340 M0 ${i*60}H480" stroke="#d8dfd7" stroke-width="1"/>`).join('');
  const polygon=g.ring.length?`<polygon points="${g.ring.map(p=>`${n(p.x)},${n(p.y)}`).join(' ')}" fill="#f2ae33" fill-opacity=".26" stroke="#a96308" stroke-width="2.2"/>`:'';
  const pins=g.marks.map(p=>`<circle cx="${n(p.x)}" cy="${n(p.y)}" r="7" fill="${p.colour}" stroke="white" stroke-width="2.5"><title>${p.name}</title></circle>`).join('');
  const scaleText=g.scaleM>=1000?`${g.scaleM/1000} km`:`${g.scaleM} m`;
  return `<div class="field-map" data-map-id="${id}">
   <div class="field-map-heading"><strong>Location map</strong><div class="row">
    <button type="button" data-action="map-toggle" data-id="${id}">${street?'Hide street map':'Load street map'}</button>
    <button type="button" aria-label="Zoom out" data-action="map-zoom-out" data-id="${id}" ${g.zoom===0?'disabled':''}>−</button>
    <button type="button" aria-label="Zoom in" data-action="map-zoom-in" data-id="${id}" ${g.zoom===19?'disabled':''}>+</button>
    <button type="button" data-action="map-fit" data-id="${id}">Fit</button>
   </div></div>
   <svg class="field-map-svg" viewBox="0 0 ${W} ${H}" role="img" aria-label="North-up location map with estimated cellular accuracy radius">
    <rect width="${W}" height="${H}" fill="#eef1ed"/>${grid}${tiles}${polygon}${pins}
    <g transform="translate(12 294)"><rect x="-4" y="-4" width="${n(g.scalePx+8)}" height="40" rx="4" fill="white" fill-opacity=".92"/><path d="M0 21V13H${n(g.scalePx)}V21" fill="none" stroke="#172620" stroke-width="2"/><text x="0" y="10" font-size="11" fill="#172620">${scaleText}</text></g>
    <g transform="translate(453 13)"><rect x="-13" y="-7" width="28" height="46" rx="5" fill="white" fill-opacity=".9"/><text text-anchor="middle" x="0" y="7" font-size="11" font-weight="bold">N</text><path d="M0 12L-6 29 0 25 6 29Z" fill="#172620"/></g>
   </svg>
   <div class="field-map-key">${g.marks.map(p=>`<span class="map-key-${p.name.toLowerCase()}">${p.name}</span>`).join('')}${g.radius?`<span class="map-key-radius">${g.radius.toLocaleString('en-GB')} m reported radius</span>`:''}</div>
   ${street?'<p class="field-map-note"><a href="https://www.openstreetmap.org/copyright" target="_blank" rel="noopener noreferrer">© OpenStreetMap contributors</a> · <a href="https://www.openstreetmap.org/fixthemap" target="_blank" rel="noopener noreferrer">Report map issue</a> · Street map is best-effort.</p>':'<p class="field-map-note">Local preview. Load street map to request map tiles from OpenStreetMap (reveals the viewed area and your IP to the provider).</p>'}
   <p class="field-map-note">Radius is a vendor estimate, not a guaranteed boundary. No marker or radius is invented for a missing fix.</p>
   </div>`;
 }
 return {geometry,markup};
})();

// Run with Node.js: simulate browser Geolocation API, no external network or real location.
const fs=require('node:fs'),vm=require('node:vm'),assert=require('node:assert/strict');
const src=fs.readFileSync('app/static/app.js','utf8');
const code=src.slice(src.indexOf('function referencePayload('),src.indexOf('function locationsView('));
const stamp=Date.now();let fail=false,called=0;
const ctx=vm.createContext({ctx:{busy:false},window:{isSecureContext:true},navigator:{geolocation:{getCurrentPosition(ok,no,opts){
 called++;assert(opts.enableHighAccuracy&&opts.maximumAge===0);
 if(fail)no({code:1});else ok({coords:{latitude:51.5,longitude:-.13,accuracy:8.2},timestamp:stamp});
}}}});
vm.runInContext(code,ctx);
(async()=>{
 const note={textContent:''},f={dataset:{id:'9'},elements:{lat:{value:''},lon:{value:''}},querySelector:()=>note},b={disabled:false};
 await ctx.phoneReference(f,b);
 assert.equal(called,1);assert.equal(f.elements.lat.value,'51.5000000');assert.equal(f.dataset.phoneAccuracy,'8.2');
 assert.equal(f.dataset.dirty,'true');assert.equal(b.disabled,false);assert(note.textContent.includes('Save reference'));
 const payload=ctx.referencePayload(f,{lat:f.elements.lat.value,lon:f.elements.lon.value,label:'test'});
 assert.equal(payload.source,'browser');assert.equal(payload.accuracy_m,8.2);assert.equal(payload.captured_at,Math.floor(stamp/1000));
 assert(!('source' in ctx.referencePayload(f,{lat:51.6,lon:-.13,label:'manual'})));
 ctx.clearPhoneReference(f);fail=true;
 await ctx.phoneReference(f,b);assert(note.textContent.includes('denied'));assert.equal(f.dataset.phoneAccuracy,undefined);
 ctx.window.isSecureContext=false;await ctx.phoneReference(f,b);assert(note.textContent.includes('HTTPS'));assert.equal(called,2);
 console.log('PASS: explicit high-accuracy phone request, reference fill, accuracy metadata, manual change, permission denial and insecure context');
})().catch(e=>{console.error(e);process.exitCode=1});

// Runs actual IndexedDB owner in the existing driver's fresh browser origin.
import assert from 'node:assert/strict';
import { build } from '../apps/editor/node_modules/esbuild/lib/main.js';
export async function recoveryStorageControls(browser) {
    const bundle = await build({
        stdin: {
            contents:
                "export * from './core/recovery_store';\nexport * from './core/recovery_records';",
            resolveDir: 'apps/editor/src',
            loader: 'ts',
        },
        bundle: true,
        format: 'iife',
        globalName: 'RecoveryTest',
        write: false,
        // The app's stylesheets are the browser's; a module test bundles none.
        loader: { '.css': 'empty' },
    });
    const result = await browser.evaluate(`(async()=>{${bundle.outputFiles[0].text}
 const {openRecoveryStore,sourceDigest,checkedRecovery}=RecoveryTest;
 const check=(ok,text)=>{if(!ok)throw Error(text);}, store=await openRecoveryStore();
 const bytes=new TextEncoder().encode('\ufeffExact\\r\\næ😀'), id=crypto.randomUUID();
 const original={id,token:'first',version:1,generation:1,owner:'test-owner',name:'Exact.litryn',bytes,sha256:await sourceDigest(bytes)};
 let refusals=0;
 const refuse=async action=>{try{await action();}catch{refusals++;return;}throw Error('Expected storage refusal');};
 await store.write(original,null);
 const newer={...original,token:'new',generation:2};
 const first=store.write(newer,'first'), second=store.write({...original,token:'old',generation:2},'first');
 await first;await refuse(()=>second);
 check((await checkedRecovery((await store.list()).find(r=>r.id===id))).token==='new','newer wins atomically');
 await refuse(()=>store.discard(id,'first'));
 // An interrupted write and a quota error preserve the previous committed copy.
 const put=IDBObjectStore.prototype.put;
 try{
  IDBObjectStore.prototype.put=function(...args){const request=put.apply(this,args);this.transaction.abort();return request;};
  await refuse(()=>store.write({...newer,generation:3,token:'interrupted'},'new'));
 }finally{IDBObjectStore.prototype.put=put;}
 try{
  IDBObjectStore.prototype.put=function(){throw new DOMException('Test quota denial','QuotaExceededError');};
  await refuse(()=>store.write({...newer,generation:3,token:'quota'},'new'));
 }finally{IDBObjectStore.prototype.put=put;}
 check((await checkedRecovery((await store.list()).find(r=>r.id===id))).token==='new','failed writes retain exact checkpoint');
 const deletion=store.discard(id,'new'), stale=store.write({...newer,generation:3,token:'stale'},'new');
 await deletion;await refuse(()=>stale);check(!(await store.list()).some(r=>r.id===id),'discard cannot be undone by stale writer');
 await refuse(()=>openRecoveryStore({open(){throw new DOMException('Denied','SecurityError');}}));
 const ids=[];
 for(let i=0;i<8;i++){const record={...original,id:crypto.randomUUID(),token:'bound'};ids.push(record.id);await store.write(record,null);}
 await refuse(()=>store.write({...original,id:crypto.randomUUID()},null));
 check((await store.list()).length===8,'no eviction on full');
 for(const key of ids)await store.discard(key,'bound');
 // Direct local corruption is reported, never repaired/deleted by read validation.
 for(const bad of [{...original,version:99},{...original,bytes:new Uint8Array([255])}]){
  await store.write(bad,null);const entry=(await store.list()).find(r=>r.id===id);
  await refuse(()=>checkedRecovery(entry));check((await store.list()).some(r=>r.id===id),'corruption preserved');await store.discard(id,'first');
 }
 return {refusals,remaining:(await store.list()).length};
 })()`);
    assert.equal(result.refusals, 9);
    assert.equal(result.remaining, 0);
    console.log(
        'PASS real IndexedDB atomic generations, reversed writes, discard race, abort/quota/denial, bound and corrupt/unknown records',
    );
}

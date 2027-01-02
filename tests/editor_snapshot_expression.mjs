// Read-only test oracle: obtain the complete current artifact, and what its publication answers for
// the parts an edit's snapshot leaves out, rather than requiring production to keep either.
import { flatPacket } from './native_packet_oracle.mjs';

// Also installs `litrynFlatPacket`: the independent flat form of the page's packet. A page with
// pages still pending is read once they are complete, as their completion replaces the
// publication (fetching one replaced meanwhile would log a 404 the journeys count as an error).
// The host may already serve a publication the page has yet to install, or no longer serve the
// one it read: the read waits, up to 5 s, until the page shows the publication it is served, and
// fails if it never does.
export function snapshotExpression(owner) {
    if (!['w', 'preview'].includes(owner)) throw Error('Unknown fixture owner');
    return `(async()=>{const owner=${owner};owner.litrynFlatPacket=(native)=>(${flatPacket.toString()})(owner.litrynDecodePacket(native));let identity,url,response;for(let tries=0;;tries++){if(owner.litrynPreview.pendingPages?.()&&tries<100){await new Promise((r)=>setTimeout(r,50));continue;}identity=owner.litrynPreview.identity;url=new URL('../'+identity.generation+'/index.html',owner.location.href).href;response=await fetch(url);if(response.ok&&response.headers.get('X-Litryn-Revision')===identity.revision&&response.headers.get('X-Litryn-Publication')===identity.publication)break;if(tries>=100)throw Error('Test artifact association');await new Promise((r)=>setTimeout(r,50));}const html=await response.text(),open='<script type="application/json" id="snapshot">',begin=html.indexOf(open),end=html.indexOf('</script>',begin);if(begin<0||end<0||!owner.litrynPreview.isActive()||owner.litrynPreview.identity.publication!==identity.publication)throw Error('Test artifact retired');const raw=JSON.parse(html.slice(begin+open.length,end));if(raw.source!==undefined)return raw;const reply=await fetch(new URL('inspection.json',url));if(reply.status!==200)throw Error('Test artifact retired');const told=await reply.json();return{...raw,source:told.source,stories:raw.stories.map((s,i)=>({...s,...told.stories[i]}))};})()`;
}

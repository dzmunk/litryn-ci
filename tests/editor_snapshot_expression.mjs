// Read-only test oracle: obtain the complete current artifact rather than
// requiring production to retain a duplicate encoded packet in the snapshot DOM.
import { flatPacket } from './native_packet_oracle.mjs';

// Also installs `litrynFlatPacket`: the independent flat form of the page's packet. A page with
// pages still pending is read once they are complete, as their completion replaces the
// publication (fetching one replaced meanwhile would log a 404 the journeys count as an error).
// The host may already serve a publication the page has yet to install, or no longer serve the
// one it read: the read waits, up to 5 s, until the page shows the publication it is served, and
// fails if it never does.
export function snapshotExpression(owner) {
    if (!['w', 'preview'].includes(owner)) throw Error('Unknown fixture owner');
    return `(async()=>{const owner=${owner};owner.litrynFlatPacket=(native)=>{const raw=owner.litrynDecodePacket(native);return raw[3]===18?(${flatPacket.toString()})(raw):raw;};let identity,url,response;for(let tries=0;;tries++){if(owner.litrynPreview.pendingPages?.()&&tries<100){await new Promise((r)=>setTimeout(r,50));continue;}identity=owner.litrynPreview.identity;url=owner.location.href;response=await fetch(url);if(response.ok&&response.headers.get('X-Litryn-Revision')===identity.revision&&response.headers.get('X-Litryn-Publication')===identity.publication)break;if(tries>=100)throw Error('Test artifact association');await new Promise((r)=>setTimeout(r,50));}const html=await response.text(),open='<script type="application/json" id="snapshot">',begin=html.indexOf(open),end=html.indexOf('</script>',begin);if(begin<0||end<0||owner.location.href!==url||!owner.litrynPreview.isActive()||owner.litrynPreview.identity.publication!==identity.publication)throw Error('Test artifact retired');return owner.litrynExpandSnapshot(JSON.parse(html.slice(begin+open.length,end)));})()`;
}

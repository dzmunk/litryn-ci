// Read-only test oracle: obtain the complete current artifact rather than
// requiring production to retain a duplicate encoded packet in the snapshot DOM.
import { flatPacket } from './native_packet_oracle.mjs';

// Also installs `litrynFlatPacket`: the independent flat form of the page's packet.
export function snapshotExpression(owner) {
    if (!['w', 'preview'].includes(owner)) throw Error('Unknown fixture owner');
    return `(async()=>{const owner=${owner};owner.litrynFlatPacket=(native)=>{const raw=owner.litrynDecodePacket(native);return raw[3]===17?(${flatPacket.toString()})(raw):raw;};const identity=owner.litrynPreview.identity,url=owner.location.href,response=await fetch(url);if(!response.ok||response.headers.get('X-Litryn-Revision')!==identity.revision||response.headers.get('X-Litryn-Publication')!==identity.publication)throw Error('Test artifact association');const html=await response.text(),open='<script type="application/json" id="snapshot">',begin=html.indexOf(open),end=html.indexOf('</script>',begin);if(begin<0||end<0||owner.location.href!==url||!owner.litrynPreview.isActive()||owner.litrynPreview.identity.publication!==identity.publication)throw Error('Test artifact retired');return owner.litrynExpandSnapshot(JSON.parse(html.slice(begin+open.length,end)));})()`;
}

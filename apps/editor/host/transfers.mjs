// A publication's sections as the page receives them (PUBLISHING "Update transport"): whole, or
// as a delta against a publication of the same document this host delivered and the page names.
// Both hosts serve `update.bin` through one of these, and a command's exchange that carries its
// render (host/exchange.mjs) carries that render's update for the base the command named.
import { Buffer } from 'buffer';
import { sectionsDelta } from './sections.mjs';

// Publications delivered, which a later update can be a delta against.
const REMEMBERED = 4;

export function createTransfers({ segments = true } = {}) {
    const served = [];
    function build(artifact, named) {
        const started = performance.now(),
            bytes = artifact.sections,
            base =
                typeof named === 'string' && /^[1-9][0-9]{0,19}$/.test(named)
                    ? served.find(
                          (s) => s.document === artifact.document && s.publication === named,
                      )
                    : undefined;
        let delta = null;
        if (base) {
            const made = sectionsDelta(base.sections, base.publication, bytes, {
                packet: segments,
                baseSections: base.resolved,
                currentSections: artifact.sectionsResolved,
            });
            if (made.bytes.length < bytes.length) delta = made;
        }
        return { delta, ms: performance.now() - started };
    }
    return {
        // The update for `named`: its headers, and its bytes as the sections' parts (whole) or
        // one buffer (a delta). The publication is remembered as delivered.
        serve(artifact, named) {
            const made = build(artifact, named);
            if (
                !served.some(
                    (s) =>
                        s.document === artifact.document && s.publication === artifact.publication,
                )
            ) {
                served.push({
                    document: artifact.document,
                    publication: artifact.publication,
                    sections: artifact.sections,
                    resolved: artifact.sectionsResolved,
                });
                if (served.length > REMEMBERED) served.shift();
            }
            const length = made.delta ? made.delta.bytes.length : artifact.sections.length;
            return {
                headers: {
                    'X-Litryn-Document': artifact.document,
                    'X-Litryn-Revision': artifact.revision,
                    'X-Litryn-Publication': artifact.publication,
                    'X-Litryn-Generation': artifact.generation,
                    'X-Litryn-Artifact-Length': String(artifact.sections.length),
                    'X-Litryn-Artifact-Sha256': artifact.sectionRoot,
                    'X-Litryn-Transfer-Length': String(length),
                    'X-Litryn-Reused-Bytes': String(made.delta?.copied ?? 0),
                    'Server-Timing': `delta;dur=${made.ms.toFixed(2)}`,
                    'Content-Type': made.delta
                        ? 'application/vnd.litryn.sections-delta-v1'
                        : 'application/vnd.litryn.sections-v1',
                },
                parts: made.delta
                    ? [made.delta.bytes]
                    : artifact.sections.parts.map((part) => part.bytes),
                length,
            };
        },
    };
}

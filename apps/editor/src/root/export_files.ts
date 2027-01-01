// What each Export dialog download is: the signature its bytes begin with, the file it is saved
// as, and what the dialog says of it (OUTPUT "Preflight and proof", "HTML and EPUB").
import { say } from '../messages/say';
import type { ProofRequest } from '../protocol';
import type { Proofed } from '../replies';

export type Output = Exclude<ProofRequest, { kind: 'preflight' }>;

/** A document's name without its extension: its output's file name, and the title of reflowable
 * output where the document has none of its own. */
export const titleOf = (name: string) => name.replace(/\.litryn(-project)?$/, '') || 'Untitled';

/** Whether `bytes` begin as `request`'s output does. */
export function outputSigned(request: Output, bytes: Uint8Array) {
    const reflowable = request.kind === 'epub' || request.kind === 'html';
    const prefix = new TextDecoder().decode(bytes.subarray(0, reflowable ? 4 : 8));
    const signature = reflowable
        ? 'PK\x03\x04'
        : request.kind === 'pdf'
          ? '%PDF-1.7'
          : request.kind === 'pdfx'
            ? '%PDF-1.6'
            : '<svg xml';
    return prefix === signature;
}

/** The file `request`'s output of the document `name` is saved as. */
export function outputFile(request: Output, name: string) {
    const stem = titleOf(name);
    switch (request.kind) {
        case 'svg':
            return `${stem}-${request.page + 1}.svg`;
        case 'pdfx':
            return `${stem}-x4.pdf`;
        case 'epub':
            return `${stem}.epub`;
        case 'html':
            return `${stem}-html.zip`;
        default:
            return `${stem}.pdf`;
    }
}

/** What the dialog says of reflowable output written as `file`: a picture it cannot carry is
 * written as its alternative text, never silently. */
export function reflowableResult(result: Pick<Proofed, 'picturesAsText'>, file: string) {
    const count = result.picturesAsText ?? 0;
    return count === 0
        ? say('publishing.exported', { file })
        : count === 1
          ? say('publishing.exported-as-text-one', { file })
          : say('publishing.exported-as-text', { file, count });
}

// A picture's copies: the files a browser decodes that the engine does not, the source changes
// that point the document's \image at a copy, and the offers that make one, whose dialog loads when
// one is first offered (image_repair.ts): placing a file the engine reads never loads it.
import { base64Encode } from './edits/base64';
import { Refusal, refusal, shown } from './messages/say';
import type { InsertImage } from './state/events';
import type { PublishingState } from './protocol';
import type { CopyOffer } from './image_repair';
import { loadPart } from './state/code_parts';

const repair = () => loadPart(() => import('./image_repair'));

/** Repair image… or Convert to PNG: the saved copy, or null when cancelled. */
export const offerCopy = async (offer: CopyOffer) => (await repair()).offerCopy(offer);

// A file the engine does not read but a browser decodes, by its signature: WebP, GIF (its first
// frame is what a canvas draws), BMP or AVIF, offered as a PNG copy on place. Null for any other.
export function convertibleType(bytes: Uint8Array): string | null {
    const text = (from: number, to: number) => String.fromCharCode(...bytes.subarray(from, to));
    if (text(0, 4) === 'RIFF' && text(8, 12) === 'WEBP') return 'image/webp';
    if (text(0, 6) === 'GIF87a' || text(0, 6) === 'GIF89a') return 'image/gif';
    if (text(0, 2) === 'BM' && bytes.length > 26) return 'image/bmp';
    if (text(4, 8) === 'ftyp' && /^avi[fs]$/.test(text(8, 12))) return 'image/avif';
    return null;
}

// The source changes that make every \image naming `from` name the copy instead: its path, its
// sha256 where one is written, and, where neither width nor height is written, `width:` keeping
// the placed width (`keepWidth`, in points) when the copy's own natural width differs.
export function repointChanges(
    source: string,
    from: string,
    copy: { path: string; digest: string },
    keepWidth: number | null,
) {
    const changes: { from: number; to: number; insert: string }[] = [];
    const opening = /\\image\(\s*"((?:[^"\\]|\\.)*)"/g;
    for (let match; (match = opening.exec(source)); ) {
        if (match[1] !== from) continue;
        const pathStart = match.index + match[0].lastIndexOf('"' + match[1]) + 1;
        changes.push({ from: pathStart, to: pathStart + match[1].length, insert: copy.path });
        // The call's options: to its closing parenthesis, strings and groups skipped.
        let depth = 1,
            at = match.index + match[0].length;
        for (; at < source.length && depth; ++at) {
            const c = source[at];
            if (c === '"') {
                for (++at; at < source.length && source[at] !== '"'; ++at) {
                    if (source[at] === '\\') ++at;
                }
            } else if (c === '(') ++depth;
            else if (c === ')') --depth;
        }
        const close = at - 1;
        const options = source.slice(match.index + match[0].length, close);
        const pin = /sha256\s*:\s*"([0-9a-fA-F]*)"/.exec(options);
        if (pin) {
            const start =
                match.index + match[0].length + pin.index + pin[0].lastIndexOf('"' + pin[1]) + 1;
            changes.push({ from: start, to: start + pin[1].length, insert: copy.digest });
        }
        if (keepWidth !== null && !/(?:^|[,\s(])(?:width|height)\s*:/.test(options)) {
            const points = Math.round(keepWidth * 10000) / 10000;
            changes.push({ from: close, to: close, insert: `, width: ${points}pt` });
        }
    }
    return changes;
}

// Convert on place: the PNG copy the image tool places instead of `file`, or null when declined.
async function convertOnPlace(
    file: File,
    original?: Uint8Array<ArrayBuffer>,
): Promise<File | null> {
    const bytes = original ?? new Uint8Array(await file.arrayBuffer());
    const type = convertibleType(bytes);
    if (!type) return file;
    const kind = type.slice(6).toUpperCase();
    const made = await offerCopy({
        title: 'Convert to PNG',
        explanation: `${file.name} is ${kind === 'GIF' ? 'a GIF (its first frame is shown)' : `a ${kind} file`}, which documents do not place. Save copy makes a lossless PNG of what your browser shows; the image tool then places it, stored under images/ by its digest, in one Undo step. The copy does not follow later edits of ${file.name}.`,
        bytes,
        type,
        output: 'image/png',
        offerTrim: false,
    });
    return made
        ? new File([made.bytes as BlobPart], file.name.replace(/\.[^.]*$/, '') + '.png', {
              type: 'image/png',
          })
        : null;
}

/** A placed or replaced image is named by the bytes sent with the edit. */
async function imageDigest(bytes: Uint8Array<ArrayBuffer>) {
    return [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
        .map((n) => n.toString(16).padStart(2, '0'))
        .join('');
}

async function imageBytes(file: File | null) {
    if (!file?.size) throw refusal('publishing.choose-image-file');
    const bytes = new Uint8Array(await file.arrayBuffer());
    if (bytes.length !== file.size) throw refusal('publishing.file-changed');
    return bytes;
}

async function encoded(bytes: Uint8Array<ArrayBuffer>) {
    return { digest: await imageDigest(bytes), png: base64Encode(bytes) };
}

/** A file already accepted by the image tool. */
export async function imageData(file: File | null) {
    return encoded(await imageBytes(file));
}

/** A file for an immediate insertion or replacement, offered as a PNG copy when necessary. */
async function acquired(file: File) {
    const bytes = await imageBytes(file);
    const chosen = await convertOnPlace(file, bytes);
    if (!chosen) return null;
    return encoded(chosen === file ? bytes : await imageBytes(chosen));
}

/** The file chooser shared by Insert and the drawing tool. A tool placement still needs its
 * point on the page. A text insertion already knows its place. */
export function imagePicker(
    input: HTMLInputElement,
    place: (file: File) => void,
    notice: (reason: string) => void,
) {
    let inserting: InsertImage | undefined;
    input.addEventListener('cancel', () => {
        inserting = undefined;
    });
    input.addEventListener('change', async () => {
        const insert = inserting;
        inserting = undefined;
        const chosen = input.files?.[0];
        input.value = '';
        if (!chosen) return;
        try {
            if (insert) {
                const file = await acquired(chosen);
                if (file) await insert(file);
            } else {
                const file = await convertOnPlace(chosen);
                if (file) place(file);
            }
        } catch (error) {
            notice(shown(error));
        }
    });
    return (insert?: InsertImage) => {
        inserting = insert;
        input.click();
    };
}

/** Read the file once. After a load or conversion, only the caller's still-current
 * graph may be used to compute and immediately submit the placement change. */
export async function replacementPlan(file: File, key: string) {
    const data = await acquired(file);
    if (!data) return null;
    const { leafChange } = await loadPart(() => import('./edits/leaf_fields'));
    return (graph: PublishingState) => {
        const change = leafChange(graph, { key, field: 'file', value: data.digest, png: data.png });
        if (!change) throw refusal('publishing.choose-image');
        if (typeof change === 'string') throw new Refusal(change);
        return change;
    };
}

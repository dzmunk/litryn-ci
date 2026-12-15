// Repair image… and Convert to PNG: a copy of an image file the browser can still decode, made
// on a canvas and saved as a new project file under images/ by its digest. The engine never
// repairs or converts (a JPEG whose data ends early stays refused); this is the editor's offer.
// The original file stays in the project; the document's \image names the copy (one Undo step).
import { refusal, shown } from './messages/say';

type PictureCopy = {
    bytes: Uint8Array;
    path: string; // images/<first 16 hex digits of its sha256>.jpg or .png
    digest: string;
    width: number;
    height: number;
    ppi: number; // The copy's own resolution as the engine reads it: its JFIF density, else 72.
};

const sha256 = async (bytes: Uint8Array) =>
    [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes as BufferSource))]
        .map((n) => n.toString(16).padStart(2, '0'))
        .join('');

// Decoded by an <img> element, which shows what a cut-short JPEG holds (createImageBitmap
// refuses one in Chrome). Resolves to null when the browser cannot show the file either.
function decodePicture(bytes: Uint8Array, type: string): Promise<HTMLImageElement | null> {
    const url = URL.createObjectURL(new Blob([bytes as BlobPart], { type }));
    const image = new Image();
    return new Promise<HTMLImageElement | null>((resolve) => {
        image.onload = () => resolve(image.naturalWidth && image.naturalHeight ? image : null);
        image.onerror = () => resolve(image.naturalWidth && image.naturalHeight ? image : null);
        image.src = url;
    }).finally(() => URL.revokeObjectURL(url));
}

// The picture as the browser shows it (EXIF's orientation applied) on white: what a cut-short
// file lacks is filled white in both browsers (Chrome leaves it transparent, Firefox paints it).
function paintPicture(image: HTMLImageElement) {
    const canvas = document.createElement('canvas');
    canvas.width = image.naturalWidth;
    canvas.height = image.naturalHeight;
    const context = canvas.getContext('2d', { willReadFrequently: true });
    if (!context || canvas.width !== image.naturalWidth) throw refusal('files.picture-too-large');
    context.fillStyle = '#ffffff';
    context.fillRect(0, 0, canvas.width, canvas.height);
    context.drawImage(image, 0, 0);
    return canvas;
}

// Rows at the bottom that are exactly white, where a cut-short file's missing data is. A picture
// whose own last rows are pure white offers them too; the trim is the person's choice.
function missingRows(canvas: HTMLCanvasElement) {
    const context = canvas.getContext('2d', { willReadFrequently: true })!;
    let rows = 0;
    for (let y = canvas.height - 1; y > 0; --y) {
        const row = context.getImageData(0, y, canvas.width, 1).data;
        for (let i = 0; i < row.length; i += 4)
            if (row[i] !== 255 || row[i + 1] !== 255 || row[i + 2] !== 255) return rows;
        ++rows;
    }
    return rows;
}

// A JPEG's JFIF density in pixels per inch when it states a unit, else 72 (no EXIF or XMP in a
// canvas's file): the engine's natural-size rule for what a canvas writes.
function copyPpi(bytes: Uint8Array) {
    const jfif =
        bytes[0] === 0xff &&
        bytes[1] === 0xd8 &&
        bytes[2] === 0xff &&
        bytes[3] === 0xe0 &&
        String.fromCharCode(...bytes.subarray(6, 11)) === 'JFIF\0';
    const unit = jfif ? bytes[13] : 0;
    const density = jfif ? (bytes[14] << 8) | bytes[15] : 0;
    return unit === 1 && density ? density : unit === 2 && density ? density * 2.54 : 72;
}

async function savePicture(
    canvas: HTMLCanvasElement,
    trim: number,
    type: 'image/jpeg' | 'image/png',
): Promise<PictureCopy> {
    let source = canvas;
    if (trim > 0 && trim < canvas.height) {
        source = document.createElement('canvas');
        source.width = canvas.width;
        source.height = canvas.height - trim;
        source.getContext('2d')!.drawImage(canvas, 0, 0);
    }
    const blob = await new Promise<Blob | null>((resolve) =>
        source.toBlob(resolve, type, type === 'image/jpeg' ? 0.95 : undefined),
    );
    if (!blob) throw refusal('files.copy-unmade');
    const bytes = new Uint8Array(await blob.arrayBuffer());
    const digest = await sha256(bytes);
    return {
        bytes,
        digest,
        path: `images/${digest.slice(0, 16)}.${type === 'image/jpeg' ? 'jpg' : 'png'}`,
        width: source.width,
        height: source.height,
        ppi: type === 'image/jpeg' ? copyPpi(bytes) : 72,
    };
}

export type CopyOffer = {
    title: string;
    explanation: string;
    bytes: Uint8Array;
    type: string; // The original's media type, for the browser's decoder.
    output: 'image/jpeg' | 'image/png';
    offerTrim: boolean;
};

// The dialog: the browser's picture of the file, a trim of a cut-short file's missing rows, and
// Save copy. Resolves to the saved copy, or null when cancelled.
export async function offerCopy(offer: CopyOffer): Promise<PictureCopy | null> {
    const image = await decodePicture(offer.bytes, offer.type);
    if (!image) throw refusal('files.undecodable');
    const canvas = paintPicture(image);
    const missing = offer.offerTrim ? missingRows(canvas) : 0;
    const dialog = document.createElement('dialog');
    dialog.id = 'image-copy-dialog';
    dialog.dataset.test = 'image-copy.dialog';
    dialog.setAttribute('aria-labelledby', 'image-copy-title');
    const title = document.createElement('h2');
    title.id = 'image-copy-title';
    title.textContent = offer.title;
    const said = document.createElement('p');
    said.textContent = offer.explanation;
    const preview = document.createElement('canvas');
    preview.width = canvas.width;
    preview.height = canvas.height;
    preview.style.maxWidth = '100%';
    preview.style.maxHeight = '50vh';
    preview.style.border = '1px solid #888';
    preview.getContext('2d')!.drawImage(canvas, 0, 0);
    const size = document.createElement('p');
    size.id = 'image-copy-size';
    size.dataset.test = 'image-copy.size';
    const trim = document.createElement('input');
    trim.type = 'checkbox';
    trim.id = 'image-copy-trim';
    trim.dataset.test = 'image-copy.trim';
    trim.checked = missing > 0;
    const trimLabel = document.createElement('label');
    trimLabel.append(trim, ` Trim the missing part: ${missing} white row(s) at the bottom`);
    trimLabel.hidden = missing === 0;
    const show = () => {
        const rows = trim.checked ? missing : 0;
        size.textContent = `The copy: ${canvas.width} × ${canvas.height - rows} pixels.`;
        const context = preview.getContext('2d')!;
        context.drawImage(canvas, 0, 0);
        if (rows) {
            context.fillStyle = 'rgba(200, 0, 0, 0.35)';
            context.fillRect(0, canvas.height - rows, canvas.width, rows);
        }
    };
    trim.addEventListener('change', show);
    show();
    const save = document.createElement('button');
    save.type = 'button';
    save.id = 'image-copy-save';
    save.dataset.test = 'image-copy.save';
    save.textContent = 'Save copy';
    const cancel = document.createElement('button');
    cancel.type = 'button';
    cancel.textContent = 'Cancel';
    const error = document.createElement('p');
    error.setAttribute('role', 'alert');
    dialog.append(title, said, preview, size, trimLabel, save, cancel, error);
    document.body.append(dialog);
    dialog.showModal();
    try {
        return await new Promise<PictureCopy | null>((resolve) => {
            cancel.addEventListener('click', () => resolve(null));
            dialog.addEventListener('cancel', () => resolve(null));
            save.addEventListener('click', () => {
                save.disabled = true;
                savePicture(canvas, trim.checked ? missing : 0, offer.output)
                    .then(resolve)
                    .catch((reason) => {
                        error.textContent = shown(reason);
                        save.disabled = false;
                    });
            });
        });
    } finally {
        dialog.close();
        dialog.remove();
    }
}

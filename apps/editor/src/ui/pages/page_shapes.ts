// A page's shapes and pictures on its thumbnail in Pages (page_thumbnails.ts): the browser draws
// the page's own markup at the thumbnail's size, in which each picture stands drawn small, once
// however many pages show it. So a thumbnail shows what the page is known by, and costs neither
// the page's composition nor its pictures' full size.
import type { PageShapes } from '../../native_bridge';

type Pair = readonly [number, number];

/** A picture's longer side in thumbnails, px: a thumbnail is at most 64 px wide. */
const SMALL = 128;

/** A page of white paper with nothing on it but its glyphs, whose places hold none here. */
const BARE = /^(?:<rect class="paper"[^>]* fill="white"[^>]*\/>)?(?:<g data-glyphs=""\/>)*$/;

/** `markup`, SVG of `size`, drawn on a canvas of `pixels`. */
async function drawn(markup: string, [width, height]: Pair, pixels: Pair) {
    const canvas = document.createElement('canvas');
    [canvas.width, canvas.height] = pixels;
    const open = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${width} ${height}" preserveAspectRatio="none" width="${pixels[0]}" height="${pixels[1]}">`;
    const url = URL.createObjectURL(new Blob([open, markup, '</svg>'], { type: 'image/svg+xml' }));
    try {
        const image = new Image();
        image.src = url;
        await image.decode();
        canvas.getContext('2d')!.drawImage(image, 0, 0, ...pixels);
    } finally {
        URL.revokeObjectURL(url);
    }
    return canvas;
}

/** Each picture's definition drawn small, for as long as the preview keeps the picture. */
const smaller = new WeakMap<Element, Promise<string>>();

/** `definition` (an svg's defs' one symbol, holding the picture) with its picture drawn small. */
async function reduced(definition: Element) {
    const symbol = definition.firstElementChild!.firstElementChild!;
    const picture = symbol.firstElementChild!;
    const side = (name: string) => Number(picture.getAttribute(name));
    const size = [side('width'), side('height')] as const;
    const by = Math.min(1, SMALL / Math.max(...size));
    const canvas = await drawn(new XMLSerializer().serializeToString(picture), size, [
        Math.ceil(size[0] * by),
        Math.ceil(size[1] * by),
    ]);
    return `<symbol id="${symbol.id}" viewBox="0 0 ${size.join(' ')}" preserveAspectRatio="none"><image width="${size[0]}" height="${size[1]}" preserveAspectRatio="none" href="${canvas.toDataURL()}"/></symbol>`;
}

/** The page's shapes and pictures on a canvas of `pixels`, its page `size` inches; null for a page
 * with none. */
export async function drawShapes({ markup, pictures }: PageShapes, size: Pair, pixels: Pair) {
    if (BARE.test(markup)) return null;
    const placed = [...new Set(markup.match(/litryn-image-[0-9a-f]{64}/g))];
    const definitions = placed.flatMap((id) => {
        const definition = pictures.get(id);
        if (!definition) return [];
        const kept = smaller.get(definition) ?? reduced(definition);
        smaller.set(definition, kept);
        return [kept];
    });
    return drawn(
        `<defs>${(await Promise.all(definitions)).join('')}</defs>${markup}`,
        size,
        pixels,
    );
}

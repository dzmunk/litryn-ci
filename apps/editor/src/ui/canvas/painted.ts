// What native painted on a page, read from the page's own paint tuples in local coordinates
// (Q31.32 inches), so the canvas never recomputes a placement. Each reader takes the painted
// source a row's layer names (edits/geometry.ts `paintedSource`).

/** An image's frame, what of it shows, and the whole placed image. */
type PaintedImage = { frame: bigint[]; visible: bigint[]; image: bigint[] };
export function paintedImage(
    page: Element | undefined,
    source: number | null,
): PaintedImage | null {
    if (!page || source === null) return null;
    const tuple = page.querySelector(`svg[data-image^="1 ${source} "]`)?.getAttribute('data-image');
    if (!tuple) return null;
    const v = tuple.split(' ').slice(3).map(BigInt);
    return { frame: v.slice(0, 4), visible: v.slice(4, 8), image: v.slice(8, 12) };
}
export function paintedExtent(page: Element | undefined, source: number | null) {
    if (!page || source === null) return null;
    const tuple = page
        .querySelector(`path[data-graphic^="1 ${source} "]`)
        ?.getAttribute('data-graphic');
    return tuple ? tuple.split(' ').slice(3, 7).map(BigInt) : null;
}
// A path's box on its page, in Q31.32 inches: the extremes of every end and control point of its
// painted outlines, the rule native bounds follow. Null when it paints nothing.
export function paintedOutline(page: Element | undefined, source: number | null) {
    if (!page || source === null) return null;
    const d = page.querySelector(`path[data-graphic^="1 ${source} "]`)?.getAttribute('d');
    const values = (d ?? '')
        .split(' ')
        .filter((word) => word && !'MLQCZ'.includes(word))
        .map((word) => BigInt(Math.round(Number(word) * 4294967296)));
    if (values.length < 2) return null;
    const axis = (k: number) => values.filter((_, i) => i % 2 === k);
    const least = (v: bigint[]) => v.reduce((a, b) => (b < a ? b : a));
    const most = (v: bigint[]) => v.reduce((a, b) => (b > a ? b : a));
    return [least(axis(0)), least(axis(1)), most(axis(0)), most(axis(1))];
}

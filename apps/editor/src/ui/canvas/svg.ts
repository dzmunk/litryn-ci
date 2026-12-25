// The canvas draws in each page's own SVG, in its inch user space.
import type { Box } from './free_drag';
import type { ExactInches, PublishingState } from '../../protocol';
import { setAttributes, setStyle } from './kept';

export type SvgFactory = <T extends keyof SVGElementTagNameMap>(name: T) => SVGElementTagNameMap[T];

/** Makes SVG elements of `root`, the page frame's document. */
export const svgFactory =
    (root: Document): SvgFactory =>
    <T extends keyof SVGElementTagNameMap>(name: T) =>
        root.createElementNS('http://www.w3.org/2000/svg', name);

export { setAttributes, setStyle, setText } from './kept';

/** A pointer's position on a page, in the page's inches; with `matrix`, on the page as it stood
 * when that was its screen transform. */
export function pagePoint(
    svg: SVGSVGElement,
    at: { clientX: number; clientY: number },
    matrix = svg.getScreenCTM(),
) {
    if (!matrix) throw Error('Native page transform unavailable.');
    const p = svg.createSVGPoint();
    p.x = at.clientX;
    p.y = at.clientY;
    return p.matrixTransform(matrix.inverse());
}

/** An exact length as a number of inches, for drawing only. */
export const inchesOf = (value: ExactInches & { negative?: boolean }) =>
    ((value.negative ? -1 : 1) * Number(value.numerator)) / Number(value.denominator);

/** Page `svg`'s own size in inches, the `index`th of `graph`'s pages, without the overflow its
 * viewport also shows (text set past the page); its viewport's for a page the graph does not name
 * yet. */
export function pageSize(graph: PublishingState, index: number, svg: SVGSVGElement) {
    const page = graph.pages[index];
    if (!page) return svg.viewBox.baseVal;
    return { width: inchesOf(page.width), height: inchesOf(page.height) };
}

/** A handle's focus, shown by a heavier solid stroke of its box, its dashed one otherwise, from
 * now until `signal` ends: a CSS outline (the browser's own focus ring too) is drawn in the page's
 * inch user space, a pixel's width an inch wide. */
export function focusStroke(layer: SVGGElement, rect: SVGRectElement, signal: AbortSignal) {
    setStyle(layer, { 'outline-style': 'none' });
    const show = (focused: boolean) =>
        setAttributes(rect, {
            'stroke-width': focused ? '0.03125' : '0.015625',
            'stroke-dasharray': focused ? null : '.06 .03',
        });
    show(layer.ownerDocument.activeElement === layer);
    layer.addEventListener('focus', () => show(true), { signal });
    layer.addEventListener('blur', () => show(false), { signal });
}

/** The shape's painted extent in the page's inches. */
export function paintedBox(page: SVGSVGElement, shape: SVGGElement): Box | null {
    const local = shape.getBBox(),
        toPage = page.getScreenCTM()?.inverse().multiply(shape.getScreenCTM()!);
    if (!toPage) return null;
    const corners = [
        [local.x, local.y],
        [local.x + local.width, local.y],
        [local.x, local.y + local.height],
        [local.x + local.width, local.y + local.height],
    ].map(([x, y]) => {
        const p = page.createSVGPoint();
        p.x = x!;
        p.y = y!;
        return p.matrixTransform(toPage);
    });
    const xs = corners.map((p) => p.x),
        ys = corners.map((p) => p.y);
    const x = Math.min(...xs),
        y = Math.min(...ys);
    return { x, y, width: Math.max(...xs) - x, height: Math.max(...ys) - y };
}

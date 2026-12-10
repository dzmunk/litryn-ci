// The canvas draws in each page's own SVG, in its inch user space.
import type { ExactInches } from '../../protocol';

export type SvgFactory = <T extends keyof SVGElementTagNameMap>(name: T) => SVGElementTagNameMap[T];

/** Makes SVG elements of `root`, the page frame's document. */
export const svgFactory =
    (root: Document): SvgFactory =>
    <T extends keyof SVGElementTagNameMap>(name: T) =>
        root.createElementNS('http://www.w3.org/2000/svg', name);

/** Sets each attribute to its value's text. */
export function setAttributes(element: Element, attributes: Record<string, string | number>) {
    for (const [name, value] of Object.entries(attributes))
        element.setAttribute(name, String(value));
}

/** A pointer's position on a page, in the page's inches. */
export function pagePoint(svg: SVGSVGElement, at: { clientX: number; clientY: number }) {
    const matrix = svg.getScreenCTM();
    if (!matrix) throw Error('Native page transform unavailable.');
    const p = svg.createSVGPoint();
    p.x = at.clientX;
    p.y = at.clientY;
    return p.matrixTransform(matrix.inverse());
}

/** An exact length as a number of inches, for drawing only. */
export const inchesOf = (value: ExactInches & { negative?: boolean }) =>
    ((value.negative ? -1 : 1) * Number(value.numerator)) / Number(value.denominator);

/** A handle's focus, shown by a heavier solid stroke of its box: a CSS outline (the browser's own
 * focus ring too) is drawn in the page's inch user space, a pixel's width an inch wide. */
export function focusStroke(layer: SVGGElement, rect: SVGRectElement) {
    layer.style.outline = 'none';
    layer.addEventListener('focus', () => {
        rect.setAttribute('stroke-width', '0.03125');
        rect.removeAttribute('stroke-dasharray');
    });
    layer.addEventListener('blur', () =>
        setAttributes(rect, { 'stroke-width': '0.015625', 'stroke-dasharray': '.06 .03' }),
    );
}

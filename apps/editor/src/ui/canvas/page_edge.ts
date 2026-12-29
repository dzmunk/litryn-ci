// What stands off a page (EDITOR_APP "Rulers and the page edge"). Round each page the canvas draws
// over (near_pages.ts) bands of the pasteboard's colour cover what stands past its cut box, its
// paper with its bleed: opaque with the Text tool, so that the page shows as it will be printed,
// and a veil with Select objects and the drawing tools, so that what stands off it stays in view,
// weaker, and an object dragged off can still be found. They cover the page's own marks there too
// and stand under the canvas's, so the handles over them stand at full strength. They reach to the
// middle of the gaps between rows of pages, or past a bleed wider than that, and far past the pages
// on their outer sides, none toward a page of the same spread. Over them the page's shadow is drawn
// again at their strength, as the page style draws it under the page, so that where nothing stands
// off it the page looks as it does without them. Nothing clips a page: its own paint draws the same
// with every tool, which a browser does not do for a page it clips.
import type { PublishingState } from '../../protocol';
import type { Installation } from './installation';
import { inchesOf, setAttributes } from './svg';

/** How much of what stands beside a page the pasteboard's colour covers with Select objects. */
export const VEIL = 0.6;
// Half the gap between two rows of pages, in CSS pixels (the editor's page style), how many screen
// sizes the bands reach past a page (no window is larger, and its size, unlike the window's, is read
// without asking for layout), and the room round its paper its shadow is drawn in.
const HALF_GAP = 12;
const REACH = 2;
const ROOM = 32;

type Page = PublishingState['pages'][number];
type Box = readonly [number, number, number, number];

type Look = { pasteboard: string; shadow: string };
/** Each frame document's pasteboard colour and its pages' shadow, read once; none for a document
 * with no window, which shows nothing. */
const looks = new WeakMap<Document, Look>();
function look(svg: SVGSVGElement): Look | null {
    const root = svg.ownerDocument;
    let found = looks.get(root);
    const shown = root.defaultView;
    if (!found && typeof shown?.getComputedStyle === 'function' && root.body) {
        const section = svg.parentElement;
        found = {
            pasteboard: shown.getComputedStyle(root.body).backgroundColor,
            shadow: section ? shown.getComputedStyle(section).boxShadow : 'none',
        };
        looks.set(root, found);
    }
    return found ?? null;
}

/** The box `page` is cut at, in its inches from its paper's corner: left, top, right, bottom, its
 * paper with its bleed. */
export function cutBox(page: Page): Box {
    const [top = 0, right = 0, bottom = 0, left = 0] = (page.bleed ?? []).map(inchesOf);
    return [-left, -top, inchesOf(page.width) + right, inchesOf(page.height) + bottom];
}

/** Covers or veils what stands past the cut box (`cutBox`) of each page `inst` draws over. */
export function pageEdges(inst: Installation) {
    const { graph, guidesOnly, zoom = 1 } = inst.context;
    const strength = guidesOnly ? 1 : VEIL;
    for (const [index, svg] of inst.pages.entries()) {
        const page = graph.pages[index];
        const seen = page && inst.near.has(svg) ? look(svg) : null;
        if (!page || !seen) continue;
        const view = svg.viewBox.baseVal;
        // The page's CSS pixels an inch at the zoom.
        const scale = ((Number(svg.getAttribute('width')) || 96 * view.width) / view.width) * zoom;
        bands(inst, svg, index, page, scale, strength, seen.pasteboard);
        shadow(inst, svg, page, scale, strength, seen.shadow);
    }
}

/** Whether page `svg` has its bands before it and after it: a page of a spread has none toward
 * the others of its spread, whose bands above and below meet its own at the paper's edge they
 * share. */
function sidesOf(svg: SVGSVGElement) {
    const spread = svg.parentElement?.getAttribute('data-spread') ?? '';
    return [!/^(next|last)$/.test(spread), !/^(first|next)$/.test(spread)] as const;
}

/** Whether page `index` of `pages` stands in the first row of pages and in the last: the pages of
 * a spread stand in one. */
function rowEnds(pages: readonly SVGSVGElement[], index: number) {
    const spread = (i: number) => pages[i]?.parentElement?.getAttribute('data-spread') ?? '';
    let [first, last] = [index, index];
    while (first > 0 && /^(next|last)$/.test(spread(first))) first--;
    while (last < pages.length - 1 && /^(first|next)$/.test(spread(last))) last++;
    return [first === 0, last === pages.length - 1] as const;
}

/** The bands round page `index`, `svg`, past its cut box, at `strength`, `scale` its pixels an
 * inch. */
function bands(
    inst: Installation,
    svg: SVGSVGElement,
    index: number,
    page: Page,
    scale: number,
    strength: number,
    fill: string,
) {
    const view = svg.viewBox.baseVal;
    const screen = inst.context.root.defaultView?.screen;
    const reach = (REACH * Math.max(screen?.width ?? 0, screen?.height ?? 0, 1000)) / scale;
    const gap = HALF_GAP / scale;
    const [cutLeft, cutTop, cutRight, cutBottom] = cutBox(page);
    const [first, last] = rowEnds(inst.pages, index);
    const from = first ? cutTop - reach : Math.min(view.y - gap, cutTop);
    const to = last ? cutBottom + reach : Math.max(view.y + view.height + gap, cutBottom);
    const [before, after] = sidesOf(svg);
    const [x0, x1] = [before ? cutLeft : 0, after ? cutRight : inchesOf(page.width)];
    const sides = [
        ['before', before, cutLeft - reach, from, cutLeft, to],
        ['after', after, cutRight, from, cutRight + reach, to],
        ['above', true, x0, from, x1, cutTop],
        ['below', true, x0, cutBottom, x1, to],
    ] as const;
    for (const [side, drawn, xa, ya, xb, yb] of sides) {
        if (!drawn || !(xb > xa) || !(yb > ya)) continue;
        setAttributes(inst.take(svg, `edge/${side}`, 'rect'), {
            'data-publishing-edge': side,
            x: xa,
            y: ya,
            width: xb - xa,
            height: yb - ya,
            fill,
            'fill-opacity': strength,
            'pointer-events': 'none',
            'aria-hidden': 'true',
        });
    }
}

/** The page's shadow round its paper over the bands, at their `strength`: the page style's, drawn
 * by the browser as it draws it under the page, where the bands stand alone, in the page's pixels.
 * Within the cut box, where a bleed widens it, and toward a page of the same spread, the page
 * style's own stands uncovered. */
function shadow(
    inst: Installation,
    svg: SVGSVGElement,
    page: Page,
    scale: number,
    strength: number,
    cast: string,
) {
    if (!cast || cast === 'none') return;
    const root = svg.ownerDocument;
    const [width, height] = [inchesOf(page.width) * scale, inchesOf(page.height) * scale];
    const make = (name: string, attributes: Record<string, string | number>) => {
        const element = root.createElementNS('http://www.w3.org/2000/svg', name);
        for (const [key, value] of Object.entries(attributes))
            element.setAttribute(key, `${value}`);
        return element;
    };
    const group = make('g', {
        'data-canvas': '',
        'data-publishing-edge': 'shadow',
        transform: `scale(${1 / scale})`,
        'pointer-events': 'none',
        'aria-hidden': 'true',
    });
    const room = make('foreignObject', {
        x: -ROOM,
        y: -ROOM,
        width: width + 2 * ROOM,
        height: height + 2 * ROOM,
    });
    const paper = root.createElement('div');
    const style = [`width:${width}px;height:${height}px;margin:${ROOM}px`];
    style.push(`box-shadow:${faded(cast, strength)}`);
    const [l = 0, t = 0, r = 0, b = 0] = cutBox(page).map((inches) => inches * scale);
    const [before, after] = sidesOf(svg);
    if (l < 0 || t < 0 || r > width || b > height || !before || !after) {
        const [x0, x1] = [before ? -ROOM : 0, after ? width + ROOM : width];
        const [y0, y1] = [-ROOM, height + ROOM];
        const around = [x0, y0, x1, y0, x1, y1, x0, y1, x0, y0, l, t, l, b, r, b, r, t, l, t];
        const points = around.map((v, i) => `${v}px${i % 2 ? ',' : ' '}`).join('');
        style.push(`clip-path:polygon(evenodd,${points.slice(0, -1)})`);
    }
    paper.setAttribute('style', style.join(';'));
    room.append(paper);
    group.append(room);
    inst.keepCopy(svg, 'edge/shadow', group);
}

/** `cast`, a computed box-shadow, its colours' alpha times `strength`. */
const faded = (cast: string, strength: number) =>
    strength === 1
        ? cast
        : cast.replace(/rgba?\(([^)]*)\)/g, (_, parts: string) => {
              const [r, g, b, a = '1'] = parts.split(',').map((part) => part.trim());
              return `rgba(${r}, ${g}, ${b}, ${Number(a) * strength})`;
          });

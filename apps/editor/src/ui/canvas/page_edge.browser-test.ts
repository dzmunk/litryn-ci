import type { PublishingState } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import type { CanvasContext, Installation } from './installation';
import { KeptElements } from './kept';
import { cutBox, pageEdges, VEIL } from './page_edge';
import { svgFactory } from './svg';

const inches = (n: number) => ({ numerator: String(n * 16), denominator: '16' });
// The page style's shadow under each page (the editor's page style).
const SHADOW = 'rgba(23, 35, 55, 0.1) 0px 2px 8px 0px';

/** A page's svg in `root`, in a section with the page style's shadow (of a spread where `spread`
 * names its place), showing `view` (its inches) at 96 pixels an inch: its own paint and one mark
 * over it, as the native page stands them. */
function page(root: HTMLElement, view: string, spread = '') {
    const section = document.createElement('section');
    section.style.boxShadow = SHADOW;
    if (spread) section.dataset.spread = spread;
    const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.classList.add('page');
    svg.setAttribute('viewBox', view);
    svg.setAttribute('width', String(96 * Number(view.split(' ')[2])));
    const paint = document.createElementNS('http://www.w3.org/2000/svg', 'g');
    const mark = document.createElementNS('http://www.w3.org/2000/svg', 'g');
    svg.append(paint, mark);
    section.append(svg);
    root.append(section);
    return { svg, paint, mark };
}

/** An installation on `pages`, those `near` the view, each 5 by 4 inches with a bleed of `bleed`
 * inches each side: the Text tool's (`guidesOnly`) or Select's. */
function installation(
    pages: SVGSVGElement[],
    near: SVGSVGElement[],
    guidesOnly: boolean,
    bleed = 0.25,
) {
    const bleeds = [bleed, bleed, bleed, bleed].map(inches);
    const graph = {
        pages: pages.map(() => ({ width: inches(5), height: inches(4), bleed: bleeds })),
    } as unknown as PublishingState;
    const context = { graph, root: document, guidesOnly, zoom: 1 } as unknown as CanvasContext;
    const kept = new KeptElements();
    const inst = {
        context,
        pages,
        near: new Set(near),
        held: new Set(),
        take: (parent, key, name) => kept.take(parent, key, name),
        keepCopy: (parent, key, copy) => kept.keepCopy(parent, key, copy),
    } as Partial<Installation> as Installation;
    const draw = () => {
        kept.begin(svgFactory(document));
        pageEdges(inst);
        kept.settle();
    };
    return { inst, draw };
}

/** The bands and the shadow on `svg`, by their sides, in order. */
const sides = (svg: SVGSVGElement) =>
    [...svg.querySelectorAll('[data-publishing-edge]')].map((e) =>
        e.getAttribute('data-publishing-edge'),
    );

/** `inches` to a millionth of an inch. */
const round = (inches: number) => Math.round(inches * 1e6) / 1e6;

/** A band's box in its page's inches, to a millionth: left, top, right, bottom. */
function box(svg: SVGSVGElement, side: string) {
    const e = svg.querySelector(`[data-publishing-edge="${side}"]`);
    const [x, y, w, h] = ['x', 'y', 'width', 'height'].map((n) => Number(e?.getAttribute(n)));
    return [x!, y!, x! + w!, y! + h!].map(round);
}

/** The shadow drawn again on `svg`: its paper, the element the browser draws it round. */
const shadowOf = (svg: SVGSVGElement) =>
    svg.querySelector<HTMLElement>('[data-publishing-edge="shadow"] foreignObject > div');

test('with the Text tool what stands round a page is covered, with Select veiled, and nothing clips it', (root) => {
    const off = page(root, '0 0 5 4');
    const { inst, draw } = installation([off.svg], [off.svg], true);
    assert.equal(cutBox(inst.context.graph.pages[0]!).join(' '), '-0.25 -0.25 5.25 4.25', 'cut');
    draw();
    // The only page: the first row and the last, a band each side, over its paint and its marks,
    // and its shadow over them.
    assert.equal(sides(off.svg).join(), 'before,after,above,below,shadow', 'round it');
    const first = off.svg.querySelector('[data-publishing-edge]');
    assert.equal(off.mark.nextElementSibling, first, 'over its paint and marks');
    for (const band of off.svg.querySelectorAll('rect[data-publishing-edge]'))
        assert.equal(band.getAttribute('fill-opacity'), '1', 'the Text tool covers it');
    assert.equal(getComputedStyle(off.svg).clipPath, 'none', 'nothing clips the page');
    // From the bleed box, which is printed, to past the view; the bands meet at its corners.
    const [, bTop, bRight, bBottom] = box(off.svg, 'before');
    assert.equal(bRight, -0.25, 'the band before ends at the bleed');
    assert.ok(bTop < -10 && bBottom > 14, 'the bands beside it reach past the view');
    assert.equal(box(off.svg, 'after')[0], 5.25, 'the one after begins at it');
    const [aLeft, , aRight, aBottom] = box(off.svg, 'above');
    assert.equal(`${aLeft} ${aRight} ${aBottom}`, '-0.25 5.25 -0.25', 'above, to the bleed');
    assert.equal(box(off.svg, 'below')[1], 4.25, 'below, from the bleed');
    const band = off.svg.querySelector('[data-publishing-edge="after"]')!;
    assert.equal(band.getAttribute('pointer-events'), 'none', 'presses go through');
    // With Select objects, the same bands where they stood, seen through.
    (inst.context as { guidesOnly: boolean }).guidesOnly = false;
    draw();
    assert.equal(off.svg.querySelector('[data-publishing-edge]'), first, 'kept');
    assert.equal(off.mark.nextElementSibling, first, 'unmoved');
    assert.equal(band.getAttribute('fill-opacity'), String(VEIL), 'veiled');
    assert.equal(getComputedStyle(off.svg).clipPath, 'none', 'nor with Select');
    // Its page drawn over no more, they go.
    (inst as { near: ReadonlySet<SVGSVGElement> }).near = new Set();
    draw();
    assert.ok(!off.svg.querySelector('[data-publishing-edge]'), 'gone with its page');
});

test("the page's shadow is drawn again over its bands, at their strength, past its cut box", (root) => {
    const plain = page(root, '0 0 5 4');
    const { inst, draw } = installation([plain.svg], [plain.svg], true, 0);
    draw();
    // Round the paper in the page's pixels, five inches by four at 96 an inch.
    const group = plain.svg.querySelector('[data-publishing-edge="shadow"]')!;
    assert.equal(group.getAttribute('transform'), `scale(${1 / 96})`, 'in pixels');
    const paper = shadowOf(plain.svg)!;
    assert.equal(Math.round(paper.getBoundingClientRect().width), 480, 'round the paper');
    assert.equal(getComputedStyle(paper).boxShadow, SHADOW, 'as the page style draws it');
    assert.equal(getComputedStyle(paper).clipPath, 'none', 'all of it, with no bleed');
    assert.equal(getComputedStyle(paper).pointerEvents, 'none', 'presses go through');
    (inst.context as { guidesOnly: boolean }).guidesOnly = false;
    draw();
    assert.equal(
        getComputedStyle(shadowOf(plain.svg)!).boxShadow,
        `rgba(23, 35, 55, ${0.1 * VEIL}) 0px 2px 8px 0px`,
        "at the veil's strength",
    );
    // A bleed widens the cut box: the shadow under it stands on what the page paints there.
    const bled = page(root, '0 0 5 4');
    installation([bled.svg], [bled.svg], true).draw();
    assert.ok(getComputedStyle(shadowOf(bled.svg)!).clipPath.includes('evenodd'), 'past it');
});

test('a page between others is covered to the middle of the gaps, or to a wider bleed', (root) => {
    const pages = [0, 1, 2].map(() => page(root, '0 0 5 4').svg);
    // A bleed of a sixteenth of an inch, six pixels: twelve, half the gap, an eighth.
    installation(pages, pages, true, 1 / 16).draw();
    assert.equal(sides(pages[1]!).join(), 'before,after,above,below,shadow', 'one between');
    assert.equal(box(pages[1]!, 'above').join(), '-0.0625,-0.125,5.0625,-0.0625', 'above');
    assert.equal(box(pages[1]!, 'below').join(), '-0.0625,4.0625,5.0625,4.125', 'below');
    const [, top, , bottom] = box(pages[1]!, 'before');
    assert.equal(`${top} ${bottom}`, '-0.125 4.125', 'beside it to the middle of the gaps');
    assert.ok(box(pages[0]!, 'above')[1] < -10, 'above the first row, past the view');
    assert.equal(box(pages[0]!, 'below')[3], 4.125, 'below it, to the gap');
    // A quarter inch of bleed fills the gap: no band between the rows, those beside it reach it.
    const wide = [0, 1, 2].map(() => page(root, '0 0 5 4').svg);
    installation(wide, wide, true).draw();
    assert.equal(sides(wide[1]!).join(), 'before,after,shadow', 'only beside it');
    assert.equal(box(wide[1]!, 'before')[1], -0.25, 'to its bleed box');
});

test('what overflows a page past its bleed is covered within its box as well', (root) => {
    // An inch past its paper left and right, half an inch above and below.
    const wide = page(root, '-1 -0.5 7 5');
    installation([wide.svg], [wide.svg], false).draw();
    assert.equal(box(wide.svg, 'before')[2], -0.25, 'from the bleed box, within its box');
    assert.equal(box(wide.svg, 'above')[3], -0.25, 'above it');
    assert.equal(box(wide.svg, 'below')[1], 4.25, 'below it');
});

test('a spread stands in one row and has no band between its pages', (root) => {
    const first = page(root, '0 0 5 4', 'first');
    const last = page(root, '0 0 5 4', 'last');
    const after = page(root, '0 0 5 4');
    installation([first.svg, last.svg, after.svg], [first.svg, last.svg], false, 1 / 16).draw();
    assert.equal(sides(first.svg).join(), 'before,above,below,shadow', 'the first');
    assert.equal(sides(last.svg).join(), 'after,above,below,shadow', 'the last');
    // Above the two, the bands meet where the pages do.
    assert.equal(box(first.svg, 'above')[2], 5, 'to its right edge');
    assert.equal(box(last.svg, 'above')[0], 0, 'from its left edge');
    // The page style's shadow of each stands uncovered toward the other: not drawn again there.
    for (const { svg } of [first, last])
        assert.ok(getComputedStyle(shadowOf(svg)!).clipPath.includes('evenodd'), 'its shadow');
    assert.ok(
        !after.svg.querySelector('[data-publishing-edge]'),
        'a page far from the view, untouched',
    );
});

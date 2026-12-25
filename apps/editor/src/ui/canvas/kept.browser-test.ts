import { assert, test } from '../../testing/browser_harness';
import { KeptElements, setAttributes, setStyle } from './kept';
import { svgFactory } from './svg';

const NS = 'http://www.w3.org/2000/svg';
const make = svgFactory(document);

/** A page in `root` holding the publication's own paint, which the canvas draws after. */
function page(root: HTMLElement) {
    const svg = document.createElementNS(NS, 'svg');
    svg.append(document.createElementNS(NS, 'path'));
    root.append(svg);
    return svg;
}

/** What `run` writes under `svg`, one line a write: where, and what. */
function writes(svg: SVGSVGElement, run: () => void) {
    const seen: MutationRecord[] = [];
    const watch = new MutationObserver((records) => seen.push(...records));
    watch.observe(svg, { subtree: true, childList: true, attributes: true, characterData: true });
    run();
    seen.push(...watch.takeRecords());
    watch.disconnect();
    return seen.map((r) => {
        const moved = [...r.addedNodes, ...r.removedNodes].map((n) => (n as Element).id);
        const at = r.target === svg ? 'page' : (r.target as Element).id || r.target.nodeName;
        return `${at} ${r.type} ${r.attributeName ?? moved.join('+')}`;
    });
}

/** The ids of `svg`'s children the canvas drew, in order. */
const order = (svg: SVGSVGElement) =>
    [...svg.children]
        .map((c) => c.id)
        .filter(Boolean)
        .join(' ');

/** One installation asking for `ids` on `svg`, in that order, each drawn as a layer with its
 * cursor and a box. */
function draw(kept: KeptElements, svg: SVGSVGElement, ids: string[]) {
    kept.begin(make);
    const drawn = ids.map((id) => {
        const layer = kept.take(svg, id, 'g');
        setAttributes(layer, { id, role: 'button' });
        setStyle(layer, { cursor: 'move' });
        setAttributes(kept.take(layer, 'box', 'rect'), { width: 1, height: 1 });
        return layer;
    });
    kept.settle();
    return drawn;
}

test('drawn again with nothing changed, the canvas keeps its elements and writes nothing', (root) => {
    const svg = page(root);
    const kept = new KeptElements();
    const first = draw(kept, svg, ['a', 'b']);
    let again: SVGGElement[] = [];
    const written = writes(svg, () => (again = draw(kept, svg, ['a', 'b'])));
    assert.equal(written.join(', '), '', 'nothing written');
    assert.ok(
        again.every((layer, i) => layer === first[i] && layer.isConnected),
        'each element the one drawn before, where it stood',
    );
    assert.equal(order(svg), 'a b', 'after the page paint');
    assert.equal(svg.firstElementChild?.localName, 'path', 'the paint first');
});

test('what an installation no longer asks for or writes goes, an element, an attribute, a style', (root) => {
    const svg = page(root);
    const kept = new KeptElements();
    const [a] = draw(kept, svg, ['a', 'b']);
    // A gesture marked it meanwhile.
    a!.setAttribute('visibility', 'hidden');
    a!.style.setProperty('touch-action', 'none');
    a!.append(document.createElementNS(NS, 'circle'));
    kept.begin(make);
    const again = kept.take(svg, 'a', 'g');
    setAttributes(again, { id: 'a' });
    setStyle(again, { cursor: 'move' });
    kept.settle();
    assert.equal(again, a, 'the same element');
    assert.equal(order(svg), 'a', 'the one not asked for is gone');
    assert.equal(
        again.getAttributeNames().sort().join(' '),
        'data-canvas id style',
        'the attributes written, and the mark of what stands on a page',
    );
    assert.equal(again.getAttribute('style'), 'cursor: move;', 'the style written');
    assert.equal(again.children.length, 0, 'and none of what it held');
});

test('a changed order moves only what changed it, a new one where it is asked for', (root) => {
    const svg = page(root);
    const kept = new KeptElements();
    draw(kept, svg, ['a', 'b', 'c', 'd']);
    // A foreign element after them, as the page's own outline of an object in text is.
    const foreign = svg.appendChild(document.createElementNS(NS, 'rect'));
    const moved = writes(svg, () => draw(kept, svg, ['d', 'a', 'b', 'c']));
    assert.equal(order(svg), 'd a b c', 'in the order asked for');
    assert.equal(moved.join(', '), 'page childList d, page childList d', 'only d moves');
    const added = writes(svg, () => draw(kept, svg, ['n', 'd', 'a', 'x', 'b', 'c']));
    assert.equal(order(svg), 'n d a x b c', 'each new one where it is asked for');
    assert.equal(
        added.filter((w) => w.startsWith('page')).join(', '),
        'page childList n, page childList x',
        'no old one moves',
    );
    assert.equal(svg.lastElementChild, foreign, 'the foreign element stays where it was');
});

test('a copy of the page paint is kept while it is the same', (root) => {
    const svg = page(root);
    const kept = new KeptElements();
    const copy = (opacity: string) => {
        const element = document.createElementNS(NS, 'use');
        element.setAttribute('opacity', opacity);
        return element;
    };
    kept.begin(make);
    const layer = kept.take(svg, 'crop', 'g');
    const first = kept.keepCopy(layer, 'behind', copy('.35'));
    kept.settle();
    kept.begin(make);
    const same = kept.keepCopy(kept.take(svg, 'crop', 'g'), 'behind', copy('.35'));
    kept.settle();
    assert.equal(same, first, 'the same copy');
    assert.equal(first.getAttribute('opacity'), '.35', 'nothing taken from it');
    kept.begin(make);
    const other = kept.keepCopy(kept.take(svg, 'crop', 'g'), 'behind', copy('.5'));
    kept.settle();
    assert.ok(other !== first && !first.isConnected, 'another copy replaces it');
    assert.equal(layer.children.length, 1, 'alone');
});

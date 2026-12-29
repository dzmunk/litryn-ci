import { assert, test } from '../../testing/browser_harness';
import { zoomSpreads } from './spread_zoom';

const PLACE =
    '--spread-left:426.5px;--spread-half:426.5px;--spread-rise:-640.75px;--spread-tail:0px';

/** A spread page's section as native output writes it, in a document of its own. */
function spread() {
    const doc = document.implementation.createHTMLDocument('');
    const main = doc.createElement('main');
    main.id = 'document';
    const section = doc.createElement('section');
    section.dataset.spread = 'last';
    section.setAttribute('style', PLACE);
    main.append(section);
    doc.body.append(main);
    return { doc, section };
}

test('a spread place scales with its pages, and an update writes a new place to scale', () => {
    const { doc, section } = spread();
    zoomSpreads(doc, 0.5);
    assert.equal(
        section.getAttribute('style'),
        '--spread-left:213.25px;--spread-half:213.25px;--spread-rise:-320.375px;--spread-tail:0px',
        'halved',
    );
    // Scaled again from the place as written, never from the scaled one.
    zoomSpreads(doc, 2);
    assert.equal(
        section.style.getPropertyValue('--spread-left'),
        '853px',
        'doubled from the place as written',
    );
    zoomSpreads(doc, 1);
    assert.equal(section.getAttribute('style'), PLACE, 'back to the place as written');
    // An update writes the section's place again: that is the one scaled now.
    section.setAttribute(
        'style',
        '--spread-left:100px;--spread-half:50px;--spread-rise:-10px;--spread-tail:4px',
    );
    zoomSpreads(doc, 0.5);
    assert.equal(section.style.getPropertyValue('--spread-tail'), '2px', 'the new tail halved');
    assert.equal(section.style.getPropertyValue('--spread-left'), '50px', 'the new left halved');
});

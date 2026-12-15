import type { BoxValues } from '../../protocol';
import { assert, test } from '../../testing/browser_harness';
import { markStyled, paintChoices } from './paint_choices';

const from = (more: Partial<NonNullable<BoxValues['fromStyle']>>) =>
    ({
        fromStyle: {
            fill: false,
            paint: false,
            width: false,
            edgePaint: [false, false, false, false],
            edgeWidth: [false, false, false, false],
            corners: [false, false, false, false],
            ...more,
        },
    }) as unknown as BoxValues;

test('a box control shows a part its object style gives as the style’s, part by part', (root) => {
    const [fill, width, corner, edge] = ['select', 'input', 'input', 'select'].map((tag) =>
        root.appendChild(document.createElement(tag)),
    ) as HTMLElement[];
    const box = from({ fill: true, corners: [true, false, true, true], edgePaint: [false, true] });
    markStyled(
        box,
        [fill!, 'fill'],
        [width!, 'stroke-width'],
        [corner!, 'corner', undefined, 'top-left'],
        [edge!, 'edge-paint', 'right'],
    );
    assert.ok(fill!.hasAttribute('data-from-style'), 'the fill is the style’s');
    assert.ok(!width!.hasAttribute('data-from-style'), 'the width is the box’s');
    assert.ok(corner!.hasAttribute('data-from-style'), 'the top left corner is the style’s');
    assert.ok(edge!.hasAttribute('data-from-style'), 'the right edge is the style’s');
    // All corners are the style's only when every one is.
    markStyled(box, [corner!, 'corner', undefined, 'all']);
    assert.ok(!corner!.hasAttribute('data-from-style'), 'one corner is the box’s');
    // Written on the box, the part is no longer shown as the style's.
    markStyled(from({}), [fill!, 'fill']);
    assert.ok(!fill!.hasAttribute('data-from-style'), 'the fill written on the box');
});

test('Clear leads a box’s paint choices when it may take the box’s own paint away', (root) => {
    const select = root.appendChild(document.createElement('select'));
    paintChoices(select, null, { kind: 'none' } as never, undefined, true);
    assert.equal(
        [...select.options]
            .slice(0, 3)
            .map((o) => `${o.value}:${o.textContent}`)
            .join(','),
        '-:Clear,none:None,black:black',
        'Clear, then None',
    );
    assert.equal(select.value, 'none', 'none chosen');
    paintChoices(select, null, { kind: 'none' } as never);
    assert.equal(select.options[0]!.value, 'none', 'no Clear without it');
});

import { assert, test } from '../../testing/browser_harness';
import { type Build, showBound } from './field_rows';
import { type FrameFacts } from './object_facts';
import { edgeRows, paintRows } from './object_rows';

test('a box shows the parts its style supplies and writes None and an empty field separately', (root) => {
    const changes: string[] = [];
    const b: Build<FrameFacts> = {
        bound: [],
        paints: [],
        corner: 'top-left',
        edge: 'right',
        redraw: () => show(),
        write: (name, _field, value) => changes.push(name + '=' + value),
    };
    const fromStyle = {
        fill: true,
        paint: false,
        width: false,
        corners: [true, false, true, true],
        edgePaint: [false, true, false, false],
        edgeWidth: [false, false, false, false],
    };
    const facts = {
        box: {
            fromStyle,
            fill: 'rust',
            stroke: 'black',
            strokeWidth: '2',
            corners: ['1', '0', '1', '1'],
            edges: { right: { paint: 'white', width: '1' } },
        },
    } as unknown as FrameFacts;
    root.append(...paintRows(b).rows, ...edgeRows(b));
    const show = () => b.bound.forEach((row) => showBound(row, facts));
    show();
    const [fill, , width, , corner, , edge] = b.bound.map((row) => row.field.control);
    const marked = (control: HTMLElement) => control.hasAttribute('data-from-style');
    assert.ok(marked(fill!) && !marked(width!), 'the style gives the fill alone');
    assert.ok(marked(corner!) && marked(edge!), 'the chosen corner and edge come from the style');
    b.corner = 'all';
    fromStyle.fill = false;
    show();
    assert.ok(!marked(corner!) && !marked(fill!), 'one own corner and the own fill');
    for (const value of ['none', '']) {
        fill!.value = value;
        fill!.dispatchEvent(new Event('change'));
    }
    assert.equal(changes.join(','), 'fill=none,fill=', 'write none, then remove the fill');
});

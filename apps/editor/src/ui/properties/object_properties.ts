// Properties for a selected text frame (the workspace design's Properties, LANGUAGE §5): Position
// and size, Columns, Text inset and alignment, Story, Fill and stroke, and Shape and text on a
// path. Each field is written on that frame as one checked edit and one Undo step (`object.set`),
// a refusal shown under the field that failed. A frame whose text sets its height shows the height
// but never writes it; a frame whose shape gives its size writes neither width nor height.
import { say } from '../../messages/say';
import { positionRows, watchPosition } from './page_geometry';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import { runCommand, type UiContext } from '../shell/context';
import { committer, refusal } from './field_commit';
import { swatchesOf } from './swatches';
import { createGraphicProperties } from './graphic_properties';
import { createImageProperties } from './image_properties';
import { type FrameFacts, frameFacts, sameFrame } from './object_facts';
import { watchObject } from './object_reading';
import {
    autoSizeRows,
    type Build,
    columnRows,
    edgeRows,
    insetRows,
    paintRows,
    shapeRows,
} from './object_rows';
import { showBound } from './field_rows';

const POSITION = {
    x: { test: 'frame.x' },
    y: { test: 'frame.y' },
    width: { test: 'frame.width' },
    height: { test: 'frame.height' },
};

/** Its thread's frames in reading order, each moved earlier or later as one edit. */
function threadList(ui: UiContext, shown: () => FrameFacts | null) {
    const list = make('ol');
    list.dataset.test = 'thread.list';
    list.setAttribute('aria-label', 'Frame reading order');
    const move = (index: number, delta: number) => {
        const facts = shown();
        if (!facts) return;
        const order = facts.thread.map((f) => f.id);
        [order[index], order[index + delta]] = [order[index + delta]!, order[index]!];
        runCommand(ui, 'story.thread', { story: facts.story, order, document: facts.document });
    };
    const show = (f: FrameFacts) =>
        list.replaceChildren(
            ...f.thread.map((frame, index) => {
                const li = make('li', 'properties__row', `Page ${frame.page}`);
                if (frame.here) li.append(' · selected');
                for (const [label, delta, end] of [
                    ['Earlier', -1, say('properties.thread-first')],
                    ['Later', 1, say('properties.thread-last')],
                ] as const)
                    li.append(
                        button({
                            label: `Move thread frame ${index + 1} ${label.toLowerCase()}`,
                            icon: delta < 0 ? 'arrow-up' : 'arrow-down',
                            iconOnly: true,
                            variant: 'quiet',
                            disabled: f.thread[index + delta] ? '' : end,
                            onClick: () => move(index, delta),
                        }),
                    );
                return li;
            }),
        );
    return { list, show };
}

/** The story the frame holds, its thread, and Fit Frame and Add Frames. */
function storyRows(ui: UiContext, shown: () => FrameFacts | null) {
    const where = make('output', 'properties__value');
    where.dataset.test = 'frame.story';
    const row = make('div', 'properties__row');
    row.append(make('span', 'properties__label', 'Story'), where);
    const run = (command: string) => () => {
        const facts = shown();
        if (facts) runCommand(ui, command, { key: facts.key, document: facts.document });
    };
    const actions = make('div', 'properties__actions');
    actions.append(
        button({ label: 'Fit frame to text', test: 'story.fit-frame', onClick: run('frame.fit') }),
        button({
            label: 'Add frames for its text',
            test: 'story.extend',
            onClick: run('story.extend'),
        }),
    );
    const thread = threadList(ui, shown);
    const show = (f: FrameFacts) => {
        where.textContent = f.story;
        thread.show(f);
    };
    return { rows: [row, thread.list, actions], show };
}

function createFrameProperties(ui: UiContext) {
    const root = make('div', 'properties');
    // The object it shows, by its key, for a journey to wait on.
    root.dataset.test = 'properties.object';
    const commit = committer(ui);
    let facts: FrameFacts | null = null;
    const line = make('p');
    line.dataset.test = 'frame.error';
    const error = refusal(line);
    const b: Build = {
        bound: [],
        paints: [],
        corner: 'all',
        edge: 'top',
        write(field, marked, value, part = {}) {
            if (!facts) return;
            const { key, document } = facts;
            commit(marked, 'object.set', { key, document, field, value, ...part }, error);
        },
        redraw: () => facts && show(facts),
    };
    const columns = columnRows(b);
    const inset = insetRows(b);
    const story = storyRows(ui, () => facts);
    const paint = paintRows(b);
    const sections: [string, HTMLElement[]][] = [
        ['Position and size', [...positionRows(b, POSITION), ...autoSizeRows(b)]],
        ['Columns', columns.rows],
        ['Text inset and alignment', inset.rows],
        ['Story', story.rows],
        ['Fill and stroke', [...paint.rows, ...edgeRows(b)]],
        ['Shape and text on a path', shapeRows(b)],
    ];
    // Each opens until the person closes it; Properties remembers that per kind of object.
    for (const [title, rows] of sections) {
        const section = panelSection({ title, test: 'properties.frame' });
        section.body.append(...rows);
        root.append(section);
    }
    root.append(line);
    const show = (next: FrameFacts) => {
        const swatches = swatchesOf(ui.store.get());
        for (const field of b.paints) field.setSwatches(swatches);
        for (const bound of b.bound) showBound(bound, next);
        for (const part of [columns, inset, story, paint]) part.show(next);
    };
    const destroy = watchObject(
        ui,
        frameFacts,
        (next) => {
            facts = next;
            root.hidden = !next;
            root.dataset.testKey = next?.key ?? '';
            if (next) show(next);
        },
        sameFrame,
    );
    return { root, destroy: watchPosition(ui, b, () => facts, destroy) };
}

/** Properties for a selected object: a text frame's, a drawn shape's or a picture's; each shows
 * only for its own kind. */
export function createObjectProperties(ui: UiContext) {
    const parts = [
        createFrameProperties(ui),
        createGraphicProperties(ui),
        createImageProperties(ui),
    ];
    const root = make('div');
    root.append(...parts.map((part) => part.root));
    return { root, destroy: () => parts.forEach((part) => part.destroy()) };
}

// Properties for a selected picture (LANGUAGE §5): Position and size, Fitting and Image. Each
// field is written on that picture as one checked edit and one Undo step (`object.set`), a
// refusal shown under the field. A size written clears the other, which then follows the
// picture's natural aspect; a fit is the group's that holds the picture alone, made when there is
// none. Replace swaps the file and keeps its place; a WebP, GIF, BMP or AVIF is offered as a PNG
// copy first, as Place offers it (publishing.ts owns that offer).
import { say } from '../../messages/say';
import { positionRows, watchPosition } from './page_geometry';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { alternativeText } from './alternative_text';
import { committer, refusal } from './field_commit';
import { type Build, option, showBound } from './field_rows';
import { align } from './fitting_choices';
import { fitField, replacement } from './image_fields';
import { type ImageFacts, imageFacts, sameImage } from './image_facts';
import { watchObject } from './object_reading';

const POSITION = {
    x: { test: 'image.x' },
    y: { test: 'image.y' },
    width: { test: 'image.width' },
    height: { test: 'image.height' },
};
import { showResolution } from '../image_resolution';

type Rows = Build<ImageFacts>;
/** What shows a fact outside a bound field. */
type Shown = ((facts: ImageFacts) => void)[];
/** Its group's fit and alignment, Fit once, and which group they change. */
function fittingRows(b: Rows, shown: Shown) {
    const once = button({
        label: 'Fit once',
        test: 'image.fit-once',
        title: 'Size the image to its box once, keeping its proportions',
        onClick: () => b.write('fit-once', { element: once, control: once }, ''),
    });
    const note = make('p', 'properties__note');
    note.dataset.test = 'image.fit-note';
    shown.push((f) => {
        once.setDisabled(f.fitsOnce ? '' : say('refusals.tree-no-fit'));
        note.textContent = f.grouping;
    });
    return [
        fitField(b, { test: 'image.fit' }),
        option(b, 'content-align', { label: 'Align', test: 'image.content-align' }, align, (f) => ({
            value: f.contentAlign,
            off: f.fit === 'none' ? say('properties.not-fitted') : '',
        })),
        once,
        note,
    ];
}

/** Its alternative text, and the switch that marks it as decoration. */
function alternative(ui: UiContext, facts: () => ImageFacts | null, shows: Shown) {
    const alt = alternativeText({
        words: { test: 'image.alt' },
        decorative: { test: 'image.decorative' },
        async write(value) {
            const held = facts();
            if (!held) return '';
            const { at, subject } = held;
            const change = { at, subject, field: 'alt', value };
            const result = await ui.commands.run('object.appearance', change);
            return result.kind === 'refused' ? result.reason : '';
        },
    });
    shows.push((f) => alt.show(f.document + ':' + f.key, f.alt ?? null));
    return alt.rows;
}

/** Replace: the file chosen goes to Pages' owner of placing, which converts it when it must. */
function imageRows(ui: UiContext, facts: () => ImageFacts | null, shows: Shown) {
    const replace = replacement(ui, {
        test: 'image.replace',
        file: { test: 'image.replace-file' },
    });
    shows.push(replace.show);
    const placement = make('p', 'properties__note');
    placement.dataset.test = 'image.placement';
    const resolution = make('p', 'properties__note image-resolution');
    resolution.dataset.test = 'image.resolution';
    shows.push((f) => showResolution(resolution, f.ppi));
    shows.push((f) => (placement.textContent = f.placement));
    return [placement, resolution, ...alternative(ui, facts, shows), replace.root];
}

export function createImageProperties(ui: UiContext) {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.image';
    const commit = committer(ui);
    let facts: ImageFacts | null = null;
    const line = make('p');
    line.dataset.test = 'image.error';
    const error = refusal(line);
    const shows: Shown = [];
    const b: Rows = {
        bound: [],
        paints: [],
        corner: 'all',
        edge: 'top',
        write(field, marked, value, part = {}) {
            if (!facts) return;
            const { key, document } = facts;
            commit(marked, 'object.set', { key, document, field, value, ...part }, error);
        },
        redraw: () => {},
    };
    for (const [title, rows] of [
        ['Position and size', positionRows(b, POSITION)],
        ['Fitting', fittingRows(b, shows)],
        ['Image', imageRows(ui, () => facts, shows)],
    ] as const) {
        const section = panelSection({ title, test: 'properties.image' });
        section.body.append(...rows);
        root.append(section);
    }
    root.append(line);
    const destroy = watchObject(
        ui,
        imageFacts,
        (next) => {
            facts = next;
            root.hidden = !next;
            root.dataset.testKey = next?.key ?? '';
            if (!next) return;
            for (const bound of b.bound) showBound(bound, next);
            for (const show of shows) show(next);
        },
        sameImage,
    );
    return { root, destroy: watchPosition(ui, b, () => facts, destroy) };
}

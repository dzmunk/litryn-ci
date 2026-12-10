// Properties for a selected picture (LANGUAGE §5): Position and size, Fitting and Image. Each
// field is written on that picture as one checked edit and one Undo step (`object.set`), a
// refusal shown under the field. A size written clears the other, which then follows the
// picture's natural aspect; a fit is the group's that holds the picture alone, made when there is
// none. Replace swaps the file and keeps its place; a WebP, GIF, BMP or AVIF is offered as a PNG
// copy first, as Place offers it (publishing.ts owns that offer).
import { button } from '../kit/button';
import { make } from '../kit/dom';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { committer, type Marked, pairRow, refusal } from './field_commit';
import { type Build, length, option, showBound, type Spec, titled } from './field_rows';
import { type ImageFacts, imageFacts, sameImage } from './image_facts';

type Rows = Build<ImageFacts>;
/** What shows a fact outside a bound field. */
type Shown = ((facts: ImageFacts) => void)[];
/** The files the engine reads, and those offered as a PNG copy. */
const ACCEPT = [
    ...['image/png', 'image/jpeg', 'image/tiff', 'application/pdf', 'image/svg+xml'],
    ...['image/webp', 'image/gif', 'image/bmp', 'image/avif'],
    ...['.png', '.jpg', '.jpeg', '.tif', '.tiff', '.pdf', '.svg'],
    ...['.webp', '.gif', '.bmp', '.avif'],
].join(',');
const FIT: Choice[] = [
    { value: 'none', label: 'None: placed as written' },
    ...titled(['contain', 'cover', 'stretch']),
];
const ALIGN: Choice[] = [
    ...titled(['top-left', 'top', 'top-right', 'left']),
    { value: 'center', label: 'Centre' },
    ...titled(['right', 'bottom-left', 'bottom', 'bottom-right']),
];

/** X and Y, width and height, two to a row; an empty size follows the other. */
function positionRows(b: Rows) {
    const at = (name: 'x' | 'y' | 'width' | 'height', spec: Spec) =>
        length(b, name, spec, (f) => ({ value: f.lengths[name] }));
    return [
        pairRow(
            at('x', { label: 'X', test: 'image.x', lead: 'X' }),
            at('y', { label: 'Y', test: 'image.y', lead: 'Y' }),
        ),
        pairRow(
            at('width', { label: 'Width', test: 'image.width', lead: 'W' }),
            at('height', { label: 'Height', test: 'image.height', lead: 'H' }),
        ),
    ];
}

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
        once.disabled = !f.fitsOnce;
        note.textContent = f.grouping;
    });
    return [
        option(b, 'fit', { label: 'Fit', test: 'image.fit' }, FIT, (f) => ({ value: f.fit })),
        option(b, 'content-align', { label: 'Align', test: 'image.content-align' }, ALIGN, (f) => ({
            value: f.contentAlign,
            off: f.fit === 'none',
        })),
        once,
        note,
    ];
}

/** Replace: the file chosen goes to Pages' owner of placing, which converts it when it must. */
function imageRows(ui: UiContext, facts: () => ImageFacts | null, shows: Shown) {
    const input = make('input');
    input.type = 'file';
    input.accept = ACCEPT;
    input.hidden = true;
    input.dataset.test = 'image.replace-file';
    const replace = button({
        label: 'Replace…',
        test: 'image.replace',
        title: 'Place another file here, keeping its place and size',
        onClick: () => input.click(),
    });
    const placement = make('p', 'properties__note');
    placement.dataset.test = 'image.placement';
    shows.push((f) => (placement.textContent = f.placement));
    input.addEventListener('change', () => {
        const file = input.files?.[0];
        const shown = facts();
        input.value = '';
        if (file && shown)
            ui.events.emit('image-replace', { key: shown.key, document: shown.document, file });
    });
    return [placement, replace, input];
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
        ['Position and size', positionRows(b)],
        ['Fitting', fittingRows(b, shows)],
        ['Image', imageRows(ui, () => facts, shows)],
    ] as const) {
        const section = panelSection({ title, test: 'properties.image' });
        section.body.append(...rows);
        root.append(section);
    }
    root.append(line);
    const destroy = ui.store.watch(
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
    return { root, destroy };
}

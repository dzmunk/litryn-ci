// Properties for a selected picture (LANGUAGE §5): Position and size, Fitting and Image. Each
// field is written on that picture as one checked edit and one Undo step (`object.set`), a
// refusal shown under the field. A size written clears the other, which then follows the
// picture's natural aspect; a fit is the group's that holds the picture alone, made when there is
// none. Replace swaps the file and keeps its place; a WebP, GIF, BMP or AVIF is offered as a PNG
// copy first, as Place offers it (publishing.ts owns that offer).
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { fieldShell } from '../kit/field';
import { writeField } from '../kit/form_draft';
import { switchControl } from '../kit/switch';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { committer, type Marked, pairRow, refusal } from './field_commit';
import { type Build, length, option, showBound, type Spec } from './field_rows';
import { align, fits } from './fitting_choices';
import { type ImageFacts, imageFacts, sameImage } from './image_facts';
import { showResolution } from '../image_resolution';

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
const FIT: Choice[] = [{ value: 'none', label: 'None: placed as written' }, ...fits];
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
        option(b, 'content-align', { label: 'Align', test: 'image.content-align' }, align, (f) => ({
            value: f.contentAlign,
            off: f.fit === 'none',
        })),
        once,
        note,
    ];
}

// A missing description and a deliberately decorative placement are distinct.
// Only an explicit switch writes the empty string. Clearing the text removes the option.
function alternative(ui: UiContext, facts: () => ImageFacts | null, shows: Shown) {
    const input = make('textarea', 'kit-field__input');
    input.rows = 2;
    input.placeholder = 'Describe the image';
    const alt = fieldShell('Alternative text', input, undefined);
    alt.element.dataset.test = 'image.alt';
    const decorative = switchControl({
        label: 'Decorative image',
        test: 'image.decorative',
        onChange: (on) => apply(on ? '' : null),
    });
    function apply(value: string | null) {
        const held = facts();
        if (!held || value === (held.alt ?? null)) return;
        alt.setError(null);
        void ui.commands
            .run('object.appearance', { at: held.at, subject: held.subject, field: 'alt', value })
            .then((result) => {
                if (held !== facts() || result.kind !== 'refused') return;
                decorative.checked = held.alt === '';
                alt.setError(result.reason);
            });
    }
    input.addEventListener('change', () => apply(input.value || null));
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter' && !event.shiftKey && !event.isComposing) {
            event.preventDefault();
            input.blur();
        }
    });
    shows.push((f) => {
        alt.setError(null);
        writeField(input, f.document + ':' + f.key, f.alt ?? '');
        decorative.checked = f.alt === '';
        alt.setDisabled(f.alt === '');
    });
    return [alt.element, decorative];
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
    const resolution = make('p', 'properties__note image-resolution');
    resolution.dataset.test = 'image.resolution';
    shows.push((f) => showResolution(resolution, f.ppi));
    shows.push((f) => (placement.textContent = f.placement));
    input.addEventListener('change', () => {
        const file = input.files?.[0];
        const shown = facts();
        input.value = '';
        if (file && shown)
            ui.events.emit('image-replace', { key: shown.key, document: shown.document, file });
    });
    return [placement, resolution, ...alternative(ui, facts, shows), replace, input];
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

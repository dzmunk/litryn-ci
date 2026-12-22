// The page's Decorations section in Properties (LANGUAGE §7): which artworks the page paints
// before its content (its own list, or its paginate's for a page a paginate makes), one more
// added at the end, the last taken off, or a copy detached into a page you designed; and a
// running head or the page count written at the end of an artwork frame's text, read-only on the
// page. Each is one checked edit and one Undo step (`page.decorate`).
import { button } from '../kit/button';
import { make } from '../kit/dom';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { type KitSection, panelSection } from '../kit/section';
import { selectField } from '../kit/select_field';
import {
    artworkFrames,
    artworksOf,
    decorationOwnerOf,
    decorationsOf,
    decorationsText,
} from '../../edits/decorations';
import type { HeadShow } from '../../protocol';
import type { EditorState } from '../../state/slices';
import { type Commit, type Marked, refusal } from './field_commit';

/** What the section shows for the selected page. */
interface DecorationFacts {
    document: string;
    page: string;
    said: string;
    artworks: string[];
    /** Each artwork's text frames, by id (`*` its first with none). */
    frames: Record<string, Choice[]>;
    /** Its own list of decorations, or its paginate's; null when written by page. */
    current: string[] | null;
    /** A page you designed: a copy can be detached into it. */
    designed: boolean;
}

export function decorationFacts(state: EditorState): DecorationFacts | null {
    const read = state.model.publishing;
    const graph = read?.graph;
    if (!read || read.key.document !== state.session.document || graph?.outcome !== 0) return null;
    const page = graph.pages.find((p) => p.id === state.selection.page);
    if (!page) return null;
    const artworks = artworksOf(graph);
    return {
        document: read.key.document,
        page: page.id,
        said: decorationsText(graph, page.id),
        artworks,
        frames: Object.fromEntries(artworks.map((a) => [a, artworkFrames(graph, a)])),
        current: decorationsOf(graph, decorationOwnerOf(graph, page.id)),
        designed: page.flow === null,
    };
}

const LEVELS: Choice[] = [
    ...['1', '2', '3', '4', '5', '6'].map((n) => ({ value: n, label: n })),
    { value: '0', label: 'Any' },
];
const WHICH: Choice[] = [
    { value: '', label: 'Last on an earlier page' },
    { value: 'first', label: 'First on the page' },
    { value: 'last', label: 'Last on the page' },
];
const SHOWS: Choice[] = [
    { value: 'title', label: 'Title' },
    { value: 'label-title', label: 'Label and title' },
    { value: 'label', label: 'Label' },
    { value: 'number', label: 'Number' },
];

/** The heading a running head shows and the frame it is written in. */
function headFields() {
    const frame = selectField({ label: 'Text frame', test: 'decoration.frame', choices: [] });
    const level = selectField({
        label: 'Heading level',
        test: 'decoration.level',
        choices: LEVELS,
    });
    const which = selectField({ label: 'Which heading', test: 'decoration.which', choices: WHICH });
    const show = selectField({ label: 'Shows', test: 'decoration.show', choices: SHOWS });
    return { frame, level, which, show };
}

type Ask = (field: Marked, action: string, extra?: object) => void;
type Head = ReturnType<typeof headFields>;

/** A button that marks itself when its change is refused. */
function marked(b: HTMLButtonElement, run: (self: Marked) => void) {
    b.addEventListener('click', () => run({ element: b, control: b }));
    return b;
}

/** Add, Remove last and Detach a copy: the page's own list, or its paginate's. */
function listButtons(ask: Ask) {
    const add = marked(button({ label: 'Add', test: 'decoration.add' }), (b) => ask(b, 'add'));
    const remove = marked(button({ label: 'Remove last', test: 'decoration.remove-last' }), (b) =>
        ask(b, 'remove-last'),
    );
    const detach = marked(
        button({
            label: 'Detach a copy',
            test: 'decoration.detach',
            title: 'Copy this artwork into the page where it painted, then remove it from the list: the copy no longer follows the artwork',
        }),
        (b) => ask(b, 'detach'),
    );
    return { add, remove, detach };
}

/** Insert running head and Insert page count, in the chosen artwork frame. */
function fieldButtons(ask: Ask, head: Head, artwork: () => string) {
    const field = (b: Marked, kind: 'running-head' | 'page-count') =>
        ask(b, 'field', {
            field: {
                artwork: artwork(),
                frame: head.frame.control.value,
                field: kind,
                level: Number(head.level.control.value),
                which: head.which.control.value as '' | 'first' | 'last',
                show: head.show.control.value as HeadShow,
            },
        });
    const running = marked(
        button({ label: 'Insert running head', test: 'decoration.insert-running-head' }),
        (b) => field(b, 'running-head'),
    );
    const count = marked(
        button({ label: 'Insert page count', test: 'decoration.insert-page-count' }),
        (b) => field(b, 'page-count'),
    );
    return { running, count };
}

const row = (...items: HTMLElement[]) => {
    const r = make('div', 'properties__actions');
    r.append(...items);
    return r;
};

/** What the chosen artwork allows: which buttons act, and its frames. */
function showChosen(
    next: DecorationFacts,
    chosen: string,
    list: ReturnType<typeof listButtons>,
    fields: ReturnType<typeof fieldButtons>,
    head: Head,
) {
    list.add.disabled = !chosen;
    list.remove.disabled = !next.current?.length;
    list.detach.disabled = !next.designed || !next.current?.includes(chosen);
    const frames = next.frames[chosen] ?? [];
    head.frame.setChoices(frames);
    if (!frames.some((f) => f.value === head.frame.control.value))
        head.frame.control.value = frames[0]?.value ?? '';
    fields.running.disabled = fields.count.disabled = !frames.length;
}

/** What the section offers while the document has no artwork: what one is, and the page's header
 * and footer, each written at once with the caret in it (Insert › Header, Insert › Footer). */
function noArtwork(commit: Commit, error: ReturnType<typeof refusal>) {
    const box = make('div');
    box.dataset.test = 'decoration.none';
    const note = make(
        'p',
        'properties__note',
        'No artwork in this document. An artwork is a design painted on pages, such as a border or a logo: draw one on a page, then make it an artwork in Source. For a running header or footer:',
    );
    const go = (b: HTMLButtonElement, command: string) =>
        marked(b, (self) => commit(self, command, undefined, error));
    box.append(
        note,
        row(
            go(button({ label: 'Header', test: 'decoration.header' }), 'insert.header'),
            go(button({ label: 'Footer', test: 'decoration.footer' }), 'insert.footer'),
        ),
    );
    return box;
}

/** The Decorations section; `show` follows the selected page, `open` brings it into view. Header and
 * Footer commit with `caretCommit`, which leaves the caret they place in the text. */
export function decorationsSection(commit: Commit, caretCommit: Commit) {
    const section: KitSection = panelSection({
        title: 'Decorations',
        test: 'properties.decorations',
    });
    let facts: DecorationFacts | null = null;
    const said = make('p', 'properties__note');
    said.dataset.test = 'decoration.current';
    const line = make('p');
    line.dataset.test = 'decoration.error';
    const error = refusal(line);
    const head = headFields();
    const artwork = selectField({
        label: 'Artwork',
        test: 'decoration.artwork',
        choices: [],
        onChange: () => facts && show(facts),
    });
    const ask: Ask = (field, action, extra = {}) => {
        if (!facts) return;
        const { document, page } = facts;
        const asked = { document, page, artwork: artwork.control.value, action, ...extra };
        commit(field, 'page.decorate', asked, error);
    };
    const list = listButtons(ask);
    const fields = fieldButtons(ask, head, () => artwork.control.value);
    const controls = [
        artwork.element,
        row(list.add, list.remove, list.detach),
        ...[head.frame, head.level, head.which, head.show].map((f) => f.element),
        row(fields.running, fields.count),
    ];
    const none = noArtwork(caretCommit, error);
    section.body.append(said, none, ...controls, line);
    const show = (next: DecorationFacts) =>
        showChosen(next, artwork.control.value, list, fields, head);
    return {
        section,
        show(next: DecorationFacts | null) {
            facts = next;
            section.hidden = !next;
            if (!next) return;
            said.textContent = next.said;
            // A document with no artwork has nothing to add here: it says what would, and offers
            // the header and footer a writer looks for here.
            none.hidden = next.artworks.length > 0;
            for (const control of controls) control.hidden = !none.hidden;
            artwork.setChoices(next.artworks.map((a) => ({ value: a, label: a })));
            if (!next.artworks.includes(artwork.control.value))
                artwork.control.value = next.artworks[0] ?? '';
            show(next);
        },
        /** Page › Decorations…: opened, in view, its artwork choice focused. */
        open() {
            section.expanded = true;
            section.scrollIntoView({ block: 'nearest' });
            artwork.control.focus();
        },
    };
}

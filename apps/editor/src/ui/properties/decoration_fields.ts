// The controls of Properties' Decorations section (page_decorations.ts) in a document that has an
// artwork: the artwork, added at the end of the page's list, the last taken off, or a copy detached
// into a page you designed; and a running head or the page count written at the end of its text
// frame, read-only on the page. A part of its own, loaded when the document shown has an artwork.
import { say } from '../../messages/say';
import { button } from '../kit/button';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { selectField } from '../kit/select_field';
import type { HeadShow } from '../../protocol';
import { buttonRow, type Commit, marked, type Marked, type Refusal } from './field_commit';
import type { DecorationFacts } from './page_decorations';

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

/** What the chosen artwork allows: which buttons act, and its frames. */
function showChosen(
    next: DecorationFacts,
    chosen: string,
    list: ReturnType<typeof listButtons>,
    fields: ReturnType<typeof fieldButtons>,
    head: Head,
) {
    list.add.setDisabled(chosen ? '' : say('publishing.choose-artwork'));
    const listed = next.current ? 'publishing.decorations-none' : 'publishing.decorations-by-page';
    list.remove.setDisabled(next.current?.length ? '' : say(listed));
    list.detach.setDisabled(
        !next.designed
            ? say('publishing.detach-designed')
            : next.current?.includes(chosen)
              ? ''
              : say('properties.artwork-not-here'),
    );
    const frames = next.frames[chosen] ?? [];
    head.frame.setChoices(frames);
    if (!frames.some((f) => f.value === head.frame.control.value))
        head.frame.control.value = frames[0]?.value ?? '';
    const why = frames.length ? '' : say('properties.artwork-no-frame');
    fields.running.setDisabled(why);
    fields.count.setDisabled(why);
}

/** The controls, put after `before`, each refusal on the section's line. */
export function decorationFields(commit: Commit, error: Refusal, before: HTMLElement) {
    let facts: DecorationFacts | null = null;
    const head = headFields();
    const allow = () => facts && showChosen(facts, artwork.control.value, list, fields, head);
    const artwork = selectField({
        label: 'Artwork',
        test: 'decoration.artwork',
        choices: [],
        onChange: allow,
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
        buttonRow(list.add, list.remove, list.detach),
        ...[head.frame, head.level, head.which, head.show].map((f) => f.element),
        buttonRow(fields.running, fields.count),
    ];
    before.after(...controls);
    return {
        show(next: DecorationFacts) {
            facts = next;
            for (const control of controls) control.hidden = !next.artworks.length;
            artwork.setChoices(next.artworks.map((a) => ({ value: a, label: a })));
            if (!next.artworks.includes(artwork.control.value))
                artwork.control.value = next.artworks[0] ?? '';
            allow();
        },
        focus: () => artwork.control.focus(),
    };
}

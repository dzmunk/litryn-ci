// Shared values and expressions in Properties for text (LANGUAGE §5, PUBLISHING "Shared values"):
// a field whose value, as the paragraph, a scope round it, its style or its list writes it, reads a
// `\let` value or computes shows a link glyph naming what it reads, and shows the value it gives.
// The glyph's menu offers Replace with Fixed Value (that value written where the expression is, one
// Undo step) and Show in Source. Committing a field that reads a value writes nothing at once: the
// field shows its value again and a menu at the field asks whether to Change for All Readers
// (the value's own definition, for a field that is the value's name alone) or Use Fixed Value
// (the typed value written where the field is written now, the others reading the value still).
import sharedLinksCss from './shared_links.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { refusal, say } from '../../messages/say';
import { make, setAttribute, setHidden } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import { contextMenu, type MenuItem } from '../kit/menu';
import { tooltip } from '../kit/tooltip';
import { readsValues } from '../../edits/value_reads';
import type { EditorState } from '../../state/slices';
import type { UiContext } from '../shell/context';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(sharedLinksCss);

/** The values a field's written value reads: their names, and whether it is one name alone. */
export interface Link {
    values: readonly string[];
    whole: boolean;
}

/** Each field's link by its name, from its value as written; none for a field reading none. */
export function linksOf(state: EditorState, written: Readonly<Record<string, string>>) {
    const read = state.model.publishing;
    const values = (read?.key.document === state.session.document && read.graph.values) || [];
    const ids = new Set(values.map((v) => v.id));
    const links: Record<string, Link> = {};
    if (!ids.size) return links;
    for (const [field, text] of Object.entries(written)) {
        const names = readsValues(text, ids);
        if (names.length)
            links[field] = { values: names, whole: names.length === 1 && text.trim() === names[0] };
    }
    return links;
}

/** A field written as an expression: as written, the byte where it starts in the source, the
 * value it gives, as a fixed value writes it, and its UTF-16 range in the source. The places
 * are those of the revision the panel read it at, and of no other (`expressionAt`). */
export interface Computed {
    written: string;
    start: number;
    value: string;
    from: number;
    to: number;
}

/** A panel's fields: the revision it read them at, and those written as expressions. */
type Panel = (state: EditorState) =>
    | {
          kind: 'ready';
          facts: { revision: string; computed: Readonly<Record<string, Computed>> };
      }
    | { kind: 'note' };

/** What gives field `name`'s expression as `panel` reads it at a revision, once it has: the last
 * reading stands until the next one comes, its places another revision's. Null where the field is
 * no expression there; refused where the panel shows no fields any more. */
export const expressionAt =
    (ui: UiContext, panel: Panel, name: string) => async (revision: string) => {
        let late: ReturnType<typeof setTimeout> | undefined,
            stop = () => {};
        try {
            return await new Promise<Computed | null>((resolve, reject) => {
                late = setTimeout(() => reject(refusal('editor.still-updating')), 10000);
                stop = ui.store.watch(panel, (shown) => {
                    if (shown.kind === 'note') reject(refusal('editor.changed-meanwhile'));
                    else if (BigInt(shown.facts.revision) >= BigInt(revision))
                        resolve(shown.facts.computed[name] ?? null);
                });
            });
        } finally {
            clearTimeout(late);
            stop();
        }
    };

/** What committing a linked field may do with the typed value, and what its glyph offers. */
interface LinkChoices {
    /** Write it as the value's definition, for every reader. */
    all(typed: string, value: string): void;
    /** Write it where the field is written now, as a fixed value. */
    fixed(typed: string): void;
    /** Write the value the expression gives in its place. */
    replace(): void;
    /** Select the expression in Source. */
    source(): void;
}

export type LinkMark = ReturnType<typeof linkMark>;

/** What a glyph says of its field: the values it reads, else the expression it is. */
function described(link: Link | null, computed: Computed | null) {
    if (link) return `Reads the shared value ${link.values.join(', ')}`;
    return computed ? `Written as ${computed.written}` : '';
}

/** What a glyph's menu holds: what the field reads and is, then what a commit asks with the typed
 * value, else what the expression offers. */
function menuItems(
    link: Link | null,
    computed: Computed | null,
    typed: string | null,
    choices: LinkChoices,
): (MenuItem | 'separator')[] {
    const said = (label: string) => ({ label, disabled: true, onSelect() {} });
    const asked: MenuItem[] = [
        {
            label: 'Change for All Readers',
            test: 'properties.link-all',
            disabled: !link?.whole,
            reason: say('properties.link-computed'),
            onSelect: () => choices.all(typed ?? '', link!.values[0]!),
        },
        {
            label: 'Use Fixed Value',
            test: 'properties.link-fixed',
            onSelect: () => choices.fixed(typed ?? ''),
        },
    ];
    const offered: MenuItem[] = [
        {
            label: computed
                ? `Replace with Fixed Value (${computed.value})`
                : 'Replace with Fixed Value',
            test: 'properties.link-replace',
            disabled: !computed,
            reason: say('properties.no-fixed-value'),
            onSelect: () => choices.replace(),
        },
        {
            label: 'Show in Source',
            test: 'properties.link-source',
            disabled: !computed,
            reason: say('properties.no-fixed-value'),
            onSelect: () => choices.source(),
        },
    ];
    return [
        ...(link ? [said(`Reads ${link.values.join(', ')}`)] : []),
        ...(computed ? [said(`Written as ${computed.written}`)] : []),
        'separator',
        ...(typed === null ? offered : asked),
    ];
}

/** A field's link glyph, hidden while the field reads no value and computes nothing, and the menu
 * it offers and asks with. */
export function linkMark(name: string, label: string, choices: LinkChoices) {
    const mark = make('span', 'shared-links');
    mark.dataset.test = 'properties.link';
    mark.dataset.testKey = name;
    mark.tabIndex = 0;
    mark.setAttribute('role', 'button');
    prependIcon(mark, 'link');
    tooltip(mark, '');
    let link: Link | null = null,
        computed: Computed | null = null,
        typed: string | null = null;
    const menu = contextMenu(
        mark,
        `${label}: how it is written`,
        () => menuItems(link, computed, typed, choices),
        { test: 'properties.link-menu' },
    );
    // The glyph itself offers the expression's choices; a commit asks with the typed value.
    const offer = () => {
        typed = null;
    };
    mark.addEventListener('contextmenu', offer, { capture: true });
    mark.addEventListener('keydown', offer, { capture: true });
    mark.addEventListener('click', () => {
        offer();
        const r = mark.getBoundingClientRect();
        menu.open(r.left, r.bottom);
    });
    return {
        element: mark,
        link: () => link,
        set(next: Link | undefined, expression?: Computed) {
            link = next ?? null;
            computed = expression ?? null;
            const said = described(link, computed);
            setHidden(mark, !link && !computed);
            setAttribute(mark, 'data-tooltip', said);
            setAttribute(mark, 'aria-label', `${label}: ${said}`);
        },
        /** Asks, at `field`, what the typed value changes: once the key that committed it is
         * done, so the Enter that committed is not taken as a choice in the menu. */
        ask(field: HTMLElement, value: string) {
            typed = value;
            setTimeout(() => {
                const r = field.getBoundingClientRect();
                menu.open(r.left, r.bottom);
            });
        },
    };
}

// What a reference can name (LANGUAGE §8 "References", §12 "Page references"): every element the
// engine's index lists as a target (headings, figures, tables and equations, which take an id when
// they have none, and any other element with an id), then the pages, frames, stories and
// paginates with an id, whose references read their page. What the Reference dialog lists and
// what a reference at the caret writes.
// Explicit extensions: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
import { checkRange, label } from './vocabulary_source.ts';

/** What a reference shows (LANGUAGE §8): the label, its number, the title, both label and title,
 * or the page. */
export type Shown = 'label' | 'number' | 'title' | 'label-title' | 'page';

/** A target as the engine's outline lists it (`targets`). */
export interface IndexedTarget {
    kind: string;
    label: string;
    number: string;
    title: string;
    generated: boolean;
    source?: [number, number];
    sourceFile?: string;
}

/** The ids of the document's pages, frames, stories and paginates, as the graph holds them. */
interface PlacedIds {
    pages: readonly { id: string }[];
    frames: readonly { id: string; generated: boolean }[];
    stories: readonly { id: string }[];
    flows: readonly { id: string }[];
}

export interface ReferenceTarget {
    kind: string;
    /** Its id, or '' when the reference writes one on it first. */
    label: string;
    number: string;
    title: string;
    /** Its call's source range, where an id is written when it has none. */
    source: readonly [number, number] | null;
    /** What a reference to it may show, the first the default. */
    shows: readonly Shown[];
}

/** The elements a reference writes an id on when they have none. */
const NAMEABLE = new Set(['heading', 'figure', 'table', 'equation']);

/** What a reference to a kind may show: a title only where the kind has one, a placed element
 * only its page. */
function showsOf(kind: string, title: string): Shown[] {
    if (kind === 'page' || kind === 'frame' || kind === 'story' || kind === 'paginate')
        return ['page'];
    return title
        ? ['label', 'number', 'title', 'label-title', 'page']
        : ['label', 'number', 'page'];
}

/** Every target a reference at the caret can name: the index's in reading order, then the placed
 * elements by kind. One with no id is listed when an id can be written on it in this file. */
export function referenceTargets(
    indexed: readonly IndexedTarget[],
    placed: PlacedIds | null,
): ReferenceTarget[] {
    const out: ReferenceTarget[] = [];
    for (const t of indexed) {
        const named = label.test(t.label);
        const writable = NAMEABLE.has(t.kind) && !t.generated && !t.sourceFile && !!t.source;
        if (!named && !writable) continue;
        out.push({
            kind: t.kind,
            label: named ? t.label : '',
            number: t.number,
            title: t.title,
            source: t.source ?? null,
            shows: showsOf(t.kind, t.title),
        });
    }
    if (!placed) return out;
    const add = (kind: string, ids: readonly { id: string }[]) => {
        for (const { id } of ids)
            if (label.test(id) && !out.some((t) => t.label === id))
                out.push({ kind, label: id, number: '', title: '', source: null, shows: ['page'] });
    };
    add('page', placed.pages);
    add(
        'frame',
        placed.frames.filter((f) => !f.generated),
    );
    add('story', placed.stories);
    add('paginate', placed.flows);
    return out;
}

/** `\\ref(id)`, with what it shows when that is not the label. */
const refText = (id: string, shown: Shown) =>
    shown === 'label' ? `\\ref(${id})` : `\\ref(${id}, show: ${shown})`;

/** A generated reference at the caret; the number or title stays read-only output. `show: page`
 * reads the page its target was set on, settled after layout (LANGUAGE §12). */
export function referenceChanges(
    source: string,
    from: number,
    to: number,
    target: string,
    shown: Shown = 'label',
) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('outline.reference-caret');
    if (!label.test(target)) throw refusal('edits.reference-id');
    return [{ from, to, insert: refText(target, shown) }];
}

/** A reference at the caret to a heading, figure, table or equation, writing an id on that target
 * first when it has none (LANGUAGE §3: an id serves only references, so the editor writes one on
 * demand): `\\heading{Methods}` becomes `\\heading(methods){Methods}`, a call with options takes
 * it as their subject. `call` is the target's source range, `label` its id or empty, `title` what
 * names the new id (an equation's kind when it has none), `taken` every id the document already
 * uses. One change list, so one Undo step; the caret must stand outside the target. */
export function targetReferenceChanges(
    source: string,
    caret: number,
    call: readonly [number, number],
    label: string,
    title: string,
    taken: ReadonlySet<string>,
    shown: Shown = 'label',
) {
    checkRange(source, caret, caret);
    if (caret > call[0] && caret < call[1]) throw refusal('edits.reference-outside');
    if (label) return referenceChanges(source, caret, caret, label, shown);
    const head = /^\\(heading|figure|table|equation)(?=[({])/.exec(source.slice(call[0], call[1]));
    if (!head) throw refusal('edits.target-no-id');
    const base =
        title
            .normalize('NFKD')
            .toLowerCase()
            .replace(/[^a-z0-9]+/g, '-')
            .replace(/^-+|-+$/g, '')
            .replace(/^[0-9-]+/, '')
            .slice(0, 40)
            .replace(/-+$/, '') || head[1];
    let id = base;
    // A word an option admits (none, auto, true, false) is no id.
    const reserved = ['none', 'auto', 'true', 'false'];
    for (let n = 2; taken.has(id) || reserved.includes(id) || !labelFree(source, id); n++)
        id = `${base}-${n}`;
    const at = call[0] + head[0].length;
    const named =
        source[at] === '('
            ? { from: at + 1, to: at + 1, insert: `${id}, ` }
            : { from: at, to: at, insert: `(${id})` };
    const reference = { from: caret, to: caret, insert: refText(id, shown) };
    return caret < at ? [reference, named] : [named, reference];
}

/** Whether no command, option or value in source already spells `id` as a whole name. */
function labelFree(source: string, id: string) {
    return !new RegExp(`(?<![A-Za-z0-9-])${id}(?![A-Za-z0-9-])`).test(source);
}

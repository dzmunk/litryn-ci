// What a reference can name (LANGUAGE §8 "References", §12 "Page references"): every element the
// engine's index lists as a target (headings, figures, tables and equations, which take an id when
// they have none, and any other element with an id), then the pages, frames, stories and
// paginates with an id, whose references read their page. What the Reference dialog lists and
// what a reference at the caret writes.
import type { ReferenceShow } from '../protocol';
import { plainName } from './names';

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
    shows: readonly ReferenceShow[];
}

/** The elements a reference writes an id on when they have none. */
const NAMEABLE = new Set(['heading', 'figure', 'table', 'equation']);

/** What a reference to a kind may show: a title only where the kind has one, a placed element
 * only its page. */
function showsOf(kind: string, title: string): ReferenceShow[] {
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
        const parts = t.label.split('.');
        const named =
            (parts.length === 1 || (t.generated && parts.length === 2)) &&
            parts.every((name) => plainName.test(name));
        const writable =
            !t.label && NAMEABLE.has(t.kind) && !t.generated && !t.sourceFile && !!t.source;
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
            if (plainName.test(id) && !out.some((t) => t.label === id))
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

/* Only a suggestion, made from the displayed title. The session finds the
 * actual target and gives it an unused name in the same edit as the reference. */
export function referenceTo(
    target: Pick<ReferenceTarget, 'source' | 'kind' | 'title' | 'number' | 'label'>,
    show: ReferenceShow = 'label',
) {
    const title = target.title || `${target.kind} ${target.number}`;
    const name =
        target.label ||
        title
            .normalize('NFKD')
            .replace(/\p{Mark}+/gu, '')
            .toLowerCase()
            .replace(/[^a-z0-9]+/g, '-')
            .replace(/^-+|-+$/g, '')
            .replace(/^[0-9-]+/, '')
            .slice(0, 40)
            .replace(/-+$/, '') ||
        target.kind;
    return {
        kind: 'reference' as const,
        call: target.label ? null : target.source,
        name,
        show,
    };
}

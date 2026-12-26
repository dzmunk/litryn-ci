// How text wraps the object chosen (LANGUAGE §5 "Text wrap"), alike for one on a page, a decoration
// and one written in text: what its controls show (Properties, the toolbar, the menus), the command
// a change of it runs, and the menus' own command for each choice. A value equal to its default
// takes its option out.
import { generatedList, shownTextObjects, textObjectKey } from '../core/text_objects';
import { wrapNode } from '../edits/object_change';
import { readGap, WRAP_CHOICES, type WrapGap } from '../edits/text_wrap';
import { say } from '../messages/say';
import type { PublishingState, WrapEdge, WrapKind } from '../protocol';
import { loadPart } from '../state/code_parts';
import type { EditorState, ModelKey, ObjectSubject, Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

export interface TextWrap {
    /** An object on a page or a decoration, under the reading it was chosen on; or one in text. */
    owner: { subject: ObjectSubject; at: ModelKey } | { key: string; document: string };
    kind: string;
    side: string;
    gap: WrapGap;
    /** Whether its gap's sides are the spine's and the outer one, as on facing pages. */
    facing: boolean;
    /** Why no text can wrap it, '' where it can. */
    off: string;
    /** Why text cannot follow its shape, '' where it can. */
    boxed: string;
}

/** Whether `gap` names the spine's side and the outer one, or the document's pages have them. */
const facing = (gap: WrapGap, graph: PublishingState | undefined) =>
    typeof gap === 'object' && ('left' in gap || 'right' in gap)
        ? false
        : (typeof gap === 'object' && ('inside' in gap || 'outside' in gap)) ||
          !!graph?.pages.some((page) => page.side);

function onPage(state: EditorState, subject: ObjectSubject): TextWrap | null {
    const read = state.model.publishing;
    if (
        !read ||
        read.graph.outcome !== 0 ||
        read.key.document !== state.session.document ||
        read.key.publication !== subject.publication
    )
        return null;
    const values = wrapNode(read.graph, subject.key, subject.decoration)?.values;
    if (!values) return null;
    const gap = readGap(values.wrapGap);
    return {
        owner: { subject, at: read.key },
        kind: values.wrap,
        side: values.wrapSide,
        gap,
        facing: facing(gap, read.graph),
        off: '',
        boxed: values.wrapOutline ? '' : say('publishing.wrap-boxed'),
    };
}

function inText(state: EditorState, key: string): TextWrap | null {
    const o = shownTextObjects(state)?.find((each) => textObjectKey(each) === key);
    if (!o || generatedList(o)) return null;
    const written: Partial<Record<string, string>> = Object.fromEntries(
        o.options.map(([name, value]) => [name, value ?? '']),
    );
    const gap = readGap(written['wrap-gap'] ?? '');
    return {
        owner: { key, document: state.model.textObjects!.key.document },
        kind: written.wrap ?? 'none',
        side: written['wrap-side'] ?? 'both',
        gap,
        facing: facing(gap, state.model.publishing?.graph),
        off:
            o.command === 'figure'
                ? say('publishing.wrap-figure')
                : (written.anchor ?? 'inline') === 'inline'
                  ? say('publishing.wrap-in-line')
                  : '',
        boxed: say('publishing.wrap-boxed-in-text'),
    };
}

/** The wrap of the object chosen; null where it takes none, or its reading is on its way. */
export function textWrap(state: EditorState): TextWrap | null {
    const { subject } = state.selection;
    return subject.kind === 'in-text'
        ? inText(state, subject.key)
        : subject.kind === 'object'
          ? onPage(state, subject)
          : null;
}

/** The chosen object as what shows its wrap reads it: its wrap; which object it is, '' for none;
 * and whether the reading its facts come from is still on its way, across which what was read last
 * stands. */
export function wrapReading(state: EditorState) {
    const { selection, session, publication, model } = state;
    const { subject } = selection;
    const at = model.publishing?.key;
    const object =
        subject.kind === 'object'
            ? `${subject.key} ${subject.decoration ?? ''}`
            : subject.kind === 'in-text'
              ? subject.key
              : '';
    return {
        wrap: textWrap(state),
        object: object && `${session.document} ${subject.kind} ${object}`,
        waiting:
            subject.kind === 'in-text'
                ? !shownTextObjects(state)
                : subject.kind === 'object' &&
                  (at?.document !== session.document ||
                      at.revision !== session.revision ||
                      at.publication !== subject.publication ||
                      at.publication !== publication.id),
    };
}

/** Why `kind` cannot be chosen for the object, '' where it can. */
export const wrapRefused = ({ off, boxed }: Pick<TextWrap, 'off' | 'boxed'>, kind: WrapKind) =>
    off || (kind === 'outline' ? boxed : '');

export type WrapField = 'wrap' | 'wrap-side' | 'wrap-gap';

/** The command that gives the wrap's object `value`, and what it takes; `edge`, that one of its
 * gap. */
export const wrapChange = (
    { owner }: TextWrap,
    field: WrapField,
    value: string,
    edge?: WrapEdge,
) =>
    'subject' in owner
        ? ({
              command: 'object.wrap',
              arg: { ...owner, field, value: value || null, edge },
          } as const)
        : ({
              command: 'object.set-in-text',
              arg: { ...owner, name: edge ? `${field}.${edge}` : field, value },
          } as const);

async function choose(context: CommandContext, kind: WrapKind): Promise<Outcome> {
    const wrap = textWrap(context.state());
    if (!wrap) return refused(say('commands.select-wrapped'));
    if (wrap.kind === kind) return { kind: 'ok' };
    const { command, arg } = wrapChange(wrap, 'wrap', kind);
    const result =
        command === 'object.wrap'
            ? await (await loadPart(() => import('./object_property_runs'))).setTree('wrap')(
                  context,
                  arg,
              )
            : await (await loadPart(() => import('./text_object_choice'))).setInText(context, arg);
    if (result.kind === 'refused') context.notify(result.reason);
    return result;
}

/** What the items have alike: disabled, each says why under its label once an object is chosen
 * that takes a wrap, or would standing elsewhere. */
const item = {
    scope: 'application',
    shows: false,
    says: (state: EditorState) => !!textWrap(state),
} as const;

const choice = (value: WrapKind, hook: { menuTest: string }): CommandSpec => ({
    ...item,
    ...hook,
    id: hook.menuTest,
    label: WRAP_CHOICES.find((each) => each.value === value)!.label,
    enabled(state) {
        const wrap = textWrap(state);
        return wrap ? wrapRefused(wrap, value) || true : say('commands.select-wrapped');
    },
    checked: (state) => textWrap(state)?.kind === value,
    run: (context) => choose(context, value),
});

/** Text wrap in the Object menu and a right click's, which opens its choices beside it. */
export const textWrapSpecs: readonly CommandSpec[] = [
    {
        ...item,
        id: 'object-menu.wrap',
        menuTest: 'object-menu.wrap',
        label: 'Text wrap',
        enabled(state) {
            const wrap = textWrap(state);
            return wrap ? wrap.off || true : say('commands.select-wrapped');
        },
    },
    choice('none', { menuTest: 'object-menu.wrap-none' }),
    choice('bounds', { menuTest: 'object-menu.wrap-bounds' }),
    choice('outline', { menuTest: 'object-menu.wrap-outline' }),
    choice('jump', { menuTest: 'object-menu.wrap-jump' }),
    choice('jump-column', { menuTest: 'object-menu.wrap-jump-column' }),
];

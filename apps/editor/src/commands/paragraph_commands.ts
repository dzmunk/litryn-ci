// The caret's paragraph (LANGUAGE §6, TEXT_COMPOSITION "Source scopes and checked edits"):
// Properties for text sets one field on the paragraph the page's caret is in (a composition field,
// a text property, a paragraph field or a box option), or an option of the list round it on that
// list; resets one to what the paragraph would otherwise take, gives the paragraph a named style or
// removes the one it takes itself; the style bar moves every field the paragraph writes itself into
// its style or into a new style it then takes, or removes them all. Each is one checked edit and
// one Undo step. The paragraph is the one the page holds when the command runs, once typed input
// has landed, and its settings are read there first.
import type {
    CompositionField,
    CompositionState,
    CounterField,
    PublishingChange,
} from '../protocol';
import type { Outcome } from '../state/slices';
import { say, shown } from '../messages/say';
import { compositionValue } from '../edits/typography_units';
import { paragraphAmounts } from '../edits/protrusion_amounts';
import { LIST_FIELDS, type ListField, listSpelling } from '../edits/list_change';
import { loadPart } from '../state/code_parts';
import { rangeOrder, settled } from './composition_commands';
import { refused } from './property_commands';
import { ChangeRefused } from '../core/session_publishing';
import type { CommandContext, CommandSpec } from './registry';

/** A field as Properties commits it, with the document it was shown for. */
type ParagraphSetting = { field: string; value: string; document: string };
type ParagraphReset = { field: string; document: string };
type ParagraphStyle = { style: string; document: string };
/** The document a whole-paragraph action was offered for. */
type ParagraphAction = { document: string };

const FIELDS = new Set([
    'align',
    'direction',
    'hyphenate',
    'word-spacing.min',
    'word-spacing.desired',
    'word-spacing.max',
    'letter-spacing.min',
    'letter-spacing.desired',
    'letter-spacing.max',
    'glyph-scaling.min',
    'glyph-scaling.max',
    'protrusion',
    'protrusion-amounts',
    'scoring.line-penalty',
    'scoring.auto-hyphen-penalty',
]);

/** The paragraph the caret is in, on the page or in Source (the page's target Source's caret
 * maps to), with its settings, or why there is none to write. */
async function caretParagraph(
    context: CommandContext,
    document: string,
    many: boolean,
): Promise<{ target: string[]; state: CompositionState } | string> {
    const blocked = await settled(context, document);
    if (blocked) return blocked;
    const { services } = context;
    const selection = services.input.selectionCommand();
    if (!selection) return say('text.no-caret');
    const state = await services.queries.paragraph();
    // Source's caret writes the page's target its reading mapped it to.
    const place = selection.visual ? selection.target : services.queries.paragraphPlace();
    if (!state || !place) return say('paragraph.unread');
    if (state.paragraphs !== 1 && !many) return say('paragraph.select-one');
    return { target: [...place], state };
}

/** The change `make` builds for the caret's paragraph, made at the current revision; `check`
 * may refuse it against the paragraph's settings first. */
async function write(
    context: CommandContext,
    document: string,
    make: (target: string[]) => PublishingChange,
    check: (state: CompositionState) => string | null = () => null,
    reason?: string,
    many = false,
): Promise<Outcome> {
    try {
        const at = await caretParagraph(context, document, many);
        if (typeof at === 'string') return refused(at);
        const reason = check(at.state);
        if (reason) return refused(reason);
        const { session } = context.services;
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        await session.changePublishing(make(at.target), live.document, live.revision);
        return { kind: 'ok' };
    } catch (error) {
        return refused(error instanceof ChangeRefused && reason ? reason : shown(error));
    }
}

/** As write, on every paragraph the selection touches (EDITING "Properties over a selection"). */
const writeEach = (
    context: CommandContext,
    document: string,
    make: (target: string[]) => PublishingChange,
    check?: (state: CompositionState) => string | null,
) => write(context, document, make, check, undefined, true);

/** A text property, paragraph field or box option set or removed on the caret's paragraph. */
async function ownField(context: CommandContext, arg: unknown, reset: boolean) {
    const { field, value, document } = arg as ParagraphSetting;
    // The text properties panel already uses these checks. Keep them out of the first view.
    const { paragraphSetting } = await loadPart(() => import('../edits/paragraph_change'));
    // The shared values the document declares: a field typed as one's name reads it.
    const read = context.state().model.publishing;
    const values = new Set(
        read?.key.document === document ? read.graph.values.map((v) => v.id) : [],
    );
    const set = paragraphSetting(field, reset, value, values);
    if (typeof set === 'string') return refused(set);
    // A text property on selected text is its \format.
    return writeEach(context, document, (target) => ({
        kind: 'paragraph-fields',
        target,
        action: 'set',
        ...set,
    }));
}

/** The list option a field names, `list.marker`, or null for any other field. */
const listField = (field: string) =>
    LIST_FIELDS.find((f) => `list.${f.name}` === field)?.name ?? null;

/** An option of the list round the caret's paragraph set, or removed (`reset`), on the list. */
function listOption(context: CommandContext, arg: unknown, name: ListField, reset: boolean) {
    const { value, document } = arg as ParagraphSetting;
    const spelled = reset ? { value: '' } : listSpelling(name, value ?? '');
    if (typeof spelled === 'string') return refused(spelled);
    return write(context, document, (target) => ({
        kind: 'paragraph-fields',
        target,
        action: 'set',
        list: { field: name, value: spelled.value },
    }));
}

const NUMBERINGS = /^(?:arabic|roman|upper-roman|alpha|upper-alpha|symbols|none)$/;
/** A style's name, a library's as `library.name` (LANGUAGE §6). */
const STYLE_NAME = /^[A-Za-z][A-Za-z0-9_-]*(?:\.[A-Za-z][A-Za-z0-9_-]*)*$/;

/** An option of the numbered element round the caret's paragraph (`counted.numbering`): its
 * kind's, written into the kind's `for:` style, or its own, written on it; '' removes it. */
function countedOption(context: CommandContext, arg: unknown, reset: boolean) {
    const { field, value, document } = arg as ParagraphSetting;
    const counted = context.state().model.paragraph?.counted;
    if (!counted) return refused(say('paragraph.unread'));
    const typed = reset ? '' : (value ?? '').trim();
    const name = field.slice('counted.'.length);
    if (name === 'own-numbering' || name === 'start' || name === 'style') {
        const spelled =
            name === 'start'
                ? !typed || /^[1-9][0-9]{0,8}$/.test(typed)
                    ? { value: typed }
                    : say('edits.start-number')
                : name === 'style'
                  ? !typed || STYLE_NAME.test(typed)
                      ? { value: typed }
                      : say('edits.element-style')
                  : listSpelling('numbering', typed);
        if (typeof spelled === 'string') return refused(spelled);
        const field = name === 'own-numbering' ? 'numbering' : name;
        return write(context, document, (target) => ({
            kind: 'paragraph-fields',
            target,
            action: 'set',
            counted: { field, value: spelled.value },
        }));
    }
    if (
        name === 'numbering' &&
        typed &&
        !NUMBERINGS.test(typed) &&
        !/\{n(?::[iIaA*])?\}/.test(typed)
    )
        return refused(say('edits.numbering-choice', { n: '{n}' }));
    if ((name === 'mark-style' || name === 'label-style') && typed && !STYLE_NAME.test(typed))
        return refused(say('edits.style-name'));
    // A caption's separator is its text as typed, spaces kept (LANGUAGE §8).
    const separator = reset ? '' : (value ?? '');
    if (
        name === 'label-separator' &&
        (new TextEncoder().encode(separator).length > 15 || /[\u0000-\u001f\u007f]/.test(separator))
    )
        return refused(say('edits.label-separator'));
    return write(context, document, (target) => ({
        kind: 'paragraph-fields',
        target,
        action: 'set',
        countedKind: {
            field: name as CounterField,
            value: name === 'label-separator' ? separator : typed,
        },
    }));
}

export function setParagraph(context: CommandContext, arg: unknown): Promise<Outcome> | Outcome {
    const { field, value: typed, document } = arg as ParagraphSetting;
    if (field.startsWith('counted.')) return countedOption(context, arg, false);
    const list = listField(field);
    if (list) return listOption(context, arg, list, false);
    if (field === 'protrusion-amounts') {
        const make = paragraphAmounts(typed);
        return typeof make === 'string' ? refused(make) : writeEach(context, document, make);
    }
    if (!FIELDS.has(field)) return ownField(context, arg, false);
    const checked = compositionValue(field, typed);
    if (typeof checked === 'string') return refused(checked);
    const { value } = checked;
    return writeEach(
        context,
        document,
        (target) => ({
            kind: 'paragraph-composition',
            target,
            field: field as CompositionField,
            inherit: false,
            value,
        }),
        (state) => rangeOrder(state, field, String(value)),
    );
}

function resetParagraph(context: CommandContext, arg: unknown): Promise<Outcome> | Outcome {
    const { field, document } = arg as ParagraphReset;
    if (field.startsWith('counted.')) return countedOption(context, arg, true);
    const list = listField(field);
    if (list) return listOption(context, arg, list, true);
    if (!FIELDS.has(field)) return ownField(context, arg, true);
    return writeEach(context, document, (target) => ({
        kind: 'paragraph-composition',
        target,
        field: field as CompositionField,
        inherit: true,
    }));
}

function styleParagraph(context: CommandContext, arg: unknown): Promise<Outcome> | Outcome {
    const { style, document } = arg as ParagraphStyle;
    if (style)
        return writeEach(context, document, (target) => ({
            kind: 'paragraph-style',
            style,
            target,
        }));
    // None removes the style each paragraph's own scope names; one taken from round it stays.
    // Refused before the session only where no paragraph selected names one.
    return write(
        context,
        document,
        (target) => ({ kind: 'paragraph-fields', target, action: 'remove-style' }),
        (state) => (!state.styleMixed && !state.style ? say('paragraph.no-style') : null),
        say('paragraph.style-round-it'),
        true,
    );
}

/** Every field the caret's paragraph writes itself: removed (`clear`, from every paragraph
 * selected), or moved into its style or into a new style named `style`, which it then takes. */
function ownFields(action: 'clear' | 'update-style' | 'new-style') {
    return (context: CommandContext, arg: unknown): Promise<Outcome> | Outcome => {
        const { document, style } = (arg ?? {}) as ParagraphAction & { style?: string };
        if (action === 'new-style' && !/^[A-Za-z_][A-Za-z0-9_-]*$/.test(style ?? ''))
            return refused(say('styles.name-format'));
        return write(
            context,
            document,
            (target) =>
                action === 'new-style'
                    ? { kind: 'paragraph-fields', target, action, style: style! }
                    : { kind: 'paragraph-fields', target, action },
            (state) =>
                action === 'update-style' && (state.styleMixed || !state.style)
                    ? say('paragraph.no-own-style')
                    : null,
            undefined,
            action === 'clear',
        );
    };
}

/** A shared value's definition changed for every reader (LANGUAGE §5): Properties' Change for
 * All Readers on a field that reads it. */
async function setValue(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { value, expression, document } = arg as {
        value: string;
        expression: string;
        document: string;
    };
    if (!expression.trim()) return refused(say('paragraph.value-definition'));
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const { session } = context.services;
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        await session.changePublishing(
            { kind: 'value-set', value, expression: expression.trim() },
            live.document,
            live.revision,
        );
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** A field written as an expression takes the value it gives, written where the expression is:
 * one Undo step (Properties' Replace with Fixed Value). */
async function fixValue(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { start, document } = arg as { start: number; document: string };
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const { session } = context.services;
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        await session.changePublishing(
            { kind: 'value-fix', starts: [start] },
            live.document,
            live.revision,
        );
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** A field's expression selected in the source pane (its UTF-16 range). */
async function showValueSource(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { from, to, document } = arg as { from: number; to: number; document: string };
    const { services } = context;
    if (services.session.current?.document !== document) return refused(say('input.retype'));
    services.showSource('source');
    services.source.show(from, to);
    services.usePane('source');
    services.source.focus();
    return { kind: 'ok' };
}

/** A setting of the paragraph or its text: the view stays where the person looks. */
const setting = (id: string, label: string, run: CommandSpec['run']): CommandSpec => ({
    id,
    label,
    scope: 'application',
    shows: false,
    run,
});

export const paragraphSpecs: readonly CommandSpec[] = [
    setting('paragraph.set', 'Set Paragraph Setting', setParagraph),
    setting('paragraph.reset', 'Reset to Style Value', resetParagraph),
    setting('paragraph.set-style', 'Set Paragraph Style', styleParagraph),
    setting('paragraph.box', 'Show or Hide Paragraph Box', (context, arg) => {
        const { document, on } = arg as { document: string; on: boolean };
        return write(context, document, (target) => ({
            kind: 'paragraph-fields',
            action: on ? 'box-on' : 'box-off',
            target,
        }));
    }),
    {
        id: 'paragraph.update-style',
        label: 'Update Style from Selection',
        scope: 'application',
        shows: false,
        run: ownFields('update-style'),
    },
    {
        id: 'paragraph.clear-overrides',
        label: 'Clear Overrides',
        scope: 'application',
        shows: false,
        run: ownFields('clear'),
    },
    {
        id: 'paragraph.new-style',
        label: 'New Style from Selection',
        scope: 'application',
        shows: false,
        run: ownFields('new-style'),
    },
    setting('value.set', 'Change Shared Value for All Readers', setValue),
    setting('value.fix', 'Replace with Fixed Value', fixValue),
    setting('value.show-source', 'Show Expression in Source', showValueSource),
    {
        id: 'paragraph.new-style-dialog',
        label: 'New Style from Selection…',
        scope: 'application',
        shows: false,
        run: ({ events }) => void events.emit('open-dialog', 'new-style-from-selection'),
    },
];

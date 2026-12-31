// The caret's paragraph (LANGUAGE §6, TEXT_COMPOSITION "Source scopes and checked edits"):
// Properties for text sets one field on the paragraph the page's caret is in (a composition field,
// a text property, a paragraph field or a box option), or an option of the list round it on that
// list; resets one to what the paragraph would otherwise take, gives the paragraph a named style or
// removes the one it takes itself; the style bar moves every field the paragraph writes itself into
// its style or into a new style it then takes, or removes them all. Each is one checked edit and
// one Undo step (paragraph_write.ts). The Text toolbar's text properties are set on the same
// paragraph, or at the page's caret in its text for what is typed next there (typed_formats.ts).
// It loads when one of them is first given (paragraph_commands.ts), each of which says what the
// caret's paragraph was then (`given`).
import type { CompositionField, CounterField } from '../protocol';
import type { Outcome } from '../state/slices';
import { say, shown } from '../messages/say';
import { also, setBy, without } from '../core/caret_formats';
import { compositionValue } from '../edits/typography_units';
import { paragraphAmounts } from '../edits/protrusion_amounts';
import { LIST_FIELDS, type ListField, listSpelling } from '../edits/list_change';
import { paragraphSetting } from '../edits/paragraph_change';
import { rangeOrder, settled } from './composition_commands';
import { refused } from './property_commands';
import { here, type Reading, write, writeEach } from './paragraph_write';
import type { CommandContext } from './registry';
import { typeNext } from './typed_formats';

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

/** What a field's value, or its removal, writes, or why it is refused. */
function settingOf(context: CommandContext, arg: unknown, reset: boolean) {
    const { field, value, document } = arg as ParagraphSetting;
    // The shared values the document declares: a field typed as one's name reads it.
    const read = context.state().model.publishing;
    const values = new Set(
        read?.key.document === document ? read.graph.values.map((v) => v.id) : [],
    );
    return paragraphSetting(field, reset, value, values);
}

/** A text property, paragraph field or box option set or removed on the caret's paragraph. */
function ownField(context: CommandContext, arg: unknown, given: Reading, reset: boolean) {
    const { document } = arg as ParagraphSetting;
    const set = settingOf(context, arg, reset);
    if (typeof set === 'string') return refused(set);
    // A text property on selected text is its \format.
    return writeEach(context, document, given, (target) => ({
        kind: 'paragraph-fields',
        target,
        action: 'set',
        ...set,
    }));
}

/** The Text toolbar's text property, none for a field left empty: on the words selected, on Source's
 * caret's paragraph, or one without text yet, as Properties sets it; at the page's caret in text,
 * for what is typed next there, where the value chosen last takes the place of one chosen before. */
export async function setText(
    context: CommandContext,
    arg: unknown,
    given: Reading,
): Promise<Outcome> {
    const { field, value, document } = arg as ParagraphSetting;
    const none = !value.trim();
    let at = given;
    if (!at) {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        await context.services.queries.paragraph();
        at = here(context);
    }
    const chosen = !!at?.caret?.chosen.some((format) => setBy(format) === field);
    if (!at?.caret || !at.text || (at.text.empty && !chosen))
        return ownField(context, arg, at, none);
    const set = settingOf(context, arg, none);
    if (typeof set === 'string') return refused(set);
    const format = set.bound ? { bound: set.bound } : { property: set.property! };
    const why = await typeNext(context, (formats) =>
        none && chosen ? without(formats, field) : also(formats, format),
    );
    return why ? refused(why) : { kind: 'ok' };
}

/** The list option a field names, `list.marker`, or null for any other field. */
const listField = (field: string) =>
    LIST_FIELDS.find((f) => `list.${f.name}` === field)?.name ?? null;

/** An option of the list round the caret's paragraph set, or removed (`reset`), on the list. */
function listOption(
    context: CommandContext,
    arg: unknown,
    given: Reading,
    name: ListField,
    reset: boolean,
) {
    const { value, document } = arg as ParagraphSetting;
    const spelled = reset ? { value: '' } : listSpelling(name, value ?? '');
    if (typeof spelled === 'string') return refused(spelled);
    return write(context, document, given, (target) => ({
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
function countedOption(context: CommandContext, arg: unknown, given: Reading, reset: boolean) {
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
        return write(context, document, given, (target) => ({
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
    return write(context, document, given, (target) => ({
        kind: 'paragraph-fields',
        target,
        action: 'set',
        countedKind: {
            field: name as CounterField,
            value: name === 'label-separator' ? separator : typed,
        },
    }));
}

export function setParagraph(
    context: CommandContext,
    arg: unknown,
    given: Reading,
): Promise<Outcome> | Outcome {
    const { field, value: typed, document } = arg as ParagraphSetting;
    if (field.startsWith('counted.')) return countedOption(context, arg, given, false);
    const list = listField(field);
    if (list) return listOption(context, arg, given, list, false);
    if (field === 'protrusion-amounts') {
        const make = paragraphAmounts(typed);
        return typeof make === 'string' ? refused(make) : writeEach(context, document, given, make);
    }
    if (!FIELDS.has(field)) return ownField(context, arg, given, false);
    const checked = compositionValue(field, typed);
    if (typeof checked === 'string') return refused(checked);
    const { value } = checked;
    return writeEach(
        context,
        document,
        given,
        (target) => ({
            kind: 'paragraph-composition',
            target,
            field: field as CompositionField,
            inherit: false,
            value,
        }),
        { check: (state) => rangeOrder(state, field, String(value)) },
    );
}

export function resetParagraph(
    context: CommandContext,
    arg: unknown,
    given: Reading,
): Promise<Outcome> | Outcome {
    const { field, document } = arg as ParagraphReset;
    if (field.startsWith('counted.')) return countedOption(context, arg, given, true);
    const list = listField(field);
    if (list) return listOption(context, arg, given, list, true);
    if (!FIELDS.has(field)) return ownField(context, arg, given, true);
    return writeEach(context, document, given, (target) => ({
        kind: 'paragraph-composition',
        target,
        field: field as CompositionField,
        inherit: true,
    }));
}

export function styleParagraph(
    context: CommandContext,
    arg: unknown,
    given: Reading,
): Promise<Outcome> | Outcome {
    const { style, document } = arg as ParagraphStyle;
    if (style)
        return writeEach(context, document, given, (target) => ({
            kind: 'paragraph-style',
            style,
            target,
        }));
    // None removes the style each paragraph's own scope names; one taken from round it stays.
    // Refused before the session only where no paragraph selected names one.
    return write(
        context,
        document,
        given,
        (target) => ({ kind: 'paragraph-fields', target, action: 'remove-style' }),
        {
            check: (state) =>
                !state.styleMixed && !state.style ? say('paragraph.no-style') : null,
            reason: say('paragraph.style-round-it'),
            many: true,
        },
    );
}

/** Every field the caret's paragraph writes itself: removed (`clear`, from every paragraph
 * selected), or moved into its style or into a new style named `style`, which it then takes. */
function ownFields(action: 'clear' | 'update-style' | 'new-style') {
    return (context: CommandContext, arg: unknown, given: Reading): Promise<Outcome> | Outcome => {
        const { document, style } = (arg ?? {}) as ParagraphAction & { style?: string };
        if (action === 'new-style' && !/^[A-Za-z_][A-Za-z0-9_-]*$/.test(style ?? ''))
            return refused(say('styles.name-format'));
        return write(
            context,
            document,
            given,
            (target) =>
                action === 'new-style'
                    ? { kind: 'paragraph-fields', target, action, style: style! }
                    : { kind: 'paragraph-fields', target, action },
            {
                check: (state) =>
                    action === 'update-style' && (state.styleMixed || !state.style)
                        ? say('paragraph.no-own-style')
                        : null,
                many: action === 'clear',
            },
        );
    };
}

export const updateStyle = ownFields('update-style');
export const clearOverrides = ownFields('clear');
export const newStyle = ownFields('new-style');

/** The caret's paragraph's box, shown or hidden. */
export function showBox(context: CommandContext, arg: unknown, given: Reading) {
    const { document, on } = arg as ParagraphAction & { on: boolean };
    return write(context, document, given, (target) => ({
        kind: 'paragraph-fields',
        action: on ? 'box-on' : 'box-off',
        target,
    }));
}

/** A shared value's definition changed for every reader (LANGUAGE §5): Properties' Change for
 * All Readers on a field that reads it. */
export async function setValue(context: CommandContext, arg: unknown): Promise<Outcome> {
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

/** Where an expression stands in the source at a revision: its first byte, and its UTF-16 range. */
type Place = { start: number; from: number; to: number };

/** Does `act` to a field's expression, once what is on its way has landed, where the panel it was
 * pressed in reads it at the revision then shown (`at`): the reading it was pressed on may be the
 * one before a change, and its place another's by now. */
async function onExpression(
    context: CommandContext,
    arg: unknown,
    act: (place: Place, revision: string) => unknown,
): Promise<Outcome> {
    const { document, at } = arg as {
        document: string;
        at(revision: string): Promise<Place | null>;
    };
    const { session } = context.services;
    try {
        for (;;) {
            const blocked = await settled(context, document);
            if (blocked) return refused(blocked);
            const { revision } = session.current!;
            const place = await at(revision);
            if (session.current?.document !== document || session.current.revision !== revision)
                continue;
            if (!place) return refused(say('properties.no-fixed-value'));
            await act(place, revision);
            return { kind: 'ok' };
        }
    } catch (error) {
        return refused(shown(error));
    }
}

/** A field written as an expression takes the value it gives, written where the expression is:
 * one Undo step (Properties' Replace with Fixed Value). */
export function fixValue(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { session } = context.services;
    return onExpression(context, arg, ({ start }, revision) =>
        session.changePublishing(
            { kind: 'value-fix', starts: [start] },
            session.current!.document,
            revision,
        ),
    );
}

/** A field's expression selected in the source pane. */
export function showValueSource(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { services } = context;
    return onExpression(context, arg, ({ from, to }) => {
        services.showSource('source');
        services.source.show(from, to);
        services.usePane('source');
        services.source.focus();
    });
}

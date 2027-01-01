// The document's composition (LANGUAGE §6, TEXT_COMPOSITION "Settings and defaults"):
// Properties › Composition with nothing selected sets one field of the document style's
// composition, or writes a starting set of fields, one checked edit and one Undo step each,
// refused with a reason the section shows.
// A value is checked here before the session, which checks it again.
import type { CompositionState } from '../protocol';
import type { Outcome } from '../state/slices';
import { COMPOSITION_SHORTCUTS, compositionValue, isRangePart } from '../edits/typography_units';
import { amountsValue } from '../edits/protrusion_amounts';
import { DOCUMENT_STYLE } from '../edits/styles';
import { admit } from './document_commands';
import { refused } from './property_commands';
import { say, shown } from '../messages/say';
import type { CommandContext, CommandSpec } from './registry';

/** A field as Properties commits it, with the document it was shown for. */
type CompositionSetting = { field: string; value: string; document: string };

/** A range keeps min ≤ desired ≤ max: the part set against the others as they stand. */
export function rangeOrder(state: CompositionState, field: string, value: string): string | null {
    if (!isRangePart(field)) return null;
    const record = field.startsWith('word-spacing.')
        ? state.wordSpacing
        : field.startsWith('glyph-scaling.')
          ? state.glyphScaling
          : state.letterSpacing;
    const parts = { ...record, [field.slice(field.indexOf('.') + 1)]: value };
    const n = (v: string) => Number(v.slice(0, -1));
    return n(parts.min) > n(parts.desired) || n(parts.desired) > n(parts.max)
        ? say('composition.range-order', { min: parts.min, desired: parts.desired, max: parts.max })
        : null;
}

/** Waits for typed input to land, then checks the document is the one the field was shown for. */
export async function settled(context: CommandContext, document: string): Promise<string | null> {
    const { services } = context;
    const blocked = await admit(services, true);
    if (blocked) return blocked;
    await services.session.sourceBarrier();
    if (services.session.current?.document !== document) return say('editor.other-document');
    // Composition that began meanwhile still holds the document's input.
    return await admit(services, true);
}

/** The composition as `document` has it now, or why it cannot be had: read once what is on its way
 * has landed, and again when more lands while it is read. */
async function compositionNow(
    context: CommandContext,
    document: string,
): Promise<CompositionState | string> {
    const { session, queries } = context.services;
    for (;;) {
        const blocked = await settled(context, document);
        if (blocked) return blocked;
        await queries.composition();
        const read = context.state().model.composition;
        if (read?.document === document && read.revision === session.current?.revision)
            return read.state ?? read.refused;
    }
}

/** The page's caret, kept across the edit, when the page has the keyboard. */
function caret(context: CommandContext) {
    const selection = context.services.onPage() ? context.services.input.selectionCommand() : null;
    return selection?.visual ? { target: selection.target } : {};
}

/** The document's `protrusion-amounts` list as its field commits it: its entries spelled natively
 * among \document's own options, or none written as `[]`. */
async function documentAmounts(context: CommandContext, typed: string, document: string) {
    const entries = amountsValue(typed);
    if (typeof entries === 'string') return refused(entries);
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const live = context.services.session.current;
        if (!live) return refused(say('editor.no-document'));
        await context.services.session.changePublishing(
            {
                kind: 'style-composition',
                style: DOCUMENT_STYLE,
                field: 'protrusion-amounts',
                inherit: false,
                value: entries.length ? entries : 0,
            },
            live.document,
            live.revision,
        );
        return { kind: 'ok' } as const;
    } catch (error) {
        return refused(shown(error));
    }
}

async function setComposition(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { field, value: typed, document } = arg as CompositionSetting;
    if (field === 'protrusion-amounts') return documentAmounts(context, typed, document);
    const checked = compositionValue(field, typed);
    if (typeof checked === 'string') return refused(checked);
    try {
        const state = await compositionNow(context, document);
        if (typeof state === 'string') return refused(state);
        const order = rangeOrder(state, field, String(checked.value));
        if (order) return refused(order);
        const language = field === 'language';
        const { session } = context.services;
        const next = await session.command(language ? 'language' : 'composition', {
            ...(language ? { value: checked.value } : { field, value: checked.value }),
            ...caret(context),
        });
        if (!next || next.status) return refused(say('composition.refused'));
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** A starting set of fields, by its place in COMPOSITION_SHORTCUTS; 0 removes the record. */
type CompositionPreset = { preset: number; document: string };

async function presetComposition(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { preset, document } = arg as CompositionPreset;
    const fields = COMPOSITION_SHORTCUTS[preset];
    if (!fields) return refused(say('composition.choose-start'));
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const next = await context.services.session.command('composition-record', {
            fields,
            ...caret(context),
        });
        if (!next || next.status) return refused(say('composition.preset-refused'));
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** The settings' origin selected in the source pane: the language when it is what is wrong,
 * else the first written field. */
async function showCompositionSource(context: CommandContext): Promise<Outcome> {
    const { services } = context;
    try {
        const document = services.session.current?.document;
        if (!document) return refused(say('editor.no-document'));
        const state = await compositionNow(context, document);
        if (typeof state === 'string') return refused(state);
        const index = state.origins.findIndex((_, i) => !!(state.revealable & (1 << i)));
        const origin =
            state.language.outcome && state.language.revealable
                ? state.language
                : index >= 0
                  ? state.origins[index]!
                  : null;
        services.showSource('source');
        if (origin) services.source.show(origin.from, origin.to);
        services.usePane('source');
        services.source.focus();
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

export const compositionSpecs: readonly CommandSpec[] = [
    {
        id: 'composition.set',
        label: 'Set Composition',
        scope: 'application',
        shows: false,
        run: setComposition,
    },
    {
        id: 'composition.preset',
        label: 'Composition Starting Set',
        scope: 'application',
        shows: false,
        run: presetComposition,
    },
    {
        id: 'composition.show-source',
        label: 'Show in Source',
        scope: 'application',
        shows: false,
        run: showCompositionSource,
    },
];

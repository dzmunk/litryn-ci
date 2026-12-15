// A named style's own options (LANGUAGE §6, TEXT_COMPOSITION "Source scopes and checked
// edits"): the Edit Style dialog sets or resets one option of the style it shows, and New Style
// from Preset declares a style holding a starting set of values, each one checked edit and one
// Undo step. Every paragraph and story naming the style follows it.
import { DOCUMENT_STYLE, libraryOf } from '../edits/styles';
import { STYLE_SHORTCUTS } from '../edits/typography_units';
import type { PublishingChange } from '../protocol';
import { say, shown } from '../messages/say';
import type { Outcome } from '../state/slices';
import { settled } from './composition_commands';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { loadPart } from '../state/code_parts';

/** A field of the dialog as it commits, with the style and document it was shown for. */
type StyleSetting = { style: string; field: string; value: string; document: string };
type StyleFieldReset = { style: string; field: string; document: string };
/** A new style's name and its starting set, by its place in STYLE_SHORTCUTS. */
type NewStyle = { name: string; preset: number; document: string };

const STYLE_NAME = /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/;

/** Sends the change at the current revision once typed input has landed. */
async function send(
    context: CommandContext,
    document: string,
    style: string,
    make: () => PublishingChange | string,
): Promise<Outcome> {
    if (libraryOf(style)) return refused(say('styles.in-library'));
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const change = make();
        if (typeof change === 'string') return refused(change);
        const live = context.services.session.current;
        if (!live) return refused(say('editor.no-document'));
        await context.services.session.changePublishing(change, live.document, live.revision);
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** The checks of a style's fields load with Edit Style, which commits them. */
const checks = () => loadPart(() => import('../edits/style_change'));

async function setStyle(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { style, field, value, document } = arg as StyleSetting;
    const { styleChange, styleField } = await checks();
    const spec = styleField(field);
    if (!spec) return refused(say('styles.not-an-option', { field }));
    return send(context, document, style, () => styleChange(style, spec, value));
}

async function resetStyle(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { style, field, document } = arg as StyleFieldReset;
    const { styleReset, styleField } = await checks();
    const spec = styleField(field);
    if (!spec) return refused(say('styles.not-an-option', { field }));
    return send(context, document, style, () => styleReset(style, spec));
}

function createStyle(context: CommandContext, arg: unknown): Promise<Outcome> | Outcome {
    const { name, preset, document } = arg as NewStyle;
    const start = STYLE_SHORTCUTS[preset];
    if (!start) return refused(say('composition.choose-start'));
    if (!STYLE_NAME.test(name)) return refused(say('styles.name-words'));
    if (context.state().model.publishing?.graph.styles.some((s) => s.id === name))
        return refused(say('styles.name-taken', { name }));
    return send(context, document, name, () => ({ kind: 'style-create', style: name, ...start }));
}

/** The style the dialog opens on: the one asked for, else the caret's paragraph's, else the
 * first declared, else the document's. */
function styleToEdit(context: CommandContext, wanted: unknown): string {
    if (typeof wanted === 'string' && wanted) return wanted;
    const state = context.state();
    const paragraph = state.model.paragraph?.state;
    const styles = state.model.publishing?.graph.styles ?? [];
    const own = paragraph?.style && !paragraph.styleMixed ? styles[paragraph.style - 1]?.id : '';
    return own || (styles.find((s) => !s.id.includes('#'))?.id ?? DOCUMENT_STYLE);
}

export const styleSpecs: readonly CommandSpec[] = [
    {
        id: 'style.edit',
        label: 'Edit Style…',
        scope: 'application',
        shows: false,
        menuTest: 'menu.style-edit',
        // The document's style is always there to edit, written or not.
        enabled: (state) => (state.model.publishing ? true : say('editor.no-document')),
        run: (context, arg) =>
            void context.workspace.set({ editingStyle: styleToEdit(context, arg) }),
    },
    {
        id: 'style.close-editor',
        label: 'Close Edit Style',
        scope: 'application',
        shows: false,
        run: (context) => context.workspace.set({ editingStyle: '' }),
    },
    {
        id: 'style.new-from-preset',
        label: 'New Style from Preset…',
        scope: 'application',
        shows: false,
        menuTest: 'menu.style-new',
        run: ({ events }) => void events.emit('open-dialog', 'new-style'),
    },
    {
        id: 'style.set',
        label: 'Set Style Option',
        scope: 'application',
        shows: false,
        run: setStyle,
    },
    {
        id: 'style.reset',
        label: 'Reset Style Option',
        scope: 'application',
        shows: false,
        run: resetStyle,
    },
    {
        id: 'style.create',
        label: 'Create Style',
        scope: 'application',
        shows: false,
        run: createStyle,
    },
];

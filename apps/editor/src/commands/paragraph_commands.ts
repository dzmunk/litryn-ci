// The commands on the caret's paragraph and its text, and on the shared values their fields read.
// What each writes is paragraph_settings.ts, which loads when one is first given.
import { loadPart } from '../state/code_parts';
import type { Outcome } from '../state/slices';
import type { CommandContext, CommandSpec } from './registry';

/** Runs one of the settings on the paragraph the caret is in as it is given. */
const late =
    (run: keyof typeof import('./paragraph_settings')) =>
    async (context: CommandContext, arg: unknown): Promise<Outcome> => {
        const given = context.services.queries.paragraphHeld();
        const settings = await loadPart(() => import('./paragraph_settings'));
        return settings[run](context, arg, given);
    };

export const setParagraph = late('setParagraph');
const setText = late('setText');

/** A setting of the paragraph or its text: the view stays where the person looks. One on the
 * caret's paragraph (`atCaret`) takes its turn among the keys typed, so what is typed after it, on
 * the page or in Source, follows it, written or refused (EDITOR_APP "One keyboard owner"). */
const setting = (
    id: string,
    label: string,
    run: (context: CommandContext, arg: unknown) => Promise<Outcome> | Outcome,
    atCaret = true,
): CommandSpec => ({
    id,
    label,
    scope: 'application',
    shows: false,
    ...(atCaret ? { turn: 'waits' } : {}),
    run,
});

export const paragraphSpecs: readonly CommandSpec[] = [
    setting('paragraph.set', 'Set Paragraph Setting', setParagraph),
    setting('paragraph.reset', 'Reset to Style Value', late('resetParagraph')),
    setting('text.set', 'Set Text Property', (context, arg) =>
        context.services.input.choosing(() => setText(context, arg)),
    ),
    setting('paragraph.set-style', 'Set Paragraph Style', late('styleParagraph')),
    setting('paragraph.box', 'Show or Hide Paragraph Box', late('showBox')),
    setting('paragraph.update-style', 'Update Style from Selection', late('updateStyle')),
    setting('paragraph.clear-overrides', 'Clear Overrides', late('clearOverrides')),
    setting('paragraph.new-style', 'New Style from Selection', late('newStyle')),
    setting('value.set', 'Change Shared Value for All Readers', late('setValue'), false),
    setting('value.fix', 'Replace with Fixed Value', late('fixValue'), false),
    setting('value.show-source', 'Show Expression in Source', late('showValueSource'), false),
    {
        id: 'paragraph.new-style-dialog',
        label: 'New Style from Selection…',
        scope: 'application',
        shows: false,
        run: ({ events }) => void events.emit('open-dialog', 'new-style-from-selection'),
    },
];

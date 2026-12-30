// A story's composition (LANGUAGE §6): Properties for text's Composer gives the story of the
// page's caret, or of the selected text frame, the paragraph or the line composer, written on the
// block wrapping all of its text, one checked edit and one Undo step once typed input has landed.
import { say, shown } from '../messages/say';
import type { Outcome } from '../state/slices';
import { settled } from './composition_commands';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { storyOf } from './style_apply_commands';

/** The composer chosen, with the document it was chosen in. */
type ComposerChoice = {
    value: string;
    document: string;
    /** A story explicitly chosen on the source graph, including an unplaced story. */
    selected?: { story: string; revision: string };
};

async function setComposer(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { value, document, selected } = arg as ComposerChoice;
    if (value !== 'paragraph' && value !== 'line') return refused(say('edits.listed-value'));
    try {
        const { session } = context.services;
        // A caret follows accepted typing. A choice from the list belongs
        // only to its graph, checked again by the session at its source barrier.
        if (!selected) {
            const blocked = await settled(context, document);
            if (blocked) return refused(blocked);
        }
        const story = selected ? selected.story : storyOf(context);
        if (!story) return refused(say('styles.no-story'));
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        if (live.document !== document || (selected && live.revision !== selected.revision))
            return refused(say('editor.changed-meanwhile'));
        await session.changePublishing(
            {
                kind: 'story-composition',
                story,
                field: 'composer',
                inherit: false,
                value: value === 'line' ? 1 : 0,
            },
            live.document,
            live.revision,
        );
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

export const storySpecs: readonly CommandSpec[] = [
    {
        id: 'story.set-composer',
        label: 'Set Story Composer',
        scope: 'application',
        shows: false,
        run: setComposer,
    },
];

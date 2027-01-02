// What Pages › Outline shows on the page, and writes at the caret, on the page or in Source: a
// reference to an entry, one transaction and one Undo step. An entry pressed while a change is on
// its way is the one the outline then has (ui/pages/outline_reading.ts), once that has landed.
import { say, shown } from '../messages/say';
import type { Outcome } from '../state/slices';
import { refused } from './property_commands';
import { loadPart } from '../state/code_parts';
import type { CommandContext, CommandSpec } from './registry';
import { settle } from './settle';
import type { OutlineEntry } from '../edits/outline_entries';
import { changeSelected, keyboardAt, showOnPage, textPlace } from './text_place';

/** Does `act` with what `first` gives (a sentence: why not) and `find`, both at one revision. */
async function atOnce<P, T>(
    context: CommandContext,
    first: () => Promise<P | string>,
    find: () => Promise<T>,
    act: (place: P, found: T) => Promise<Outcome>,
): Promise<Outcome> {
    const { session } = context.services;
    try {
        for (;;) {
            const place = await first();
            if (typeof place === 'string') return refused(place);
            const { document, revision } = session.current!;
            const found = await find();
            if (session.current?.document === document && session.current.revision === revision)
                return await act(place, found);
        }
    } catch (error) {
        return refused(shown(error));
    }
}

async function insertReference(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { referenceTo } = await loadPart(() => import('../edits/references'));
    const caret = async () => {
        const place = await textPlace(context);
        return typeof place === 'string' || place.from === place.to
            ? place
            : say('outline.reference-caret');
    };
    return atOnce(context, caret, arg as () => Promise<OutlineEntry>, async (place, target) => {
        if (!target.label && (target.generated || target.file))
            return refused(say('edits.target-no-id'));
        await changeSelected(context, place, (selected) => ({
            ...selected,
            ...referenceTo(target),
        }));
        return { kind: 'ok' };
    });
}

/** An entry shown on the page: the source range `arg` finds selected there, nothing where another
 * entry was pressed since. */
async function showEntry(context: CommandContext, arg: unknown): Promise<Outcome> {
    const asked = keyboardAt(),
        settled = () => settle(context.services, 'page');
    const find = arg as () => Promise<readonly [number, number] | null>;
    return atOnce(context, settled, find, async (_, range) =>
        !range || (await showOnPage(context, range[0], range[1], asked))
            ? { kind: 'ok' }
            : refused(say('outline.not-on-page')),
    );
}

export const outlineSpecs: readonly CommandSpec[] = [
    { id: 'outline.show', label: 'Show Entry', scope: 'application', shows: true, run: showEntry },
    {
        id: 'outline.reference',
        label: 'Insert Reference',
        scope: 'application',
        shows: true,
        run: insertReference,
    },
];

// Insert › Reference… and Page Reference… (LANGUAGE §8 "References"): at the caret, on the page or
// in Source, the Reference dialog lists every target the engine's index holds and every page,
// frame, story and paginate with an id; the one chosen is referred to with what the reference
// shows, writing an id on the target first when it has none. One edit, one Undo step.
import {
    type IndexedTarget,
    type ReferenceTarget,
    referenceTargets,
    referenceTo,
} from '../edits/references';
import type { ReferenceShow } from '../protocol';
import { say } from '../messages/say';
import type { ReferenceRow } from '../state/events';
import { dialogTurn } from './asked';
import type { CommandContext } from './registry';
import { changeSelected, textPlace } from './text_place';

const KINDS: Record<string, string> = {
    heading: 'Heading',
    figure: 'Figure',
    table: 'Table',
    equation: 'Equation',
    item: 'Item',
    note: 'Note',
    page: 'Page',
    frame: 'Frame',
    story: 'Story',
    paginate: 'Text flow',
};

/** What the dialog lists for a target: its number and title, else its id. */
function rowOf(target: ReferenceTarget): ReferenceRow {
    const named = [target.number, target.title].filter(Boolean).join(' ');
    const text = named || target.label || `${KINDS[target.kind] ?? target.kind} with no id`;
    return { kind: KINDS[target.kind] ?? target.kind, text, shows: target.shows };
}

/** The targets the current revision's outline lists, or why there are none. */
async function targets(context: CommandContext): Promise<ReferenceTarget[] | string> {
    const { services } = context;
    const current = services.session.current;
    if (!current) return say('text.insert-needs-document');
    const reply = await services.session.ask(
        () => services.ask('outline', { document: current.document, revision: current.revision }),
        current,
    );
    if (services.session.current?.revision !== current.revision)
        return say('editor.changed-meanwhile');
    const outline =
        !reply.status && reply.outline
            ? (JSON.parse(reply.outline) as { available: boolean; targets?: IndexedTarget[] })
            : null;
    if (!outline?.available) return say('text.reference-unavailable');
    const found = referenceTargets(
        outline.targets ?? [],
        context.state().model.publishing?.graph ?? null,
    );
    return found.length ? found : say('text.reference-none');
}

/** Opens the Reference dialog at the caret, showing the page first for a page reference. */
export async function pickReference(context: CommandContext, page: boolean) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    if (place.from !== place.to) return context.notify(say('outline.reference-caret'));
    const answered = dialogTurn(context, place);
    const found = await targets(context);
    if (typeof found === 'string') return context.notify(found);
    context.events.emit('pick-reference', {
        rows: found.map(rowOf),
        shown: page ? 'page' : 'label',
        async choose(index, shown) {
            const target = found[index];
            if (!target) return;
            const made = target.shows.includes(shown as ReferenceShow)
                ? (shown as ReferenceShow)
                : target.shows[0]!;
            const refused = await answered(() =>
                changeSelected(context, place, (selected) => ({
                    ...selected,
                    ...referenceTo(target, made),
                })),
            );
            if (refused) context.notify(refused);
        },
    });
}

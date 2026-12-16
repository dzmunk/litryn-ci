// What Pages › Outline shows on the page, and writes at the caret, on the page or in Source: a reference to an entry,
// and the own options of the list round the caret. Each is one source edit and one Undo step,
// made once typed input has landed.
import { enclosingHeader, listMarkerChanges, listNumberingChanges } from '../edits/heading_source';
import { targetReferenceChanges } from '../edits/references';
import { say, shown } from '../messages/say';
import type { Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { editAt, showOnPage, textPlace } from './text_place';

/** An Outline entry to refer to: its call's source range, its id ('' when it has none, so one
 * is written on it), its title and the ids taken. */
export interface ReferenceTarget {
    source: readonly [number, number];
    label: string;
    title: string;
    taken: readonly string[];
}

async function insertReference(context: CommandContext, arg: unknown): Promise<Outcome> {
    const target = arg as ReferenceTarget;
    const place = await textPlace(context);
    if (typeof place === 'string') return refused(place);
    if (place.from !== place.to) return refused(say('outline.reference-caret'));
    try {
        const changes = targetReferenceChanges(
            context.services.source.text(),
            place.from,
            [target.source[0], target.source[1]],
            target.label,
            target.title,
            new Set(target.taken),
        );
        await editAt(context, place, changes, undefined, 'input.vocabulary');
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** A list's own option as Outline writes it. */
export interface ListOption {
    key: 'marker' | 'marker-gap' | 'numbering';
    value: string;
}

async function setListOption(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { key, value } = arg as ListOption;
    const place = await textPlace(context);
    if (typeof place === 'string') return refused(place);
    try {
        const source = context.services.source.text();
        const write = (from: number, to: number) =>
            key === 'numbering'
                ? listNumberingChanges(source, from, to, value)
                : listMarkerChanges(source, from, to, key, value);
        let changes;
        try {
            // The caret in the list's header, in Source.
            changes = write(place.from, place.to);
        } catch (error) {
            // Else in the list's body, on the page or in Source.
            const header = enclosingHeader(source, place.from, ['list']);
            if (header < 0) throw error;
            changes = write(header + 1, header + 1);
        }
        if (changes.length)
            await editAt(
                context,
                place,
                changes,
                undefined,
                `input.${key === 'numbering' ? 'numbering' : 'list'}`,
            );
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** An entry shown on the page: its source range (`from`, `to`) selected there. */
async function showEntry(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { from, to } = arg as { from: number; to: number };
    return (await showOnPage(context, from, to))
        ? { kind: 'ok' }
        : refused(say('outline.not-on-page'));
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
    {
        id: 'outline.list-option',
        label: 'Set List Option',
        scope: 'application',
        shows: false,
        run: setListOption,
    },
];

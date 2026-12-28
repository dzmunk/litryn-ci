// The commands Properties' fields run: each committed field is one checked source edit and one
// Undo step, refused with a reason the field shows under itself.
import { ChangeRefused } from '../core/session_publishing';
import { sameSources } from '../core/model_key';
import { Refusal, refusal, say, shown } from '../messages/say';
import type { IdentityField } from '../protocol';
import type { Outcome } from '../state/slices';
import { admit } from './document_commands';
import type { CommandContext, CommandSpec } from './registry';
import { base64Encode } from '../edits/base64';

export const refused = (reason: string): Outcome => ({ kind: 'refused', reason });

/** How often a reading is asked, each once the work before it has landed, before the change
 * says the document is still updating: typing that goes on lands between them. */
const READS = 8;

/** The publishing graph of `document` at the session's revision, read again when the one held is
 * older: a change that rewrites a whole list or call (a shape's lengths, a page's decorations)
 * is planned on what the source now says. A reading another owner has in flight (the page's own,
 * once an edit lands) is waited for, and taken when it is of that revision; one refused or left
 * behind by work that came meanwhile is asked again once that work has landed. Throws when it
 * cannot be read. */
export async function currentGraph(context: CommandContext, document: string) {
    const { session, queries } = context.services;
    const at = () => {
        const read = context.state().model.publishing;
        const live = session.current;
        return live?.document === document &&
            read &&
            sameSources(read.key, live) &&
            read.graph.outcome === 0
            ? read.graph
            : null;
    };
    for (let reads = 0; ; reads++) {
        if (session.current?.document !== document) throw refusal('editor.other-document');
        const graph = at();
        if (graph) return graph;
        if (reads === READS) throw refusal('editor.still-updating');
        await session.waitSlot();
        if (at()) continue;
        const failed = await queries.publishing().then(
            () => null,
            (error: unknown) => error,
        );
        if (at()) continue;
        if (failed && reads + 1 === READS) throw failed;
        const blocked = await admit(context.services, true);
        if (blocked) throw new Refusal(blocked);
    }
}

/** The edit, once the document admits a command, as an outcome. A refusal that says why shows
 * itself; the session's refusal that does not shows `reason`, what the field takes. */
export async function change(
    context: CommandContext,
    edit: () => Promise<void>,
    reason?: () => string | undefined,
): Promise<Outcome> {
    const blocked = await admit(context.services, true);
    if (blocked) return refused(blocked);
    try {
        await edit();
        return { kind: 'ok' };
    } catch (error) {
        const said = error instanceof ChangeRefused ? reason?.() : undefined;
        return refused(said ?? shown(error));
    }
}

/** A `\document` field as Properties writes it (LANGUAGE §4, §7). */
type DocumentProperty = { field: IdentityField; value: string };

const GRID = ['baseline-grid', 'baseline-grid-start'];
/** A grid length in points, with or without `pt`, to six decimals. */
const gridPoints = (value: string) => /^(\d+(?:\.\d{1,6})?)(?:pt)?$/.exec(value.trim())?.[1];

/** The value \document takes for a field as typed, or why it is refused before the session:
 * the grid in points, the slug in decimal inches, the paper colour by name; empty removes the
 * slug or the paper colour. */
function documentValue(field: IdentityField, value: string): { written: string } | string {
    const text = value.trim();
    if (GRID.includes(field)) {
        const written = gridPoints(text);
        return written === undefined ? say('commands.grid-format') : { written };
    }
    if (field === 'slug') {
        const written = /^(?:(\d{1,12}(?:\.\d{1,6})?)(?:in)?)?$/.exec(text);
        return written ? { written: written[1] ?? '' } : say('commands.slug-format');
    }
    if (field === 'paper')
        return !text || /^[A-Za-z][A-Za-z0-9.-]*$/.test(text)
            ? { written: text }
            : say('commands.paper-format');
    return { written: value };
}

function setDocumentProperty(context: CommandContext, arg: unknown) {
    const { field, value } = arg as DocumentProperty;
    const grid = GRID.includes(field);
    const checked = documentValue(field, value);
    if (typeof checked === 'string') return refused(checked);
    const { written } = checked;
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'document-identity', field, value: written },
                live.document,
                live.revision,
            );
        },
        // A book's settings in another file (LANGUAGE §7) say so themselves.
        () =>
            say(
                grid
                    ? 'commands.grid-format'
                    : field === 'paper'
                      ? 'commands.paper-format'
                      : field === 'slug'
                        ? 'commands.slug-format'
                        : 'commands.identity-format',
            ),
    );
}

/** One language's hyphenation exceptions as Properties writes them (LANGUAGE §6): the words as
 * typed, separated by commas or spaces; none removes the language. */
type Exceptions = { language: string; words: string };

function setExceptions(context: CommandContext, arg: unknown) {
    const { language, words } = arg as Exceptions;
    if (!/^[A-Za-z][A-Za-z0-9-]*$/.test(language)) return refused(say('commands.language-tag'));
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'hyphenate-exceptions', language, words },
                live.document,
                live.revision,
            );
        },
        () => say('commands.exceptions-format'),
    );
}

/** The project path a chosen profile is supplied as. */
const profilePath = (name: string) => `profiles/${name.replace(/[^A-Za-z0-9._-]/g, '-')}`;

// The CMYK profile (LANGUAGE §5): its file is supplied as the project's `profiles/NAME`, then
// \document(cmyk-profile:) names it, one Undo step; the PDF embeds it.
function setCmykProfile(context: CommandContext, arg: unknown) {
    const file = arg as File;
    const path = profilePath(file.name);
    const { session } = context.services;
    return change(
        context,
        async () => {
            if (!/\.(?:icc|icm)$/i.test(path)) throw refusal('commands.cmyk-file');
            const bytes = new Uint8Array(await file.arrayBuffer());
            await session.supplyLibrary(path, base64Encode(bytes));
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'document-identity', field: 'cmyk-profile', value: path },
                live.document,
                live.revision,
            );
        },
        () => say('commands.cmyk-file'),
    );
}

export const propertySpecs: readonly CommandSpec[] = [
    {
        id: 'document.set-property',
        label: 'Set Document Property',
        scope: 'application',
        shows: false,
        run: setDocumentProperty,
    },
    {
        id: 'document.set-exceptions',
        label: 'Set Hyphenation Exceptions',
        scope: 'application',
        shows: false,
        run: setExceptions,
    },
    {
        id: 'document.set-cmyk-profile',
        label: 'Set CMYK Profile',
        scope: 'application',
        shows: false,
        run: setCmykProfile,
    },
];

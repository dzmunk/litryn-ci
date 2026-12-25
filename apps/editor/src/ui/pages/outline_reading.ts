// The Outline's reading (docs/EDITOR_APP.md "A change pressed on an object"): one of each source
// revision and publication, asked for once nothing is on its way to either; and an entry pressed on
// an earlier one, found in that of what the page then shows.
import type { Text } from '@codemirror/state';
import type { EditorPorts } from '../../editor_ports';
import { type Outline, type OutlineEntry, entryNow } from '../../edits/outline_entries';
import { refusal } from '../../messages/say';

type ReadingPorts = Pick<
    EditorPorts,
    | 'current'
    | 'upToDate'
    | 'pending'
    | 'view'
    | 'querying'
    | 'continuation'
    | 'busy'
    | 'queryOutline'
    | 'frame'
    | 'sourceComposition'
>;

/** How often a press looks whether the outline it waits for is read, and how long it waits at
 * most, in milliseconds. */
const LOOK = 25;
const LONGEST = 30000;

const pause = () => new Promise<void>((resolve) => setTimeout(resolve, LOOK));

/** The key of what the page shows: a revision's generated entries are known once its pages are
 * composed (after trust, too), so the publication is part of what is read. */
export function shownKey({ current, frame }: Pick<ReadingPorts, 'current' | 'frame'>) {
    if (!current) return '';
    const publication = frame.contentWindow?.litrynPreview?.identity?.publication ?? '';
    return `${current.document}:${current.revision}:${publication}`;
}

/** Whether nothing is on its way to the source or the page. */
const landed = (ports: ReadingPorts) =>
    !!ports.current && ports.upToDate() && !ports.pending.length && !ports.sourceComposition;

/** The Outline's reading; `shown` is told each outline read. */
export function outlineReading(ports: ReadingPorts, shown: (outline: Outline) => void) {
    let read: [Outline, Text] | null = null;
    let key = '',
        reading = false,
        refused = '';
    /** Whether the outline read is that of what the page shows, nothing being on its way. */
    const current = () => landed(ports) && key === shownKey(ports);
    /** Once the outline of what the page then shows is read. */
    async function settled() {
        const document = ports.current?.document;
        for (const until = performance.now() + LONGEST; !current(); await pause()) {
            if (ports.current?.document !== document) throw refusal('editor.changed-meanwhile');
            if (landed(ports) && refused === shownKey(ports)) throw refusal('outline.unavailable');
            if (performance.now() > until) throw refusal('editor.still-updating');
        }
    }
    /** Reads the outline of what the page shows. */
    async function ask(wanted: string) {
        const { document, revision } = ports.current!;
        const source = ports.view.state.doc;
        const reply = await ports.queryOutline(document, revision);
        if (reply.status || !reply.outline) throw refusal('outline.unavailable');
        if (shownKey(ports) !== wanted) return;
        read = [JSON.parse(reply.outline), source];
        key = wanted;
        shown(read[0]);
    }
    return {
        /** Whether one has been read. */
        read: () => !!read,
        current,
        settled,
        /** What finds the entry `pressed`, of the outline shown now, in that of what the page
         * shows once what is on its way has landed. */
        finds(pressed: OutlineEntry) {
            const seen = read!;
            return async () => {
                await settled();
                const entry = entryNow(pressed, seen, read!);
                if (!entry) throw refusal('outline.entry-changed');
                return entry;
            };
        },
        /** Asks for the outline of what the page shows, once, where it is not the one read. */
        sync() {
            const wanted = shownKey(ports);
            // A refused read waits for the next revision; every status change
            // must not query again, since each one holds the query turn others wait for.
            if (!landed(ports) || wanted === key || reading || wanted === refused) return;
            // The host has one query slot, and typed input in its continuation goes first;
            // the status after either ends asks again.
            if (ports.querying || ports.busy || ports.continuation.active) return;
            reading = true;
            void ask(wanted)
                .catch(() => (refused = wanted))
                .finally(() => (reading = false));
        },
    };
}

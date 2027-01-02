// The page's caret as the editor reads it, for the tests of what is chosen there for the text typed
// next (testing/held_completion.ts): the worker's answer, and the format states the shell shows.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { paragraphReader } from '../core/paragraph_reading';
import type { ParagraphAsked } from '../core/session_queries';
import { inSlot } from '../core/session_slot';
import type { Session } from '../core/session_state';
import type { VisualInputService } from '../core/visual_input';
import type { CaretPlace, Formats, Mark } from '../state/slices';

/** What the caret's text is as the worker reads it: whether its paragraph is `empty`, and what it
 * refuses of a format chosen there. */
const CARET = { empty: false, refused: 0, problem: 0 };

/** The reading of the page's caret, plain text but for what is chosen there, through the reader the
 * editor has; what an edit left there is Strong. */
export function caretReading(
    s: Session,
    session: { current: unknown },
    input: () => VisualInputService,
) {
    const text = { ...CARET },
        asked = { count: 0 };
    const answer = ({ chosen }: CaretPlace) => {
        let marks = 0;
        const idle: number[] = [];
        chosen.forEach((format, at) => {
            if ('kept' in format) marks |= 1 << WRAPPERS.indexOf('strong');
            if (!('wrapper' in format)) return;
            const bit = 1 << format.wrapper;
            if (!!(marks & bit) === format.on) idle.push(at);
            marks = format.on ? marks | bit : marks & ~bit;
        });
        return { mixed: [], given: [], effective: {}, caret: true, empty: text.empty, marks, idle };
    };
    const reader = paragraphReader({
        session: {
            get current() {
                return session.current;
            },
            pending: s.state.pending,
            queryGiven: async () => ({ status: 0, given: [] }),
            queryParagraph: ({ caret }: ParagraphAsked) =>
                inSlot(s, async () => {
                    asked.count++;
                    const { refused, problem } = text,
                        barred = !!caret?.chosen.length && !!(refused || problem);
                    return {
                        status: 0,
                        composition: { paragraphs: 1, scopes: [], mixed: 0, scopeMixed: 0 },
                        text: barred ? { caret: true, refused, problem } : caret && answer(caret),
                    };
                }),
        } as never,
        page: {
            target: () => input().selectionCommand()?.target ?? null,
            idle: () => true,
            typedAt: () => 0,
            caret: () => input().caret(),
            keep: (chosen) => input().caretRead(chosen),
            story: () => null,
        },
        model: { set() {} } as never,
        graph: () => null,
    });
    const { now: paragraph, held: paragraphHeld, choose } = reader;
    const read = { readCaret: paragraph, caretText: () => paragraphHeld()?.text };
    return { text, asked, queries: { paragraph, paragraphHeld, choose }, read };
}

/** The format states the shell shows: none, being read, or read, and then the marks in force. */
export function shownFormats() {
    const formats = { shown: 'none', pressed: [] as Mark[] };
    const show = (next: Formats) => {
        formats.shown = next.state;
        formats.pressed = WRAPPERS.filter((m) => next.state === 'ready' && next[m].pressed);
    };
    return { formats, show };
}

// The selection a format command applies to, on the page or in the source, and its format states
// for the shell's format buttons: each mark of a range, read from the worker, or of the text typed
// next at the page's caret, which the reading of the caret says (paragraph_reading.ts).
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { MESSAGES } from '../messages/catalogue';
import type { FormatInfo, TypedFormat } from '../protocol';
import { type MessageKey, say, shown } from '../messages/say';
import type { CaretPlace, FormatFact, Mark } from '../state/slices';
import { caretOf, formatsAt, holdFormats } from './caret_formats';
import { type VisualInput, actsOnPage, keyboardOnPage, preview } from './visual_input_state';

/** The selection a format command names, or null without a current one: the page's while the
 * page shows the current revision, Source's whatever publication is on its way, since its range
 * is in the source the session holds. */
export function selectionCommand(v: VisualInput) {
    const { deps } = v;
    if (!deps.session.current || !deps.source.ready) return null;
    if (actsOnPage(v)) {
        if (!deps.publication.upToDate()) return null;
        const p = preview(v),
            target = p?.commandSelection(p.publication);
        return target ? { visual: true, target, from: 0, to: 0 } : null;
    }
    const { from, to } = deps.source.selection();
    return { visual: false, target: Array(10).fill('0') as string[], from, to };
}

/** The story the page's caret or range is in, '' when the page holds none. */
export function selectionStory(v: VisualInput) {
    if (!actsOnPage(v) || !v.deps.publication.upToDate()) return '';
    return preview(v)?.selectionState().story ?? '';
}

/** Whether `selection` is the page's caret, a range of nothing. */
const atCaret = (v: VisualInput, selection: ReturnType<typeof selectionCommand>) =>
    !!selection?.visual && !!preview(v)?.selectionState().nativeSelection?.collapsed;

/** The page's caret, with the typing run text typed there would join, whose formatting may be the
 * one a deletion just took away, and what is chosen there for it; null for any other selection. */
export function caretPlace(v: VisualInput): CaretPlace | null {
    const selection = selectionCommand(v);
    if (!selection || !atCaret(v, selection)) return null;
    return {
        at: caretOf(v, selection.target),
        typing: v.state.typing,
        chosen: formatsAt(v, selection.target),
    };
}

/** The selection's identity, '' without one: its document, revision and range, and for a caret the
 * typing run and what is chosen there for the text typed next. The page's range is named by its
 * ends' places in the text (`caretOf`), so a page completed meanwhile asks nothing again. */
export function selectionKey(v: VisualInput) {
    const selection = selectionCommand(v),
        { current } = v.deps.session;
    if (!selection || !current) return '';
    if (!selection.visual)
        return JSON.stringify([current.document, current.revision, selection.from, selection.to]);
    return JSON.stringify(caretPlace(v) ?? caretOf(v, selection.target));
}

/** Why a format cannot be made or removed at the selection, in plain words, by the reason the
 * worker gives (a paragraph-crossing selection, 8, reads as one that is not within one). */
export function formatRefusal(reason: number): string {
    const key = `format.refused.${reason === 8 ? 3 : reason}`;
    return key in MESSAGES ? say(key as MessageKey) : say('format.refused');
}

const fact = (f: FormatInfo): FormatFact => {
    const disabled = f.state === 2 ? !f.off : !f.on;
    return {
        disabled,
        reason: disabled ? formatRefusal(f.reason) : '',
        pressed: f.state ? (f.state === 3 ? 'mixed' : f.state === 2) : null,
    };
};

/** The state of each mark of a range by its wrapper's number, as one question answers them. A mark
 * the worker refuses reads as neither on nor off, for its reason; the others stand. */
async function askFormats(v: VisualInput) {
    const { deps } = v;
    const { formats } = await deps.ask('format-state', {
        document: deps.session.current!.document,
        revision: deps.session.current!.revision,
        kind: 'format',
        ...selectionCommand(v)!,
        wrappers: [...WRAPPERS.keys()],
        state: 1,
    });
    if (formats.length !== WRAPPERS.length) throw Error('Invalid answer: format-state formats');
    return formats.map(
        ({ status, ...format }): FormatInfo =>
            status ? { state: 0, on: false, off: false, reason: status } : format,
    );
}

/** The states of the range `key` names, read in the host slot; null once the selection has moved
 * on, and nothing asked when it moved before the slot came. The read for showing and a format
 * command's join the one asked for the same selection while it is on its way. */
function readFormats(v: VisualInput, key: string) {
    const { state, deps } = v,
        held = state.formatReads.get(key);
    if (held) return held;
    const reading = deps.session
        .ask(async () => {
            if (key !== selectionKey(v)) return null;
            const values = await askFormats(v);
            return key === selectionKey(v) ? values : null;
        })
        .finally(() => {
            if (state.formatReads.get(key) === reading) state.formatReads.delete(key);
        });
    state.formatReads.set(key, reading);
    return reading;
}

/** The states of the selection are not read yet: what is shown is no longer those read last, and a
 * read of them again is not skipped. */
function showUnread(v: VisualInput) {
    v.state.formatKey = '';
    v.deps.showFormats({ state: 'busy' }, false);
}

function showNone(v: VisualInput) {
    v.state.formatKey = '';
    v.deps.showFormats({ state: 'none' }, false);
}

/** Shows `values`, the states of the selection `key` names. */
function showRead(v: VisualInput, key: string, values: FormatInfo[], caret: boolean) {
    v.state.formats = values;
    v.state.formatKey = key;
    const facts = WRAPPERS.map((mark, wrapper) => [mark, fact(values[wrapper]!)]);
    v.deps.showFormats(
        { state: 'ready', caret, ...(Object.fromEntries(facts) as Record<Mark, FormatFact>) },
        false,
    );
}

/** Shows the marks of the text typed next at the page's caret, once the caret is read: each can be
 * turned on or off for it. What was read last stays shown until then. */
function showCaret(v: VisualInput) {
    const text = v.deps.caretText();
    if (text === undefined) return;
    if (!text) return showNone(v);
    const marks = text.marks ?? 0;
    const values = WRAPPERS.map((_, wrapper) => ({
        state: marks & (1 << wrapper) ? 2 : 1,
        on: true,
        off: true,
        reason: 0,
    }));
    showRead(v, selectionKey(v), values, true);
}

/** The page's caret is read, and of what is chosen there `chosen` changes the text typed next: that
 * stays chosen. */
export function caretRead(v: VisualInput, chosen: readonly TypedFormat[]) {
    const selection = selectionCommand(v);
    if (!selection) return;
    holdFormats(v, selection.target, chosen);
    showCaret(v);
}

/** Drops what is chosen at the page's caret: the text typed next there is as the text round it. */
export function dropFormats(v: VisualInput) {
    v.state.caretFormats = null;
    void v.deps.readCaret();
}

/** Runs a command that may choose at the page's caret: Escape pressed there meanwhile gives up what
 * it chooses. */
export async function choosing<T>(v: VisualInput, run: () => Promise<T>) {
    const choice = (v.state.choosing = { givenUp: false });
    try {
        return await run();
    } finally {
        if (v.state.choosing === choice) v.state.choosing = null;
        if (choice.givenUp) dropFormats(v);
    }
}

/** The text goes on at the caret, though a menu or a button was used: it takes the keyboard, unless
 * the person has gone to a field since the format was chosen, when `held` had it. */
export function goOn(v: VisualInput, held: Element | null) {
    const p = preview(v);
    if (keyboardOnPage(v) || document.activeElement === held) p?.focusInput(p.publication);
}

/** Reads the formats for showing again once the session is free: a read its work put off (a page
 * installed while it reads, a selection moved meanwhile) is never dropped. A command's own read
 * waits its turn instead (refreshFormats). */
function later(v: VisualInput) {
    const { state, deps } = v;
    if (state.formatsLater) return;
    state.formatsLater = true;
    void deps.session.turn().then(() => {
        state.formatsLater = false;
        return refreshFormats(v);
    });
}

/** Shows the selection's format states: a range's read in the host slot, a caret's from its
 * reading, which follows the caret by itself. Where a command asks for them (`now`), the read
 * waits its turn for the slot, whatever read took it first, never skipped. */
export async function refreshFormats(v: VisualInput, now = false) {
    const { state, deps } = v;
    const selection = selectionCommand(v),
        key = selectionKey(v);
    if (!selection || !key || (!selection.visual && selection.from === selection.to))
        return showNone(v);
    if (atCaret(v, selection)) {
        if (now) await deps.readCaret();
        return showCaret(v);
    }
    // A range in Source is read from the pages of its revision, once they have come.
    if (deps.session.current!.preview !== 'current') return showUnread(v);
    if (key === state.formatKey) return;
    // A read for showing the states gives way to one in flight and is made once the session is
    // free; the one a command asks for (`now`) waits its turn for the slot.
    if (!now && (deps.session.querying || deps.session.busy)) return later(v);
    showUnread(v);
    await readShown(v, key);
}

async function readShown(v: VisualInput, key: string) {
    const { deps } = v;
    try {
        const values = await readFormats(v, key);
        if (values) showRead(v, key, values, false);
    } catch (error) {
        deps.message(shown(error));
    } finally {
        if (key !== selectionKey(v)) queueMicrotask(() => void refreshFormats(v));
    }
}

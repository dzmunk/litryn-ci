// The selection a format command applies to, on the page or in the source, and its format
// states: Strong, Emphasis, Strike and Underline read from the worker for the shell's format
// buttons.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { MESSAGES } from '../messages/catalogue';
import type { FormatInfo } from '../protocol';
import { type MessageKey, say, shown } from '../messages/say';
import type { FormatFact } from '../state/slices';
import { formatsAt, holdFormats } from './caret_formats';
import { type VisualInput, keyboardOnPage, preview } from './visual_input_state';

/** The selection a format command names, or null without a current one. */
export function selectionCommand(v: VisualInput) {
    const { deps } = v;
    if (!deps.session.current || !deps.publication.upToDate() || !deps.source.ready) return null;
    if (deps.onPage()) {
        const p = preview(v),
            target = p?.commandSelection(p.publication);
        return target ? { visual: true, target, from: 0, to: 0 } : null;
    }
    const { from, to } = deps.source.selection();
    return { visual: false, target: Array(10).fill('0') as string[], from, to };
}

/** The story the page's caret or range is in, '' when the page holds none. */
export function selectionStory(v: VisualInput) {
    if (!v.deps.onPage() || !v.deps.publication.upToDate()) return '';
    return preview(v)?.selectionState().story ?? '';
}

/** Whether `selection` is the page's caret, a range of nothing. */
const atCaret = (v: VisualInput, selection: ReturnType<typeof selectionCommand>) =>
    !!selection?.visual && !!preview(v)?.selectionState().nativeSelection?.collapsed;

/** The selection's identity: its document, revision and range, and for a caret the typing run
 * text typed there would join, whose formatting may be the one a deletion just took away. */
export function selectionKey(v: VisualInput) {
    const selection = selectionCommand(v),
        { current, sourceBoundary } = v.deps.session;
    return selection && current
        ? JSON.stringify([
              current.document,
              current.revision,
              selection,
              ...(atCaret(v, selection) ? [sourceBoundary] : []),
          ])
        : '';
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

/** The wrappers the shell's format buttons show: Strong, Emphasis, Strike and Underline. */
const SHOWN = (['strong', 'emphasis', 'strike', 'underline'] as const).map((name) =>
    WRAPPERS.indexOf(name),
);

/** The state of one wrapper at the selection, as the worker answers it: at a caret, of the text
 * typed there next, the formats turned there included. Null when it refuses. */
export async function readFormat(v: VisualInput, wrapper: number) {
    const { deps } = v;
    const selection = selectionCommand(v)!,
        caret = atCaret(v, selection);
    const result = await deps.post('format-state', {
        document: deps.session.current!.document,
        revision: deps.session.current!.revision,
        kind: 'format',
        ...selection,
        wrapper,
        state: 1,
        ...(caret ? { typing: deps.session.sourceBoundary + 1 } : {}),
    });
    if (result.status)
        return { state: 0, on: false, off: false, reason: result.status } as FormatInfo;
    const turned = caret && formatsAt(v, selection.target) & (1 << wrapper);
    return turned ? { ...result.format, state: 3 - result.format.state } : result.format;
}

/** The states of each wrapper by its number, or null once the selection has moved on. */
async function readFormats(v: VisualInput, key: string) {
    const values: FormatInfo[] = [];
    for (const wrapper of SHOWN) {
        if (key !== selectionKey(v)) return null;
        values[wrapper] = await readFormat(v, wrapper);
    }
    return key === selectionKey(v) ? values : null;
}

/** Shows the states read, or turned, at the selection. */
function showRead(v: VisualInput) {
    const { state, deps } = v;
    const [strong, emphasis, strike, underline] = SHOWN.map((w) => fact(state.formats[w]!));
    deps.showFormats(
        {
            state: 'ready',
            caret: atCaret(v, selectionCommand(v)),
            strong: strong!,
            emphasis: emphasis!,
            strike: strike!,
            underline: underline!,
        },
        false,
    );
}

const SUPERSCRIPT = WRAPPERS.indexOf('superscript'),
    SUBSCRIPT = WRAPPERS.indexOf('subscript');

/** The text goes on at the caret, though a menu or a button was used: it takes the keyboard, unless
 * the person has gone to a field since the format was chosen, when `held` had it. */
function goOn(v: VisualInput, held: Element | null) {
    const p = preview(v);
    if (keyboardOnPage(v) || document.activeElement === held) p?.focusInput(p.publication);
}

/** Turns `wrapper`, whose state was read as `shown`, on or off for the text typed next, and
 * whether the selection is the page's caret, where it can be turned. A script takes the other
 * one's place. `held` had the keyboard when it was chosen. */
export function turnAtCaret(
    v: VisualInput,
    wrapper: number,
    shown: FormatInfo,
    held: Element | null,
) {
    const selection = selectionCommand(v);
    if (!selection || !atCaret(v, selection)) return false;
    const { state } = v,
        bit = 1 << wrapper,
        bits = formatsAt(v, selection.target);
    if (wrapper === SUPERSCRIPT || wrapper === SUBSCRIPT) {
        const other = 1 << (SUPERSCRIPT + SUBSCRIPT - wrapper),
            // Turned over the other one it is on, whatever the text has.
            own = bits & other ? (shown.state === 2 ? 0 : bit) : (bits & bit) ^ bit;
        holdFormats(v, selection.target, (bits & ~other & ~bit) | own);
        goOn(v, held);
        return true;
    }
    holdFormats(v, selection.target, bits ^ bit);
    state.formats = state.formats.slice();
    state.formats[wrapper] = { ...shown, state: 3 - shown.state };
    showRead(v);
    goOn(v, held);
    return true;
}

/** How long a caret stands before its format states are read, in milliseconds: a caret key held
 * reads them once, where it stops. */
const CARET_STANDS_MS = 120;

/** A caret's states are read once it stands and typing rests (EDITOR_APP "The caret"): what is
 * shown meanwhile is what was read, or turned, last. None is read while an object is chosen: a
 * press on one that comes during a read waits for it, and a quick drag would be over by then. */
function readWhenStanding(v: VisualInput) {
    const { state, deps } = v;
    if (state.caretRead) clearTimeout(state.caretRead);
    state.caretRead = setTimeout(() => {
        state.caretRead = null;
        if (!deps.rest.typing && !deps.objectChosen() && atCaret(v, selectionCommand(v)))
            void readShown(v);
    }, CARET_STANDS_MS);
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

/** Reads the selection's format states in the host slot; the store shows them. A caret's wait
 * until it stands, unless a command asks for them (`now`): its read waits its turn for the slot,
 * whatever read took it first, never skipped. */
export async function refreshFormats(v: VisualInput, now = false) {
    const { state, deps } = v;
    const selection = selectionCommand(v),
        key = selectionKey(v),
        caret = atCaret(v, selection);
    if (!selection || !key || (!selection.visual && selection.from === selection.to)) {
        state.formatKey = '';
        deps.showFormats({ state: 'none' }, false);
        return;
    }
    if (caret && !now) {
        if (key !== state.formatKey) readWhenStanding(v);
        return;
    }
    if (key === state.formatKey) return;
    // A read for showing the states gives way to one in flight and is made once the session is
    // free; the one a command asks for (`now`) waits its turn for the slot.
    if (!now && (deps.session.querying || deps.session.busy)) return later(v);
    // What is shown is no longer the states read last: a read of them again is not skipped.
    if (!caret) {
        state.formatKey = '';
        deps.showFormats({ state: 'busy' }, false);
    }
    await readShown(v, now);
}

async function readShown(v: VisualInput, now = false) {
    const { state, deps } = v,
        key = selectionKey(v);
    if (key === state.formatKey) return;
    if (!now && (deps.session.querying || deps.session.busy)) return later(v);
    try {
        const values = await deps.session.ask(() => readFormats(v, key));
        if (!values) return;
        state.formats = values;
        state.formatKey = key;
        showRead(v);
    } catch (error) {
        deps.message(shown(error));
    } finally {
        if (key !== selectionKey(v)) queueMicrotask(() => void refreshFormats(v));
    }
}

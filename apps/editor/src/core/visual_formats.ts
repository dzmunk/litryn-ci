// The selection a format command applies to, on the page or in the source, and its format
// states: Strong, Emphasis, Strike and Underline read from the worker for the shell's format
// buttons.
import { MESSAGES } from '../messages/catalogue';
import type { FormatInfo } from '../protocol';
import { type MessageKey, say, shown } from '../messages/say';
import type { FormatFact } from '../state/slices';
import { type VisualInput, preview } from './visual_input_state';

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

/** The selection's identity: its document, revision and range. */
export function selectionKey(v: VisualInput) {
    const selection = selectionCommand(v),
        current = v.deps.session.current;
    return selection && current
        ? JSON.stringify([current.document, current.revision, selection])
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
const WRAPPERS = [0, 1, 2, 5] as const;

/** The states of each wrapper by its number, or null once the selection has moved on. */
async function readFormats(v: VisualInput, key: string) {
    const { deps } = v;
    const selection = selectionCommand(v)!;
    const values: FormatInfo[] = [];
    for (const wrapper of WRAPPERS) {
        if (key !== selectionKey(v)) return null;
        const result = await deps.post('format-state', {
            document: deps.session.current!.document,
            revision: deps.session.current!.revision,
            kind: 'format',
            ...selection,
            wrapper,
            state: 1,
        });
        values[wrapper] = result.status
            ? { state: 0, on: false, off: false, reason: result.status }
            : result.format;
    }
    return key === selectionKey(v) ? values : null;
}

/** Reads the selection's format states in the host slot; the store shows them. */
export async function refreshFormats(v: VisualInput) {
    const { state, deps } = v;
    const selection = selectionCommand(v),
        key = selectionKey(v);
    const collapsed =
        selection &&
        (selection.visual
            ? preview(v)?.selectionState().nativeSelection?.collapsed
            : selection.from === selection.to);
    if (!selection || !key || collapsed) {
        state.formatKey = '';
        deps.showFormats({ state: 'none' }, false);
        return;
    }
    if (deps.session.querying || deps.session.busy || key === state.formatKey) return;
    deps.showFormats({ state: 'busy' }, false);
    try {
        const values = await deps.session.ask(() => readFormats(v, key));
        if (!values) return;
        state.formats = values;
        state.formatKey = key;
        const [strong, emphasis, strike, underline] = WRAPPERS.map((w) => fact(values[w]!));
        deps.showFormats(
            {
                state: 'ready',
                strong: strong!,
                emphasis: emphasis!,
                strike: strike!,
                underline: underline!,
            },
            false,
        );
    } catch (error) {
        deps.message(shown(error));
    } finally {
        if (key !== selectionKey(v)) queueMicrotask(() => void refreshFormats(v));
    }
}

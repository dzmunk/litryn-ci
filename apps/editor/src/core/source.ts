// The source projection service: the CodeMirror view of the acknowledged source, which the
// session drives with the worker's changes (`SessionSource`) and the commands edit as the person's
// own input (`CommandSource`). Its edits and compositions become the session's source intentions.
import { openSearchPanel } from '@codemirror/search';
import type { ChangeSet, ChangeSpec, Text } from '@codemirror/state';
import { EditorView } from '@codemirror/view';
import type { Problem, SourceChange } from '../protocol';
import type { SessionSource } from './session';
import { installComposition } from './source_composition';
import { problemName } from './problem_names';
import { atomsIn, atomsUpdate, type SourceAtoms } from './source_atoms';
import { showAhead, takeBack } from './source_held';
import { problemUpdate } from './source_problems';
import {
    atCaret,
    type Projection,
    type SourceDeps,
    remote,
    writtenObject,
} from './source_projection';
import { makeState, position } from './source_state';

export type { SourceDeps, SourceViews } from './source_projection';

export interface SourceService extends SessionSource {
    /** The view, from the first connection. */
    readonly view: EditorView;
    /** The text shown. */
    text(): string;
    /** The source a download keeps: the text before a composition in progress, with what is shown
     * ahead of its turn. */
    draft(): string;
    /** The changes to the session's text and what is queued that show it, or null. */
    ahead(): ChangeSet | null;
    /** An edit made as the person's own input, one Undo step; the caret goes to `caret` when
     * given. `here`: it is made at Source's selection, which Undo returns to, whichever pane the
     * person works in. `written`: where the call of the object in text it writes starts, in the
     * text after it, which its acknowledgement names (`object-written`). */
    edit(
        changes: ChangeSpec,
        caret: number | undefined,
        userEvent: string,
        here?: boolean,
        written?: number,
    ): void;
    /** Selects the range and scrolls it into view, behind what waits here unless it is a command's
     * `own`, for the edit it makes there. */
    show(from: number, to: number, own?: boolean): void;
    /** The text's atoms, three numbers each: unit, then first byte and length in the acknowledged
     * source (core/source_atoms.ts). */
    atoms(): number[];
    /** Opens the find bar, with replacing when asked. */
    find(replace: boolean): void;
}

const encoder = new TextEncoder();

function changes(set: ChangeSet) {
    const items: SourceChange[] = [];
    let bytes = 0;
    set.iterChanges((from, to, _a, _b, insert) => {
        const text = insert.toString();
        bytes += encoder.encode(text).length;
        items.push({ from, to, text });
    });
    return { items, bytes };
}

/** The view's text replaced whole by the worker's, the selection kept within it. */
function replace(view: EditorView, text: string) {
    const { anchor, head } = view.state.selection.main;
    view.dispatch({
        changes: { from: 0, to: view.state.doc.length, insert: text },
        annotations: remote.of(true),
        selection: { anchor: Math.min(anchor, text.length), head: Math.min(head, text.length) },
    });
}

/** Whether `element`'s window lost the keyboard (to another window, a dialog of the system) and
 * has not had the person's press or key since: a focus its return gives back is no caret the
 * person placed. */
function windowAway(element: HTMLElement) {
    const win = element.ownerDocument.defaultView;
    let away = false;
    win?.addEventListener('blur', () => (away = true));
    const acted = () => void (away = false);
    for (const type of ['pointerdown', 'keydown']) win?.addEventListener(type, acted, true);
    return { away: () => away, acted };
}

/** Draws problems as the source's marks, once in the text they were found in. Each is titled
 * `Problem N` until the problems' texts arrive, then drawn again with them, unless the text or its
 * problems are others by then. */
function problemMarker(view: () => EditorView) {
    let marked: readonly Problem[] = [],
        text: Text | undefined;
    const drawn = (problems: readonly Problem[]) =>
        marked === problems && view().state.doc === text;
    const draw = () =>
        view().dispatch({ effects: problemUpdate.of(marked), annotations: remote.of(true) });
    return (problems: readonly Problem[]) => {
        if (drawn(problems)) return;
        marked = problems;
        text = view().state.doc;
        draw();
        if (problems.length) problemName(problems[0]!, () => drawn(problems) && draw());
    };
}

/** CodeMirror measures both ends of a press, one on each side of focusing its content.
 * Focus can restore the position of the last scroll event while a newer scroll is already
 * on screen. Keep the point under this press fixed through focus. CodeMirror still owns
 * the selection, including Shift and any drag that follows. */
function keepPress(p: Projection, view: EditorView) {
    const { contentDOM, scrollDOM } = view;
    let at: { left: number; top: number } | undefined;
    contentDOM.addEventListener(
        'mousedown',
        (event) => {
            if (event.isTrusted && event.button === 0 && !p.composing && !view.hasFocus)
                at = { left: scrollDOM.scrollLeft, top: scrollDOM.scrollTop };
        },
        true,
    );
    contentDOM.addEventListener('focusin', () => {
        if (!at) return;
        scrollDOM.scrollLeft = at.left;
        scrollDOM.scrollTop = at.top;
    });
    // The press reaches the outer editor after CodeMirror handles it on the content.
    view.dom.addEventListener('mousedown', () => {
        at = undefined;
    });
}

/** Focus in the editor gives Source the keyboard even when the window itself has no focus
 * (CodeMirror then reports no focus change), and its caret is where commands act; the person's
 * focusing it (not the editor's own, `focusing`) makes its caret the subject. Firefox sends no
 * focus event at all to a window without focus, so a press or a key in Source gives it the
 * keyboard too. */
function holdKeyboard(p: Projection, content: HTMLElement, focusing: () => boolean) {
    const { away, acted } = windowAway(content);
    content.addEventListener('focusin', () => {
        p.deps.focused();
        if (!focusing() && !away()) queueMicrotask(() => p.deps.caretMoved());
    });
    for (const type of ['pointerdown', 'keydown'])
        content.addEventListener(type, () => p.deps.focused(), true);
    return acted;
}

/** What the session drives: the worker's changes, never the person's. The problem marks of a
 * source acknowledged while the person types are drawn once typing rests, so none flickers by the
 * caret meanwhile. */
function sessionSide(p: Projection, view: () => EditorView) {
    let held: readonly Problem[] | null = null;
    // The editor's own focus (Show in Source, a command's) is no caret the person placed.
    let focusing = false;
    let acted = () => {};
    const mark = problemMarker(view);
    p.deps.rest.onRest(() => {
        if (held && p.view) mark(held);
        held = null;
    });
    return {
        create(text: Text) {
            p.view = new EditorView({ state: makeState(p, text), parent: p.deps.host });
            keepPress(p, p.view);
            acted = holdKeyboard(p, p.view.contentDOM, () => focusing);
            installComposition(p);
        },
        doc: () => view().state.doc,
        text: () => view().state.doc.toString(),
        changes,
        applyRemote: (set: ChangeSet) =>
            view().dispatch({ changes: set, annotations: remote.of(true) }),
        reset(text: Text) {
            p.dispose();
            p.held.length = 0;
            p.ahead = null;
            view().setState(makeState(p, text));
            installComposition(p);
        },
        replace: (text: string) => replace(view(), text),
        selection: () => view().state.selection.main,
        select: (from: number, to: number) =>
            view().dispatch({
                selection: { anchor: from, head: to },
                annotations: remote.of(true),
            }),
        showProblems(problems: readonly Problem[]) {
            held = p.deps.rest.typing ? problems : null;
            if (!held) mark(problems);
        },
        reveal: (from: number) =>
            view().dispatch({ effects: EditorView.scrollIntoView(from, { y: 'nearest' }) }),
        focus(person = false) {
            focusing = !person;
            // A key pressed in the page's frame (F6) is no key of this window.
            if (person) acted();
            try {
                p.view!.focus();
            } finally {
                focusing = false;
            }
        },
        dispose: () => p.dispose(),
        position: () => position(p),
    };
}

/** The atoms the session gives (core/source_atoms.ts), and those the text holds now. */
function atomSide(view: () => EditorView) {
    return {
        showAtoms: (atoms: SourceAtoms) =>
            view().dispatch({ effects: atomsUpdate.of(atoms), annotations: remote.of(true) }),
        atoms: () => atomsIn(view().state, 0, view().state.doc.length),
    };
}

/** Where a place shown in Source stands: the middle of the view, its line from the start. */
const MIDDLE = { y: 'center', x: 'start' } as const;

/** What the commands do: edits as the person's own input. */
function commandSide(p: Projection, view: () => EditorView) {
    return {
        draft() {
            showAhead(p);
            return (p.composing && p.start ? p.start : p.view!.state).doc.toString();
        },
        ahead() {
            showAhead(p);
            return p.ahead?.changes ?? null;
        },
        edit(
            set: ChangeSpec,
            caret: number | undefined,
            userEvent: string,
            here = false,
            written?: number,
        ) {
            view().dispatch({
                changes: set,
                ...(caret === undefined ? {} : { selection: { anchor: caret } }),
                userEvent,
                annotations: [
                    atCaret.of(here),
                    ...(written === undefined ? [] : [writtenObject.of(written)]),
                ],
            });
        },
        show(from: number, to: number, own = false) {
            view().dispatch({
                selection: { anchor: from, head: to },
                effects: EditorView.scrollIntoView(from, own ? { y: 'nearest' } : MIDDLE),
                annotations: own ? [atCaret.of(true)] : [],
            });
        },
        find(replacing: boolean) {
            openSearchPanel(view());
            if (replacing) p.deps.views.openReplace(view());
        },
    };
}

export function createSourceService(deps: SourceDeps): SourceService {
    // The build enables CodeMirror's EditContext manager when explicitly requested (the audited
    // patch of apps/editor/codemirror-context.mjs); Firefox stays on its contenteditable adapter.
    (EditorView as typeof EditorView & { EDIT_CONTEXT: boolean }).EDIT_CONTEXT = true;
    const p: Projection = {
        deps,
        view: null,
        composing: false,
        draft: null,
        start: null,
        key: null,
        typing: 2,
        held: [],
        going: false,
        ahead: null,
        showing: false,
        dispose: () => {},
    };
    // What reads the source or changes it does so without what is shown ahead of its turn.
    const view = () => {
        takeBack(p);
        return p.view!;
    };
    return {
        ...sessionSide(p, view),
        ...commandSide(p, view),
        ...atomSide(view),
        get ready() {
            return !!p.view;
        },
        get composing() {
            return p.composing;
        },
        get view() {
            return view();
        },
    };
}

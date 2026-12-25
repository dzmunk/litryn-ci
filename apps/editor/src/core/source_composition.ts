// Source preedit is a pending CodeMirror transaction chain, never a native source command
// (EDITOR_APP "Composition and platform input"). Terminal protocols are observed independently of
// the visual sink. No current DOM/EditContext text is read to infer the final payload.
import { say } from '../messages/say';
import { placesOf, remote, type Projection } from './source_projection';

const encoder = new TextEncoder();

type Content = HTMLElement & { editContext?: EventTarget };

/** One installation's listeners and what the composition in progress has seen. */
interface Composing {
    readonly p: Projection;
    readonly content: Content;
    readonly surface: EventTarget;
    readonly document: string | undefined;
    readonly signal: AbortSignal;
    candidate: string;
    fresh: boolean;
    terminal: boolean;
    ended: string;
    token: number;
}

const valid = (value: string) =>
    typeof value === 'string' &&
    value.length <= 65536 &&
    value.isWellFormed() &&
    !value.includes('\0') &&
    encoder.encode(value).length <= 65536;

const associated = (c: Composing) =>
    c.p.deps.session.current?.document === c.document &&
    c.p.view?.contentDOM === c.content &&
    c.content.ownerDocument.hasFocus() &&
    c.content.ownerDocument.activeElement === c.content;

function begin(c: Composing, event: Event) {
    const { p } = c,
        { deps } = p;
    if (!event.isTrusted || !associated(c)) return;
    if (p.composing) {
        cancel(c);
        return;
    }
    const { busy, giving, pending, following } = deps.session;
    if (busy || giving || pending.length || following.length || deps.input.active) {
        deps.message(say('session.typing-backlog'));
        return;
    }
    c.token++;
    p.composing = true;
    p.start = p.view!.state;
    p.draft = null;
    c.candidate = c.ended = '';
    c.fresh = c.terminal = false;
    deps.publication.retire();
    deps.status();
}

function cancel(c: Composing) {
    const { p } = c;
    if (!p.composing) return;
    c.token++;
    const start = p.start;
    p.composing = false;
    p.draft = p.start = null;
    if (start && p.view)
        p.view.dispatch({
            changes: { from: 0, to: p.view.state.doc.length, insert: start.doc },
            selection: start.selection,
            annotations: remote.of(true),
        });
    p.deps.status();
    void p.deps.session.pump();
}

function complete(c: Composing) {
    const { p } = c;
    if (!p.composing || !associated(c)) {
        cancel(c);
        return;
    }
    const changes = p.draft,
        places = p.start && p.view && placesOf(p.start, p.view.state);
    p.composing = false;
    p.draft = p.start = null;
    if (changes) p.deps.session.queueSource(changes, '', 0, places ?? undefined);
    p.deps.status();
    void p.deps.session.pump();
}

function scheduleComplete(c: Composing) {
    const captured = c.token;
    queueMicrotask(() => {
        if (captured === c.token) complete(c);
    });
}

/** EditContext reports the text and its formats; the composition ends on its terminal text. */
function listenEditContext(c: Composing) {
    const { p, surface, signal } = c;
    surface.addEventListener(
        'textupdate',
        (event: Event) => {
            const e = event as Event & { text: string };
            if (!p.composing || !e.isTrusted) return;
            if (!valid(e.text)) {
                cancel(c);
                return;
            }
            c.candidate = e.text;
            c.fresh = !!c.candidate;
            c.terminal = false;
        },
        { signal },
    );
    surface.addEventListener(
        'textformatupdate',
        (event: Event) => {
            const e = event as Event & { getTextFormats: () => unknown[] };
            if (p.composing && e.isTrusted && c.fresh) c.terminal = e.getTextFormats().length === 0;
        },
        { signal },
    );
    surface.addEventListener(
        'compositionend',
        (event: Event) => {
            const e = event as CompositionEvent;
            if (!p.composing) return;
            if (
                e.isTrusted &&
                c.fresh &&
                c.terminal &&
                e.data === c.candidate &&
                valid(c.candidate)
            )
                scheduleComplete(c);
            else cancel(c);
        },
        { signal },
    );
}

/** A contenteditable ends with compositionend, then the input that inserts the same text. */
function listenContentEditable(c: Composing) {
    const { p, surface, signal } = c;
    surface.addEventListener(
        'compositionend',
        (event: Event) => {
            const e = event as CompositionEvent;
            if (!p.composing) return;
            if (e.isTrusted && e.data && valid(e.data)) c.ended = e.data;
            else cancel(c);
        },
        { signal },
    );
    surface.addEventListener(
        'input',
        (event: Event) => {
            const e = event as InputEvent;
            if (
                p.composing &&
                c.ended &&
                e.isTrusted &&
                !e.isComposing &&
                e.inputType === 'insertCompositionText' &&
                e.data === c.ended
            )
                scheduleComplete(c);
        },
        { signal },
    );
}

/** Escape, leaving the content or the page cancels; a press elsewhere is refused meanwhile. */
function listenInterruptions(c: Composing) {
    const { p, content, signal } = c;
    content.addEventListener(
        'keydown',
        (event) => {
            if (event.key === 'Escape' && p.composing) cancel(c);
        },
        { signal },
    );
    content.addEventListener('blur', () => cancel(c), { signal });
    window.addEventListener('pagehide', () => cancel(c), { signal });
    content.ownerDocument.addEventListener(
        'pointerdown',
        (event) => {
            if (!p.composing) return;
            event.preventDefault();
            event.stopImmediatePropagation();
            p.deps.message(say('editor.composing'));
        },
        { capture: true, signal },
    );
}

/** Observes source compositions on the view's content until the projection is disposed. */
export function installComposition(p: Projection) {
    const listeners = new AbortController();
    p.dispose = () => listeners.abort();
    const content = p.view!.contentDOM as Content;
    const c: Composing = {
        p,
        content,
        surface: content.editContext || content,
        document: p.deps.session.current?.document,
        signal: listeners.signal,
        candidate: '',
        fresh: false,
        terminal: false,
        ended: '',
        token: 0,
    };
    c.surface.addEventListener('compositionstart', (event) => begin(c, event), {
        signal: c.signal,
    });
    if (content.editContext) listenEditContext(c);
    else listenContentEditable(c);
    listenInterruptions(c);
}

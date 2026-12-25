// The core services, each created with its typed dependencies on the others and on the views that
// show what they report (docs/EDITOR_APP.md "Layers and dependency direction"). They
// refer to one another through `Parts`, filled in creation order: a service reads another only
// once the editor runs, never while it is created.
import type { Registry } from '../commands/registry';
import { declaredIn, parseCommandSchema } from '../edits/command_schema';
import { createFilesService, type FilesService } from '../core/files';
import { createLoadCaret, type LoadCaret } from '../core/load_caret';
import { createProblemMarks, type ProblemMarks } from '../core/problem_marks';
import { createPublicationService, type PublicationService } from '../core/publication';
import { createQueriesService, type QueriesService } from '../core/queries';
import type { ChosenInText } from '../core/text_objects_reading';
import type { RecoveryService } from '../core/recovery';
import { createSessionService, type SessionService } from '../core/session';
import { createSourceService, type SourceService, type SourceViews } from '../core/source';
import { createTypingRest, type TypingRest } from '../core/typing_rest';
import type { StageTiming } from '../core/stage_timing';
import { createVisualInputService, type VisualInputService } from '../core/visual_input';
import type { Hosts } from '../editor_ports';
import type { PageMargins } from '../native_bridge';
import type { TypedFormat } from '../protocol';
import type { Events } from '../state/events';
import type { Formats, InTextSubject, ModelState, SourceFormat, TextObject } from '../state/slices';
import type { Writer } from '../state/store';
import { ConnectionLost, refusal, shown } from '../messages/say';
import { tabStorage } from '../state/preferences';
import { createTransport, type Transport } from '../transport';
import type { Ui } from '../ui';
import { loadPart } from '../state/code_parts';

export interface Parts {
    rest: TypingRest;
    source: SourceService;
    publication: PublicationService;
    input: VisualInputService;
    files: FilesService;
    transport: Transport;
    session: SessionService;
    queries: QueriesService;
    recovery: Pick<RecoveryService, 'checkpoint'>;
    marks: ProblemMarks;
    caret: LoadCaret;
}

/** What the root gives the services: its elements and events, and the views they report to. */
interface ServiceRoot {
    readonly hosts: Hosts;
    readonly events: Events;
    readonly stageTiming: StageTiming;
    /** The `model` slice's writer, the queries' own. */
    readonly model: Writer<ModelState>;
    /** The source pane's own views (`ui/source/`) the projection renders with. */
    readonly sourceViews: SourceViews;
    /** The shell's legacy owner, created before the services. */
    ui(): Ui;
    commands(): Registry;
    declarations(): SourceFormat;
    showFormats(formats: Formats, chosen?: boolean): void;
    /** The source caret moved with Source holding the keyboard: its text is the subject, and
     * the typography Properties for text shows is read for it. */
    showSourceCaret(): void;
    /** Whether Source's text is the subject: the person's caret or range there. */
    sourceSubject(): boolean;
    /** Page `page`'s size and margins, from the publishing graph read; null before. */
    pageMargins(page: number): PageMargins | null;
    /** The object in text chosen, kept that of each reading of the objects. */
    readonly inText: ChosenInText & {
        choose(o: InTextSubject | null): void;
        objects(): readonly TextObject[] | null;
    };
}

function createSource(root: ServiceRoot, parts: Parts) {
    return createSourceService({
        get host() {
            return root.hosts.source;
        },
        get session() {
            return parts.session;
        },
        publication: { retire: () => parts.publication.retire() },
        input: {
            get active() {
                return parts.input.continuation.active;
            },
            behind: (run) => parts.input.behind(run),
            refreshFormats: () => parts.input.refreshFormats(),
        },
        views: root.sourceViews,
        stepHistory: (redo) => void root.commands().run(redo ? 'edit.redo' : 'edit.undo'),
        focused() {
            root.ui().activePane = 'source';
            parts.input.leave();
        },
        caretMoved() {
            parts.input.leave();
            root.showSourceCaret();
        },
        get rest() {
            return parts.rest;
        },
        message: (text, kind) => root.ui().message(text, kind),
        showPosition: (text) => root.ui().statusText('source-position', text),
        status: () => root.ui().status(),
    });
}

function createPublication(root: ServiceRoot, parts: Parts) {
    const session = () => parts.session;
    return createPublicationService({
        get preview() {
            return root.hosts.preview;
        },
        session: {
            current: () => session().current,
            hasPending: () => session().pending.length > 0,
            busy: () => session().busy || session().changing > 0,
            disconnected: () => session().disconnected,
            composing: () => parts.source.composing,
        },
        continuation: {
            get active() {
                return parts.input.continuation.active;
            },
            get pending() {
                return parts.input.continuation.pending;
            },
        },
        loadCaret: { place: (win) => parts.caret.place(win) },
        stageTiming: root.stageTiming,
        fitPane: () => root.ui().fitPane(),
        applyZoom: (target, keepCaret) => root.ui().applyZoom(target, keepCaret),
        message: (text, kind) => root.ui().message(text, kind),
        status: () => {
            root.ui().status();
            parts.marks.draw();
        },
        refreshFormats: () => parts.input.refreshFormats(),
        continueVisual: () => parts.input.continueVisual(),
    });
}

function createInput(root: ServiceRoot, parts: Parts) {
    return createVisualInputService({
        get session() {
            return parts.session;
        },
        get publication() {
            return parts.publication;
        },
        get source() {
            return parts.source;
        },
        rest: parts.rest,
        onPage: () => root.ui().activePane === 'document',
        readCaret: () => parts.queries.paragraph(),
        caretText: () => parts.queries.paragraphHeld()?.text,
        inText: { ...root.inText, read: () => parts.queries.textObjects() },
        takePage: () => (root.ui().activePane = 'document'),
        moved: () => parts.caret.moved(),
        shortcut: (event) => root.ui().shortcut(event),
        history: (redo) => void root.commands().run(redo ? 'edit.redo' : 'edit.undo'),
        problem: (invocation, x, y) => parts.marks.open(invocation, x, y),
        pageMargins: (page) => root.pageMargins(page),
        marginTyped: (publication, page, field, text) =>
            root.commands().run('page.type-margin', { publication, page, field, text }),
        ask: (route, body) => parts.transport.ask(route, body),
        showFormats: (formats, chosen) => root.showFormats(formats, chosen),
        message: (text, kind) => root.ui().message(text, kind),
        status: () => root.ui().status(),
    });
}

function createFiles(root: ServiceRoot, parts: Parts) {
    const session = () => parts.session;
    return createFilesService({
        hosts: root.hosts,
        session: {
            current: () => session().current,
            host: () => session().host,
            busy: () => session().busy,
            querying: () => session().querying,
            setBusy: (busy) => (session().busy = busy),
            turn: () => session().turn(),
            pending: () => session().pending,
            giving: () => session().giving,
            lost: () => session().disconnected,
            unjoined: () => session().unjoined,
            unanswered: () => session().unanswered,
            composing: () => parts.source.composing,
            discardPending() {
                session().pending = [];
                session().pendingBytes = 0;
            },
            post: (route, body) => parts.transport.post(route, body),
            adopt: (next, replaceSource) => session().adopt(next, replaceSource),
            command: (kind, extra) => session().command(kind, extra),
            sourceBarrier: () => session().sourceBarrier(),
            captureProject: (document, revision, snapshot) =>
                session().captureProject(document, revision, snapshot),
            scheduleRender: () => session().scheduleRender(),
            pump: () => session().pump(),
        },
        get continuation() {
            return parts.input.continuation;
        },
        draft: () => parts.source.draft(),
        ahead: () => parts.source.ahead(),
        loadBegins: () => parts.caret.begin(),
        retire: () => parts.publication.retire(),
        checkpoint: (snapshot) => parts.recovery.checkpoint(snapshot),
        message: (text, kind) => root.ui().message(text, kind),
        status: () => root.ui().status(),
    });
}

function createSession(root: ServiceRoot, parts: Parts) {
    const { continuation } = parts.input;
    return createSessionService({
        source: parts.source,
        publication: parts.publication,
        input: {
            get active() {
                return continuation.active;
            },
            get holding() {
                return !!continuation.kept;
            },
            get onPage() {
                return root.ui().activePane === 'document';
            },
            interrupt: (reason) => parts.input.interrupt(reason),
            watchInput: () => parts.input.watchInput(),
            refreshFormats: () => parts.input.refreshFormats(),
            paragraphSet: () => parts.rest.commanded(),
            formatsOver: (revision) => parts.input.formatsOver(revision),
        },
        writer: parts.transport.writer,
        page: parts.transport.page,
        stageTiming: root.stageTiming,
        events: root.events,
        post: (route, body) => parts.transport.post(route, body),
        ask: (route, body) => parts.transport.ask(route, body),
        exchange: (body) => parts.transport.exchange(body),
        checkpoint: (snapshot) => parts.recovery.checkpoint(snapshot),
        declarations: () => root.declarations(),
        showSource: (open, focus) => root.ui().showSource(open, focus),
        message: (text, kind) => root.ui().message(text, kind),
        status: () => root.ui().status(),
    });
}

function pageInputIdle(parts: Parts) {
    return (
        !parts.input.continuation.active &&
        !parts.source.composing &&
        !parts.publication.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
    );
}

/** The page's text selection the typography reading is for, or Source's when its text is the
 * subject, and whether its input is done. */
function pageSelection(root: ServiceRoot, parts: Parts) {
    return {
        target() {
            const selection = parts.input.selectionCommand();
            if (!selection) return null;
            if (selection.visual) return selection.target;
            return root.sourceSubject()
                ? ['source', String(selection.from), String(selection.to)]
                : null;
        },
        idle: () => pageInputIdle(parts),
        typedAt: () => parts.rest.typedAt,
        caret: () => parts.input.caret(),
        keep: (chosen: readonly TypedFormat[]) => parts.input.caretRead(chosen),
        story() {
            if (!parts.input.selectionCommand()?.visual) return null;
            const preview = parts.publication.frame.contentWindow?.litrynPreview;
            return preview?.selectionState().story ?? null;
        },
    };
}

function createMarks(root: ServiceRoot, parts: Parts) {
    return createProblemMarks({
        frame: () => parts.publication.frame,
        rest: parts.rest,
        problems: () => parts.session.current?.problems ?? [],
        upToDate: () => parts.publication.upToDate(),
        source: {
            text: () => parts.source.text(),
            atoms: () => parts.source.atoms(),
            selection: () => parts.source.selection(),
            edit: (...edit) => parts.source.edit(...edit),
            show: (from, to) => parts.source.show(from, to),
            focus: () => parts.source.focus(),
        },
        sourceFocused: () => root.ui().activePane === 'source',
        revision() {
            const current = parts.session.current;
            return current?.artifact ? `${current.document}:${current.revision}` : null;
        },
        marksCurrent: () => parts.publication.upToDate() && pageInputIdle(parts),
        async loadOffer() {
            const { createProblemPopover } = await loadPart(
                () => import('../ui/canvas/problem_popover'),
            );
            return createProblemPopover(() => root.hosts.problemOffer);
        },
        report: (error) => root.ui().message(shown(error)),
        showSource: () => root.ui().showSource(true),
        declared: async () => {
            const reply = await parts.session.queryCommandSchema();
            return reply.commandSchema ? declaredIn(parseCommandSchema(reply.commandSchema)) : [];
        },
    });
}

/** Creates the services into `parts`, each after those it is created with. */
export function createServices(root: ServiceRoot, parts: Parts) {
    parts.rest = createTypingRest({
        root: () => root.hosts.root,
        page: () => parts.publication?.frame.contentWindow ?? null,
    });
    parts.source = createSource(root, parts);
    parts.publication = createPublication(root, parts);
    parts.input = createInput(root, parts);
    parts.files = createFiles(root, parts);
    parts.transport = createTransport({
        stageTiming: root.stageTiming,
        lost: (cause) => new ConnectionLost(cause),
        stale: () => refusal('editor.changed-meanwhile'),
        viewport: () => parts.publication?.viewport() ?? [0, 0],
    });
    parts.session = createSession(root, parts);
    parts.queries = createQueriesService({
        session: parts.session,
        page: pageSelection(root, parts),
        model: root.model,
        chosen: root.inText,
    });
    parts.marks = createMarks(root, parts);
    parts.caret = createLoadCaret(loadCaretDeps(root, parts));
}

/** Where a document's caret goes when it loads: the worker maps it, Source's text measures it. */
function loadCaretDeps(root: ServiceRoot, parts: Parts) {
    const reveal = (body: { document: string; revision: string } & Record<string, unknown>) =>
        parts.session.ask(
            () =>
                parts.transport.ask('reveal', {
                    kind: 'format',
                    component: false,
                    wrapper: 0,
                    state: 0,
                    ...body,
                }),
            body,
        );
    return {
        current: () => parts.session.current,
        text: () => parts.source.text(),
        length: () => parts.source.view.state.doc.length,
        async sourceOf(target: string[], document: string, revision: string) {
            const reply = await parts.session.querySourceAt(target, false, document, revision);
            return reply.status ? null : (reply.postSelection ?? null);
        },
        async pageOf(from: number, to: number, document: string, revision: string) {
            const target = Array(10).fill('0') as string[];
            const reply = await reveal({ document, revision, visual: false, target, from, to });
            if (reply.status) return typeof reply.revealPage === 'number' ? reply.revealPage : null;
            return reply.reveal ?? null;
        },
        askPage: (page: number) => parts.session.askPage(page),
        takePage: () => void (root.ui().activePane = 'document'),
        takeKeys() {
            const { frame } = parts.publication;
            frame.focus({ preventScroll: true });
            // The page gives its input the keyboard with a caret only.
            const input = frame.contentDocument?.querySelector<HTMLElement>('#litryn-input');
            input?.focus({ preventScroll: true });
            root.ui().activePane = 'document';
        },
        inTurn: (find: () => Promise<void>) => parts.input.inTurn(find, { onPage: true }),
        page: () => parts.publication.frame.contentWindow,
        onRest: (listener: () => void) => void parts.rest.onRest(listener),
        typing: () => parts.rest.typing,
        storage: tabStorage(),
        get host() {
            return root.hosts.root.ownerDocument;
        },
        dialogOpen: () => !!root.hosts.root.querySelector('dialog[open]'),
    };
}

import { generatedSourceFormat } from './source_format';
import { editRefusal, fitRefusal, treeRefusal } from './protocol';
import type { PublishingChange, ProofRequest } from './protocol';
import { sessionPhase } from './session_phase';
import { ChangeSet, Text } from '@codemirror/state';
import { EditorView } from '@codemirror/view';
import { $ } from './dom';
import type { EditorPorts, Intent } from './editor_ports';
import type { Snapshot } from './protocol';
import { RenderSchedule } from './render_schedule';
import { carrySourceTail, nativePatch } from './source_queue';

// Owns current, busy, disconnected, pending, pendingBytes, wantedRender, sourceBoundary, inFlightSource, querying.
// Foreign access is restricted to these explicit application ports.
export function createSession(
    ports: Pick<
        EditorPorts,
        | 'checkpoint'
        | 'upToDate'
        | 'stageTiming'
        | 'problemNames'
        | 'view'
        | 'sourceComposition'
        | 'sourceChanges'
        | 'remote'
        | 'retire'
        | 'message'
        | 'status'
        | 'sourceCompositionDispose'
        | 'makeState'
        | 'installSourceComposition'
        | 'installedUrl'
        | 'frame'
        | 'preparedFrame'
        | 'installationUrl'
        | 'prepareFrame'
        | 'activePane'
        | 'problemUpdate'
        | 'sourcePosition'
        | 'refreshFormats'
        | 'interruptContinuation'
        | 'dispatch'
        | 'post'
        | 'continuation'
        | 'writer'
        | 'page'
        | 'installContinuationSink'
        | 'mode'
    >,
): Pick<
    EditorPorts,
    | 'current'
    | 'busy'
    | 'disconnected'
    | 'pending'
    | 'pendingBytes'
    | 'wantedRender'
    | 'renderSchedule'
    | 'sourceBoundary'
    | 'inFlightSource'
    | 'queryWaiters'
    | 'querying'
    | 'barrierWaiters'
    | 'historyWaiting'
    | 'adopt'
    | 'queueSource'
    | 'scheduleRender'
    | 'pump'
    | 'command'
    | 'sourceBarrier'
    | 'connect'
    | 'queryPublishing'
    | 'queryCommandSchema'
    | 'queryOutline'
    | 'querySourceAt'
    | 'queryExplanation'
    | 'queryLibraries'
    | 'readLibrary'
    | 'supplyLibrary'
    | 'queryTypography'
    | 'queryProof'
    | 'captureProject'
    | 'queryRecoveryFiles'
    | 'selectStory'
    | 'changePublishing'
> {
    let current: Snapshot | null = null;
    let busy = false;
    let disconnected = false;
    let pending: Intent[] = [];
    let pendingBytes = 0;
    let wantedRender = false;
    const renderSchedule = new RenderSchedule(
        {
            now: () => performance.now(),
            set: (run, ms) => window.setTimeout(run, ms),
            clear: (id) => clearTimeout(id),
        },
        () => {
            wantedRender = true;
            void pump();
        },
    );
    let sourceBoundary = 0;
    let inFlightSource: Intent | null = null;
    const queryWaiters: Array<() => void> = [];
    let querying = false;
    let historyWaiting = 0;
    let busyYields = false;
    const barrierWaiters: Array<() => void> = [];
    // A refused command retired the preview it ran over and changed nothing: its publication,
    // still current, is installed again, so the pages and their tools come back.
    let reinstall = false;
    function adopt(next: Snapshot, replaceSource = false, sourceAcknowledgement = false) {
        const previous = current,
            switched = previous?.document !== next.document;
        current = next;
        ports.checkpoint(next);
        if (switched || previous?.revision !== next.revision) {
        }
        if (switched) {
            renderSchedule.reset();
            wantedRender = false;
            delete ports.stageTiming.command;
            delete ports.stageTiming.render;
            delete ports.stageTiming.frame;
            delete ports.stageTiming.sourceQueueWaitMs;
        }
        if (
            ports.view &&
            previous &&
            !switched &&
            next.committed &&
            !sourceAcknowledgement &&
            previous.revision !== next.revision
        ) {
            try {
                if (
                    BigInt(next.revision) !== BigInt(previous.revision) + 1n ||
                    ports.sourceComposition
                )
                    throw Error(
                        'Source presentation changed while a native command completed; draft retained.',
                    );
                const patch = nativePatch(previous.projection, next.projection, next.patch);
                const carried = carrySourceTail(
                    patch,
                    pending.map((item) => item.set),
                );
                const mapped = carried.mapped.map((set, i) => ({
                    ...pending[i],
                    set,
                    changes: ports.sourceChanges(set).items,
                }));
                ports.view.dispatch({
                    changes: carried.visible,
                    annotations: ports.remote.of(true),
                });
                pending = mapped;
            } catch (error) {
                disconnected = true;
                ports.retire();
                ports.message(String(error));
                ports.status();
                return;
            }
        }
        if (
            ports.view &&
            (replaceSource ||
                (!pending.length &&
                    !ports.sourceComposition &&
                    ports.view.state.doc.toString() !== next.projection))
        ) {
            if (switched) {
                ports.sourceCompositionDispose();
                ports.view.setState(ports.makeState(next.projection));
                ports.installSourceComposition();
            } else
                ports.view.dispatch({
                    changes: { from: 0, to: ports.view.state.doc.length, insert: next.projection },
                    annotations: ports.remote.of(true),
                    selection: {
                        anchor: Math.min(
                            ports.view.state.selection.main.anchor,
                            next.projection.length,
                        ),
                        head: Math.min(
                            ports.view.state.selection.main.head,
                            next.projection.length,
                        ),
                    },
                });
        }
        const again = reinstall && !ports.frame.contentWindow?.litrynPreview?.isActive();
        reinstall = false;
        if (next.artifact && next.preview === 'current' && !pending.length) {
            const url = new URL(next.artifact.url, location.href).href;
            if (
                (again || (ports.installedUrl !== url && ports.frame.src !== url)) &&
                ports.preparedFrame?.src !== url &&
                ports.installationUrl !== url
            )
                ports.prepareFrame(url);
        } else ports.retire(ports.activePane === 'document' && next.committed);
        if (
            next.postSelection &&
            !pending.length &&
            !ports.sourceComposition &&
            ports.view &&
            next.revision === next.ackRevision
        ) {
            ports.view.dispatch({
                selection: { anchor: next.postSelection.from, head: next.postSelection.to },
                annotations: ports.remote.of(true),
            });
        }
        if (ports.view && !pending.length && !ports.sourceComposition)
            ports.view.dispatch({
                effects: ports.problemUpdate.of(next.problems || []),
                annotations: ports.remote.of(true),
            });
        ports.status();
        ports.sourcePosition();
        queueMicrotask(() => void ports.refreshFormats());
    }
    function queueSource(changes: ChangeSet, group = '') {
        ports.interruptContinuation('Source input interrupted pending visual typing.');
        let { items, bytes } = ports.sourceChanges(changes);
        if (!items.length) return;
        if (pending.length >= 256) {
            disconnected = true;
            ports.retire();
            ports.message(
                'Pending source limit reached. Your draft is retained; download a recovery copy before reconnecting.',
            );
            ports.status();
            return;
        }
        let queuedAt = performance.now();
        const last = pending.at(-1);
        if (group && last && last !== inFlightSource && last.group === group) {
            queuedAt = last.queuedAt;
            changes = last.set.compose(changes);
            pending.pop();
            pendingBytes -= last.bytes;
            ({ items, bytes } = ports.sourceChanges(changes));
        }
        pending.push({ queuedAt, changes: items, set: changes, bytes, group });
        pendingBytes += bytes;
        ports.retire();
        ports.status();
        void pump();
    }
    function scheduleRender(immediate = false) {
        // An untrusted document renders too, each Lua call a needs-trust stand-in (LANGUAGE_12
        // §9a); proof and export stay refused until it is trusted.
        if (current) renderSchedule.request(immediate);
    }
    function phase() {
        return sessionPhase({
            current,
            disconnected,
            composing: ports.sourceComposition,
            querying,
            busy,
            queued: pending.length,
        });
    }
    async function pump() {
        if (busy || querying || disconnected || ports.sourceComposition || !current) return;
        if (pending.length) {
            busy = true;
            ports.status();
            const item = pending[0],
                base = current;
            inFlightSource = item;
            ports.stageTiming.sourceQueueWaitMs = performance.now() - item.queuedAt;
            try {
                const expected = item.set.apply(Text.of(base.projection.split('\n'))).toString();
                const next = await ports.post('command', {
                    document: base.document,
                    sequence: String(BigInt(base.highWater) + 1n),
                    revision: base.revision,
                    kind: 'source',
                    changes: item.changes,
                });
                if (next.status || next.document !== base.document || next.projection !== expected)
                    throw Error(
                        'Native source acknowledgement differs from the pending source intention. Draft retained.',
                    );
                pending.shift();
                pendingBytes -= item.bytes;
                adopt(next, false, true);
                scheduleRender();
            } catch (error) {
                disconnected = true;
                ports.message(
                    `${String(error)} Source draft preserved; do not retry an uncertain command blindly.`,
                );
            } finally {
                inFlightSource = null;
                busy = false;
                ports.status();
                void pump();
            }
        } else if (wantedRender && !historyWaiting) {
            busy = true;
            busyYields = true;
            wantedRender = false;
            renderSchedule.consume();
            ports.status();
            try {
                const next = await ports.post('render', {
                    document: current.document,
                    revision: current.revision,
                    sections:
                        ports.frame.contentWindow?.litrynPreviewInstallation?.sections === 1 &&
                        window.litrynFullPublication !== true,
                });
                adopt(next);
                if (current.preview !== 'current')
                    ports.interruptContinuation('Rendering failed after source commitment.');
            } catch (error) {
                ports.message(String(error));
            } finally {
                busy = false;
                busyYields = false;
                ports.status();
                if (pending.length || wantedRender) void pump();
            }
        }
    }
    async function queryRecoveryFiles(documentId: string, revision: string) {
        if (querying) await new Promise<void>((resolve) => queryWaiters.push(resolve));
        // Background persistence never interrupts source input or queues an edit.
        // A later acknowledgement may try again once the actual owner is idle.
        if (
            !current ||
            phase() !== 'idle' ||
            current.document !== documentId ||
            current.revision !== revision
        )
            throw Error('Recovery files are waiting for current idle source.');
        busy = true;
        try {
            const result = await ports.post('recovery-files', {
                document: documentId,
                revision,
            });
            if (
                current.document !== documentId ||
                current.revision !== revision ||
                result.document !== documentId ||
                result.revision !== revision ||
                result.status
            )
                throw Error('Recovery source changed while its files were read.');
            return result;
        } finally {
            busy = false;
            ports.status();
            void pump();
        }
    }
    async function captureProject(documentId: string, revision: string, snapshot: string) {
        // Export adoption refreshes selection/configuration queries. Wait for that
        // existing query owner, then recheck source identity and operation admission.
        if (querying) await new Promise<void>((resolve) => queryWaiters.push(resolve));
        // command(export)'s finally can start a newer queued source operation before
        // its caller resumes. Only this owner may admit capture and release its slot.
        if (
            !current ||
            phase() !== 'idle' ||
            current.document !== documentId ||
            current.revision !== revision ||
            current.snapshot !== snapshot
        )
            throw Error('Project checkpoint changed or source work is pending. Choose Save again.');
        busy = true;
        ports.status();
        try {
            const result = await ports.post('project-snapshot', {
                document: documentId,
                revision,
                snapshot,
            });
            if (current.document !== documentId || current.revision !== revision)
                throw Error('Document changed during project capture.');
            return result;
        } finally {
            busy = false;
            ports.status();
            void pump();
        }
    }
    async function command(kind: string, extra: Record<string, unknown> = {}) {
        const intended = current && { document: current.document, revision: current.revision };
        if (kind === 'undo' || kind === 'redo') {
            // The controls show the press as taken from the moment it arrives. It waits
            // out a query, a render or an earlier press; other work still refuses it.
            historyWaiting++;
            ports.status();
            while (current && !disconnected && (querying || (busy && busyYields)))
                await new Promise<void>((resolve) =>
                    (querying ? queryWaiters : barrierWaiters).push(resolve),
                );
            historyWaiting--;
        }
        while (querying) await new Promise<void>((resolve) => queryWaiters.push(resolve));
        // Read-only snapshots wait for an in-flight render/query instead of failing
        // Save; pending source still refuses below.
        if (kind === 'export' || kind === 'mark')
            while (current && !disconnected && (busy || querying))
                await new Promise<void>((resolve) =>
                    (querying ? queryWaiters : barrierWaiters).push(resolve),
                );
        // Undo and Redo name a step from wherever history stands, so a press waits its
        // turn and a second press takes the next step instead of being refused as stale.
        const history = kind === 'undo' || kind === 'redo';
        if (
            intended &&
            current &&
            (intended.document !== current.document ||
                (!history &&
                    !['export', 'mark'].includes(kind) &&
                    intended.revision !== current.revision))
        ) {
            ports.message(
                'Source changed while this command was waiting. Review the current document.',
            );
            if (history) {
                ports.status();
                void pump();
            }
            return null;
        }
        if (!current || phase() !== 'idle') {
            ports.message('Wait for source input and composition to finish before this command.');
            if (history) {
                ports.status();
                void pump();
            }
            return null;
        }
        busy = true;
        busyYields = history;
        const retiring = !['visual', 'export', 'mark'].includes(kind);
        if (retiring)
            ports.retire(
                kind === 'composition' || kind === 'composition-preset' || kind === 'language',
            );
        ports.status();
        try {
            const next = await ports.post('command', {
                document: current.document,
                sequence: String(BigInt(current.highWater) + 1n),
                revision: current.revision,
                kind,
                ...extra,
            });
            reinstall = retiring && !!next.status && !next.committed;
            adopt(next);
            if (disconnected) return next;
            if (['undo', 'redo'].includes(kind) && next.postSelection) {
                /* A menu or dialog opened while the command ran keeps focus: moving it to the
                 * source would close the menu under the person's next click. */
                if (!document.querySelector('.app-menu[open], dialog[open]')) {
                    ports.activePane = 'source';
                    ports.view.focus();
                }
                ports.view.dispatch({
                    effects: EditorView.scrollIntoView(next.postSelection.from, { y: 'nearest' }),
                });
            }
            if (next.status)
                ports.message(
                    next.editRefusal
                        ? editRefusal(next.editRefusal)
                        : `Native command refused (${next.status}). Source remains available.`,
                );
            else {
                ports.message('');
                if (!['export', 'mark'].includes(kind) && (kind !== 'visual' || next.committed))
                    scheduleRender(true);
            }
            return next;
        } catch (error) {
            disconnected = true;
            ports.message(`${String(error)} Source acknowledgement is uncertain; draft retained.`);
            return null;
        } finally {
            busy = false;
            busyYields = false;
            ports.status();
            void pump();
        }
    }
    async function sourceBarrier() {
        if (disconnected) throw Error('Source is disconnected; use recovery download.');
        if (ports.sourceComposition) throw Error('Finish or cancel composition first.');
        if (busy || querying || pending.length)
            await new Promise<void>((resolve) => barrierWaiters.push(resolve));
        if (disconnected || ports.sourceComposition || pending.length)
            throw Error('Source barrier unavailable; draft retained.');
    }
    function finishQuery() {
        querying = false;
        queryWaiters.splice(0).forEach((resolve) => resolve());
        ports.status();
        // A selection that changed during this query skipped its format refresh. Typed input
        // still in its continuation goes first; its next publication refreshes these.
        if (!ports.continuation.active) void ports.refreshFormats();
        void pump();
    }
    async function queryTypography(
        request: { style: string } | { target: string[] },
        document: string,
        revision: string,
    ): Promise<Snapshot> {
        if (
            !current ||
            phase() !== 'idle' ||
            current.document !== document ||
            current.revision !== revision
        )
            throw Error('Wait for current source before inspecting typography.');
        querying = true;
        try {
            const result = await ports.post(
                'style' in request ? 'style-settings' : 'paragraph-settings',
                { document, revision, ...request },
            );
            if (current?.document !== document || current.revision !== revision || pending.length)
                throw Error('Source changed while reading typography.');
            return result;
        } finally {
            finishQuery();
        }
    }
    async function queryPublishing(): Promise<Snapshot> {
        if (!current || phase() !== 'idle')
            throw Error('Wait for current source before inspecting the publication.');
        const { document, revision } = current;
        querying = true;
        try {
            const result = await ports.post('publishing-state', { document, revision });
            if (current?.document !== document || current.revision !== revision || pending.length)
                throw Error('Source changed while reading the publication.');
            return result;
        } finally {
            finishQuery();
        }
    }
    // Declared data at the acknowledged revision, serialized with source commands.
    async function queryExplanation(
        target: string[] | null,
        document: string,
        revision: string,
        publication: string,
    ): Promise<Snapshot> {
        querying = true;
        try {
            return await ports.post('explain', {
                document,
                revision,
                publication,
                ...(target ? { target } : {}),
            });
        } finally {
            finishQuery();
        }
    }
    async function queryOutline(document: string, revision: string): Promise<Snapshot> {
        querying = true;
        try {
            return await ports.post('outline', { document, revision });
        } finally {
            finishQuery();
        }
    }
    async function querySourceAt(
        target: string[],
        component: boolean,
        document: string,
        revision: string,
    ): Promise<Snapshot> {
        // A status refresh can ask this while Copy or a format query holds the one host slot.
        while (querying) await new Promise<void>((resolve) => queryWaiters.push(resolve));
        querying = true;
        try {
            return await ports.post('reveal', {
                document,
                revision,
                kind: 'format',
                visual: true,
                component,
                target,
                from: 0,
                to: 0,
                wrapper: 0,
                state: 0,
            });
        } finally {
            finishQuery();
        }
    }
    async function queryCommandSchema(): Promise<Snapshot> {
        if (!current || phase() !== 'idle')
            throw Error('Wait for current source before reading declared commands.');
        const { document, revision } = current;
        querying = true;
        try {
            return await ports.post('command-schema', { document, revision });
        } finally {
            finishQuery();
        }
    }
    // Library files have no source revision. Their bytes change only here, with a fresh
    // prepare following, so dependents recompose and the schema refreshes.
    async function libraryQuery<T>(run: (document: string, revision: string) => Promise<T>) {
        // A publication or source command may still be finishing; these wait their turn.
        for (let tries = 0; current && phase() !== 'idle' && tries < 200; tries++)
            await new Promise((resolve) => setTimeout(resolve, 25));
        if (!current || phase() !== 'idle') throw Error('Wait for current source first.');
        const { document, revision } = current;
        querying = true;
        try {
            return await run(document, revision);
        } finally {
            finishQuery();
        }
    }
    const queryLibraries = () =>
        libraryQuery(async (document, revision) => {
            const reply = await ports.post('library-state', { document, revision });
            return reply.commandSchema ?? '{"uses":[]}';
        });
    const readLibrary = (path: string) =>
        libraryQuery(async (document, revision) => {
            const reply = await ports.post('library-read', { document, revision, path });
            return Uint8Array.from(atob(reply.resource?.bytes ?? ''), (c) => c.charCodeAt(0));
        });
    const supplyLibrary = (path: string, bytes: string) =>
        libraryQuery(async (document, revision) => {
            const next = await ports.post('library-supply', { document, revision, path, bytes });
            if (next.status)
                throw Error(
                    next.imageRefusal
                        ? `File refused: ${ports.problemNames[next.imageRefusal] ?? `problem ${next.imageRefusal}`}.`
                        : 'File refused.',
                );
            adopt(next);
            scheduleRender(true);
        });
    async function queryProof(
        request: ProofRequest,
        document: string,
        revision: string,
        publication: string,
    ): Promise<Snapshot> {
        const composing = () =>
            ports.sourceComposition ||
            ports.continuation.active ||
            !!ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent;
        const matches = () =>
            current?.document === document &&
            current.revision === revision &&
            current.authorized &&
            current.compositionView === 'Publication' &&
            !current.selectedStory &&
            current.artifact?.publication === publication &&
            ports.upToDate() &&
            !composing();
        if (phase() !== 'idle' || !matches())
            throw Error(
                'Wait for the current complete publication and finish pending input before proof export.',
            );
        const kind = request.kind,
            page = kind === 'svg' ? request.page : undefined,
            time = kind === 'pdfx' ? request.time : undefined;
        if (
            !['preflight', 'pdf', 'svg', 'pdfx'].includes(kind) ||
            (kind === 'svg' && (!Number.isInteger(page) || page! < 0 || page! >= 32)) ||
            (kind === 'pdfx' && (!Number.isSafeInteger(time) || time! < 0))
        )
            throw Error('Invalid proof request.');
        querying = true;
        ports.status();
        try {
            const result = await ports.post(kind === 'preflight' ? 'preflight' : 'proof-export', {
                document,
                revision,
                publication,
                ...(kind === 'preflight' ? {} : { format: kind }),
                ...(kind === 'svg' ? { proofPage: page } : {}),
                ...(kind === 'pdfx' ? { time } : {}),
            });
            if (
                !matches() ||
                pending.length ||
                result.document !== document ||
                result.revision !== revision
            )
                throw Error(
                    'Publication or pending input changed during proof export. Review and try again.',
                );
            if (
                result.status ||
                (kind === 'preflight'
                    ? !result.preflight
                    : !result.proof && !(kind === 'pdfx' && result.pdfxRefusal?.length))
            )
                throw Error(
                    'Native proof query refused. Inspect preflight and repair source; no output downloaded.',
                );
            if (result.proofPublication !== publication)
                throw Error(
                    'Proof response belongs to a different publication; no output downloaded.',
                );
            return result;
        } finally {
            finishQuery();
        }
    }
    async function changePublishing(
        intention: PublishingChange,
        document: string,
        revision: string,
    ) {
        const sourceFormat = generatedSourceFormat();
        if (
            ports.sourceComposition ||
            ports.continuation.active ||
            ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
        )
            throw Error(
                'Finish composition or pending visual input before changing the publication.',
            );
        await sourceBarrier();
        if (
            !current ||
            current.document !== document ||
            current.revision !== revision ||
            ports.continuation.active ||
            ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
        )
            throw Error('Source changed before the publication action. Review and try again.');
        const { kind, ...payload } = intention;
        const creates = [
            'frame-create',
            'frame-auto',
            'page-create',
            'graphic-edit',
            'image-edit',
            'style-preset',
            'flow-set',
            'frame-fit',
            'page-tree',
        ];
        const next = await command(
            kind,
            creates.includes(kind) ? { ...payload, sourceFormat } : payload,
        );
        if (kind === 'frame-fit' && next?.status && next.fit)
            throw Error(fitRefusal(next.fit.outcome));
        if (next?.status && next.treeRefusal) throw Error(treeRefusal(next.treeRefusal));
        if (next?.status && next.imageRefusal)
            throw Error(
                `Image refused: ${ports.problemNames[next.imageRefusal] ?? `problem ${next.imageRefusal}`}. Source is unchanged.`,
            );
        if (!next || next.status)
            throw Error('Native publication change refused; source remains available.');
    }
    async function selectStory(story: string | null, document: string, revision: string) {
        const composing = () =>
            ports.sourceComposition ||
            ports.continuation.active ||
            !!ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent;
        if (composing())
            throw Error('Finish composition or pending visual input before changing stories.');
        await sourceBarrier();
        if (
            !current ||
            current.document !== document ||
            current.revision !== revision ||
            phase() !== 'idle'
        )
            throw Error('Source changed before story selection. Choose the story again.');
        if (composing())
            throw Error('Finish composition or pending visual input before changing stories.');
        busy = true;
        wantedRender = false;
        renderSchedule.consume();
        ports.retire();
        ports.status();
        try {
            const next = await ports.post('render', {
                document,
                revision,
                story,
                sections:
                    ports.frame.contentWindow?.litrynPreviewInstallation?.sections === 1 &&
                    window.litrynFullPublication !== true,
            });
            if (
                current.document !== document ||
                current.revision !== revision ||
                next.document !== document ||
                next.revision !== revision
            )
                throw Error('Story response belongs to a different source.');
            adopt(next);
            if (next.status || next.preview !== 'current')
                throw Error(
                    'Story composition failed. Source and history are preserved; repair or Retry.',
                );
        } finally {
            busy = false;
            ports.status();
            void pump();
        }
    }
    window.addEventListener('beforeunload', (event) => {
        if (
            pending.length ||
            ports.sourceComposition ||
            ports.continuation.recovery ||
            ports.continuation.recoveryActions.length ||
            (current && !current.saved && !current.exported)
        ) {
            event.preventDefault();
        }
    });
    window.addEventListener('pageshow', (event) => {
        if (event.persisted) {
            disconnected = true;
            ports.retire();
            ports.message(
                'This restored page no longer owns the writer lease. Download any retained draft and reconnect.',
            );
            ports.status();
        }
    });
    window.addEventListener('pagehide', () => {
        ports.retire();
        ports.sourceCompositionDispose();
        navigator.sendBeacon(
            'release',
            new Blob([JSON.stringify({ writer: ports.writer, page: ports.page })], {
                type: 'application/json',
            }),
        );
    });
    let initialView = true;
    async function connect(takeover = false) {
        try {
            current = await ports.post('lease', { takeover });
            disconnected = false;
            ports.view = new EditorView({
                state: ports.makeState(current.projection),
                parent: $('source-editor'),
            });
            ports.installSourceComposition();
            ports.installContinuationSink();
            // First connection only: every document opens on its canvas.
            // Reconnection never replaces the person's view.
            if (initialView) ports.mode('document', false);
            else if (matchMedia('(max-width:900px)').matches) ports.mode('source');
            if (window.showSaveFilePicker) {
                $('save-button').lastChild!.textContent = 'Save As';
                $('download-button').hidden = false;
            }
            $('connection-actions').hidden = true;
            ports.message('');
            adopt(current);
            if (!initialView) ports.view.focus();
            initialView = false;
        } catch (error) {
            disconnected = true;
            ports.message(String(error));
            $('connection-state').textContent = 'Connection unavailable';
            $('connection-actions').hidden = false;
        }
    }
    return {
        get current() {
            return current;
        },
        set current(value) {
            current = value;
        },
        get busy() {
            return busy;
        },
        set busy(value) {
            busy = value;
        },
        get disconnected() {
            return disconnected;
        },
        set disconnected(value) {
            disconnected = value;
        },
        get pending() {
            return pending;
        },
        set pending(value) {
            pending = value;
        },
        get pendingBytes() {
            return pendingBytes;
        },
        set pendingBytes(value) {
            pendingBytes = value;
        },
        get wantedRender() {
            return wantedRender;
        },
        set wantedRender(value) {
            wantedRender = value;
        },
        renderSchedule,
        get sourceBoundary() {
            return sourceBoundary;
        },
        set sourceBoundary(value) {
            sourceBoundary = value;
        },
        get inFlightSource() {
            return inFlightSource;
        },
        set inFlightSource(value) {
            inFlightSource = value;
        },
        queryWaiters,
        get querying() {
            return querying;
        },
        set querying(value) {
            querying = value;
        },
        barrierWaiters,
        get historyWaiting() {
            return historyWaiting;
        },
        adopt,
        queueSource,
        scheduleRender,
        pump,
        command,
        sourceBarrier,
        queryPublishing,
        queryCommandSchema,
        queryOutline,
        querySourceAt,
        queryExplanation,
        queryLibraries,
        readLibrary,
        supplyLibrary,
        queryTypography,
        queryProof,
        captureProject,
        queryRecoveryFiles,
        selectStory,
        changePublishing,
        connect,
    };
}

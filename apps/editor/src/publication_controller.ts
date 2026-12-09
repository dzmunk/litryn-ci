import { $ } from './dom';
import type { EditorPorts } from './editor_ports';
import { loadPublication, type PublicationTransfer, type SectionBytes } from './publication';
import { observeInstallation, type InstallationObservation } from './publication_observation';

// Owns frame, preparedFrame, installation, installationUrl, installedUrl, installationTask,
// draining, adoptingFrame.
// Foreign access is restricted to these explicit application ports.
export function createPublicationController(
    ports: Pick<
        EditorPorts,
        | 'newDocumentCaret'
        | 'current'
        | 'pending'
        | 'busy'
        | 'disconnected'
        | 'sourceComposition'
        | 'fitWidth'
        | 'applyZoom'
        | 'message'
        | 'status'
        | 'activePane'
        | 'continuation'
        | 'stageTiming'
        | 'reuseStatistics'
        | 'refreshFormats'
        | 'continueVisual'
    >,
): Pick<
    EditorPorts,
    | 'frame'
    | 'preparedFrame'
    | 'installation'
    | 'installationUrl'
    | 'installedUrl'
    | 'installationTask'
    | 'draining'
    | 'adoptingFrame'
    | 'discardFrame'
    | 'cancelInstallation'
    | 'retire'
    | 'upToDate'
    | 'frameResize'
    | 'prepareFrame'
    | 'prepareInstallation'
> {
    let frame = $<HTMLIFrameElement>('native-frame');
    let preparedFrame: HTMLIFrameElement | null = null;
    let installation: AbortController | null = null;
    let installationUrl = '';
    let installedUrl = '';
    // The newest complete verified sections of the document: the base a sectioned update may
    // reference for unchanged pages. A transfer verifies its sections before staging, so one whose
    // installation a later edit superseded still serves; otherwise, while a large document's
    // installations are each superseded, every update would be the complete sections (234 MB a
    // keystroke at 550 pages). A cold frame load has none.
    let installedBase: {
        document: string;
        publication: string;
        sections: SectionBytes;
        units?: Map<number, Uint8Array>;
        decoded?: Map<string, string>;
    } | null = null;
    let installationTask: Promise<void> = Promise.resolve();
    let adoptingFrame = false;
    // At most one obsolete transfer drains outside the serial installation owner.
    let draining: Promise<void> | null = null;
    // Superseding retires authority at once but never aborts the finite transfer:
    // aborting a service-worker fetch produces browser interception errors. The
    // first obsolete transfer is detached so the newest installation need not wait
    // for it; a further one keeps the owner until it settles, bounding transfers to
    // two. A detached transfer is never staged or adopted; its result is discarded.
    function admitTransfer<T>(
        transfer: Promise<T>,
        signal: AbortSignal,
        observation?: InstallationObservation,
    ): Promise<T> {
        return new Promise<T>((resolve, reject) => {
            const detach = () => {
                if (draining) return;
                const settled = transfer.then(
                    () => {},
                    () => {},
                );
                draining = settled.finally(() => {
                    if (observation) observation.drained = performance.now();
                    draining = null;
                    ports.status();
                });
                reject(signal.reason);
            };
            signal.addEventListener('abort', detach, { once: true });
            transfer
                .then(resolve, reject)
                .finally(() => signal.removeEventListener('abort', detach));
            if (signal.aborted) detach();
        });
    }
    function offerBase(
        complete: { sections: SectionBytes; units: Map<number, Uint8Array> },
        association: { document: string; publication: string },
    ) {
        if (
            installedBase?.document === association.document &&
            BigInt(installedBase.publication) >= BigInt(association.publication)
        )
            return;
        installedBase = {
            document: association.document,
            publication: association.publication,
            sections: complete.sections,
            units: complete.units,
        };
    }
    function discardFrame(target: HTMLIFrameElement) {
        target.contentWindow?.litrynPreviewLifecycle?.retire();
        target.remove();
    }
    function cancelInstallation() {
        installation?.abort();
        frame.contentWindow?.litrynPreviewInstallation?.cancel();
        installation = null;
        installationUrl = '';
    }
    function placeNewDocumentCaret(win: Window) {
        if (!ports.newDocumentCaret || !win.litrynPreview?.isActive()) return;
        win.litrynPreview.focusOwner(win.litrynPreview.publication);
        ports.newDocumentCaret = false;
    }
    function retire(keepPaint = false) {
        cancelInstallation();
        const p = frame.contentWindow?.litrynPreview;
        if (p) p.retire(p.publication, keepPaint);
        if (preparedFrame) discardFrame(preparedFrame);
        preparedFrame = null;
    }
    function upToDate() {
        const p = frame.contentWindow?.litrynPreview;
        return (
            !!ports.current &&
            !ports.pending.length &&
            !ports.busy &&
            !ports.disconnected &&
            !ports.sourceComposition &&
            ports.current.preview === 'current' &&
            !preparedFrame &&
            !installation &&
            !!p?.isActive() &&
            p.identity.revision === ports.current.revision &&
            p.identity.publication === ports.current.artifact?.publication &&
            p.identity.generation === ports.current.artifact?.generation
        );
    }
    const frameResize = new ResizeObserver(() => {
        if (ports.fitWidth) ports.applyZoom();
    });
    frameResize.observe(frame);
    function prepareFrame(url: string) {
        if (
            frame.contentWindow?.litrynPreviewInstallation?.version === 1 &&
            window.litrynFullPublication !== true
        ) {
            prepareInstallation(url);
            return;
        }
        const started = performance.now();
        if (preparedFrame) discardFrame(preparedFrame);
        const candidate = frame.cloneNode(false) as HTMLIFrameElement;
        candidate.removeAttribute('id');
        candidate.title = 'Preparing native document';
        candidate.style.cssText =
            'position:absolute;visibility:hidden;pointer-events:none;border:0';
        candidate.style.width = `${frame.clientWidth}px`;
        candidate.style.height = `${frame.clientHeight}px`;
        preparedFrame = candidate;
        candidate.addEventListener('load', () => {
            void (async () => {
                const win = candidate.contentWindow;
                if (!win) return;
                try {
                    await win.litrynPreviewReady;
                    if (
                        win.litrynPreviewInstallation?.version !== 1 ||
                        win.litrynPreviewInstallation?.visualMetadata !== 1 ||
                        win.litrynPreviewInstallation?.sections !== 1 ||
                        typeof win.litrynPreview?.planReuse !== 'function'
                    )
                        throw Error(
                            'Native owned-shell-v1 preview unavailable; rebuild matching assets',
                        );
                } catch (error) {
                    // Discarding an obsolete candidate may abort its module fetch. A failure
                    // of the current candidate is visible and never enables its interaction.
                    if (candidate === preparedFrame) {
                        discardFrame(candidate);
                        preparedFrame = null;
                        ports.message(`Native preview could not load: ${String(error)}`);
                        ports.status();
                    }
                    return;
                }
                if (candidate !== preparedFrame) return;
                if (
                    !ports.current ||
                    ports.pending.length ||
                    ports.current.preview !== 'current' ||
                    !ports.current.artifact ||
                    candidate.src !== new URL(ports.current.artifact.url, location.href).href ||
                    win.litrynPreview?.identity.revision !== ports.current.revision ||
                    win.litrynPreview?.identity.publication !== ports.current.artifact.publication
                ) {
                    discardFrame(candidate);
                    preparedFrame = null;
                    ports.status();
                    return;
                }
                // Keep retired paint visible until its replacement has geometry and the
                // viewport transform. No intermediate unscaled page is ever displayed.
                ports.applyZoom(candidate);
                const scroll = frame.contentWindow;
                const x = scroll?.scrollX || 0,
                    y = scroll?.scrollY || 0;
                const documentFocused =
                    document.activeElement === frame || ports.continuation.active;
                adoptingFrame = true;
                try {
                    frameResize.unobserve(frame);
                    discardFrame(frame);
                    frame = candidate;
                    preparedFrame = null;
                    installedUrl = url;
                    installedBase = null;
                    frame.id = 'native-frame';
                    frame.title = 'Native document';
                    frame.removeAttribute('style');
                    frameResize.observe(frame);
                    win.scrollTo(x, y);
                    win.litrynPreview?.adopted(
                        win.litrynPreview.publication,
                        documentFocused &&
                            !(ports.continuation.active && ports.continuation.pending),
                        true,
                    );
                    placeNewDocumentCaret(win);
                } finally {
                    adoptingFrame = false;
                }
                ports.stageTiming.frame = {
                    document: ports.current.document,
                    revision: ports.current.revision,
                    publication: ports.current.artifact.publication,
                    readinessMs: performance.now() - started,
                    planReuse: ports.reuseStatistics(win.litrynPreview),
                    readerMarks: win.performance
                        .getEntriesByType('mark')
                        .filter((mark) => mark.name.startsWith('litryn-'))
                        .slice(0, 16)
                        .map((mark) => ({ name: mark.name, ms: mark.startTime })),
                };
                ports.applyZoom(frame, documentFocused);
                ports.status();
                queueMicrotask(() => void ports.refreshFormats());
                await ports.continueVisual();
            })();
        });
        candidate.src = url;
        frame.parentElement!.append(candidate);
    }
    function prepareInstallation(url: string) {
        cancelInstallation();
        const controller = new AbortController();
        installation = controller;
        installationUrl = url;
        const expected = ports.current?.artifact;
        if (!ports.current || !expected) {
            cancelInstallation();
            return;
        }
        const association = {
            document: ports.current.document,
            revision: ports.current.revision,
            publication: expected.publication,
            generation: expected.generation,
        };
        const started = performance.now();
        const observation = observeInstallation(association, started);
        installationTask = installationTask
            .catch(() => {})
            .then(async () => {
                if (controller.signal.aborted) {
                    if (observation) {
                        observation.outcome = 'cancelled';
                        observation.finished = performance.now();
                    }
                    return;
                }
                if (observation) observation.entered = performance.now();
                const win = frame.contentWindow,
                    installer = win?.litrynPreviewInstallation;
                let staged: Awaited<ReturnType<NonNullable<typeof installer>['stage']>> = null;
                try {
                    if (!win || !installer) throw Error('Native installer disappeared');
                    ports.stageTiming.publication = { ...association, phase: 'transfer' };
                    let transfer: PublicationTransfer | undefined;
                    const sectioned = expected.sections === true;
                    const transferUrl = sectioned ? url.replace(/index\.html$/, 'update.bin') : url;
                    const loaded = loadPublication(
                        transferUrl,
                        association,
                        controller.signal,
                        fetch,
                        (work) => {
                            transfer = work;
                        },
                        sectioned,
                        installedBase?.document === association.document
                            ? installedBase
                            : undefined,
                        (complete) => offerBase(complete, association),
                    );
                    const html = await admitTransfer(loaded, controller.signal, observation);
                    if (observation) observation.transferred = performance.now();
                    ports.stageTiming.publication = { ...association, phase: 'staging' };
                    staged = await installer.stage(html, url, association);
                    if (observation) observation.staged = performance.now();
                    if (!staged && !controller.signal.aborted && installation === controller)
                        throw Error('Native staging cancelled without a replacement');
                    if (
                        !staged ||
                        controller.signal.aborted ||
                        installation !== controller ||
                        !ports.current ||
                        ports.current.document !== association.document ||
                        ports.current.revision !== association.revision ||
                        ports.current.artifact?.publication !== association.publication ||
                        new URL(ports.current.artifact.url, location.href).href !== url ||
                        ports.current.preview !== 'current' ||
                        ports.pending.length
                    ) {
                        staged?.cancel();
                        if (observation)
                            observation.outcome = controller.signal.aborted ? 'cancelled' : 'stale';
                        return;
                    }
                    const x = win.scrollX,
                        y = win.scrollY,
                        documentFocused =
                            document.activeElement === frame || ports.continuation.active;
                    adoptingFrame = true;
                    try {
                        if (observation) observation.commitStarted = performance.now();
                        staged.commit();
                        if (observation) observation.committed = performance.now();
                        installedUrl = url;
                        installedBase =
                            typeof html === 'string'
                                ? null
                                : {
                                      document: association.document,
                                      publication: association.publication,
                                      sections: html.sections,
                                      units: html.units,
                                      decoded: html.decoded,
                                  };
                        installation = null;
                        installationUrl = '';
                        ports.applyZoom();
                        win.scrollTo(x, y);
                        win.litrynPreview?.adopted(
                            win.litrynPreview.publication,
                            documentFocused &&
                                !(ports.continuation.active && ports.continuation.pending),
                            true,
                        );
                        placeNewDocumentCaret(win);
                    } finally {
                        adoptingFrame = false;
                    }
                    if (observation) {
                        observation.adopted = performance.now();
                        observation.outcome = 'current';
                    }
                    ports.stageTiming.publication = { ...association, phase: 'current' };
                    ports.stageTiming.frame = {
                        ...association,
                        transfer,
                        readinessMs: performance.now() - started,
                        planReuse: ports.reuseStatistics(win.litrynPreview),
                        readerMarks: win.performance
                            .getEntriesByType('mark')
                            .filter((mark) => mark.name.startsWith('litryn-'))
                            .slice(0, 16)
                            .map((mark) => ({ name: mark.name, ms: mark.startTime })),
                    };
                    ports.stageTiming.frame.paint = staged.stats;
                    ports.applyZoom(frame, documentFocused);
                    ports.status();
                    queueMicrotask(() => void ports.refreshFormats());
                    await ports.continueVisual();
                    if (observation) observation.selectionFinished = performance.now();
                } catch (error) {
                    if (observation)
                        observation.outcome = controller.signal.aborted ? 'cancelled' : 'failed';
                    staged?.cancel();
                    if (!controller.signal.aborted && installation === controller) {
                        ports.stageTiming.publication = {
                            ...association,
                            phase: 'failed',
                            error: String(error).slice(0, 512),
                        };
                        ports.message(
                            `Native preview could not load: ${String(error)}. Retry keeps the acknowledged source revision.`,
                        );
                    }
                } finally {
                    if (observation) observation.finished = performance.now();
                    if (installation === controller) {
                        installation = null;
                        installationUrl = '';
                        ports.status();
                    }
                }
            });
    }
    return {
        get frame() {
            return frame;
        },
        set frame(value) {
            frame = value;
        },
        get preparedFrame() {
            return preparedFrame;
        },
        set preparedFrame(value) {
            preparedFrame = value;
        },
        get installation() {
            return installation;
        },
        get draining() {
            return !!draining;
        },
        set installation(value) {
            installation = value;
        },
        get installationUrl() {
            return installationUrl;
        },
        set installationUrl(value) {
            installationUrl = value;
        },
        get installedUrl() {
            return installedUrl;
        },
        set installedUrl(value) {
            installedUrl = value;
        },
        get installationTask() {
            return installationTask;
        },
        set installationTask(value) {
            installationTask = value;
        },
        get adoptingFrame() {
            return adoptingFrame;
        },
        set adoptingFrame(value) {
            adoptingFrame = value;
        },
        discardFrame,
        cancelInstallation,
        retire,
        upToDate,
        frameResize,
        prepareFrame,
        prepareInstallation,
    };
}

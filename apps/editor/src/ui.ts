import { $, encoder } from './dom';
import { writeField } from './form_draft';
import type { EditorPorts } from './editor_ports';
import { problemName, problemTextsReady } from './core/problem_names';
import type { KeyContext } from './commands/keymap';
import type { ZoomChoice } from './commands/registry';
import { fitOnOpen, fitPageScale, zoomBounded } from './ui/canvas/page_scale';
import { createPinch, keepPoint } from './ui/canvas/pinch';
import { problemRow } from './ui/shell/problem_row';
import { declaredCommands } from './ui/shell/declared_commands';
import type { Example, Starter } from './ui/dialogs/example_list';
import { installIcons } from './ui/kit/icons';
import { placeOf, showNotice } from './ui/shell/notice';
import { type MessageKind, fault, say } from './messages/say';
import { base64Encode } from './edits/base64';
import { statusSchedule } from './status_schedule';
import { loadPart } from './state/code_parts';
import { zoomSpreads } from './ui/canvas/spread_zoom';
import { RETURN_KEYBOARD } from './ui/kit/menu';

// Owns activePane, zoom, fitWidth, progressShow and progressHide.
// Foreign access is restricted to these explicit application ports.
// The UTF-8 bytes of text in base64, as Open takes a file's bytes.
function base64(text: string) {
    return base64Encode(encoder.encode(text));
}

/** The shell's legacy owner: the panes, zoom and the status line. */
export interface Ui {
    /** The pane that has the keyboard: 'source' or 'document'. */
    activePane: string;
    zoom: number;
    fitWidth: boolean;
    progressShow: number;
    progressHide: number;
    /** Shows a message of `kind` (a refusal unless said), replacing the one shown; '' removes
     * it. */
    message(text: string, kind?: MessageKind): void;
    progress(updating: boolean): void;
    statusText(id: string, value: string): void;
    status(): void;
    nextPageCount(): number;
    focusEditor(pane?: string): void;
    /** Opens or closes the source pane. The keyboard goes to the pane in use, or to the source
     * (`'source'`), or stays (`false`). */
    showSource(open: boolean, focus?: boolean | 'source'): void;
    applyZoom(target?: HTMLIFrameElement, keepCaret?: boolean): void;
    setZoom(value: ZoomChoice): void;
    /** Scrolls the canvas to the page before (-1) or after (1) the one it shows. */
    stepPage(by: -1 | 1): void;
    showLineFacts(): void;
    shortcut(event: KeyboardEvent): boolean;
    switchPane(): void;
    /** Whether the source pane is open. */
    sourceOpen(): boolean;
}

export function createUi(
    ports: Pick<
        EditorPorts,
        | 'store'
        | 'events'
        | 'commands'
        | 'mirror'
        | 'mirrorCommit'
        | 'showView'
        | 'menus'
        | 'hosts'
        | 'refreshPublishing'
        | 'current'
        | 'installation'
        | 'draining'
        | 'preparedFrame'
        | 'sourceComposition'
        | 'disconnected'
        | 'continuation'
        | 'pending'
        | 'busy'
        | 'queryCommandSchema'
        | 'trustWaiting'
        | 'wantedRender'
        | 'renderSchedule'
        | 'upToDate'
        | 'frame'
        | 'view'
        | 'pendingBytes'
        | 'querying'
        | 'installationUrl'
        | 'installedUrl'
        | 'queryComposition'
        | 'sourceBarrier'
        | 'interruptContinuation'
        | 'focusSource'
        | 'command'
        | 'replaceDocument'
        | 'newDocumentCaret'
        | 'stageTiming'
    >,
): Ui {
    // No form submits the page (its policy is `form-action 'none'`): each form's own handler acts,
    // and a form whose part has not loaded yet does nothing.
    document.addEventListener('submit', (event) => event.preventDefault(), true);
    let activePane = 'source';
    let zoom = 1;
    let fitWidth = false;
    const opening = fitOnOpen(ports.store);
    let progressShow = 0;
    let progressHide = 0;
    // Disable immediately for admission/accessibility, but paint availability only
    // after the controls settle. A keystroke must not flash the whole workspace.
    let availabilityTimer = 0;
    const availability = new MutationObserver(() => {
        clearTimeout(availabilityTimer);
        availabilityTimer = window.setTimeout(() => {
            if ($('document-pane').getAttribute('aria-busy') === 'true') return;
            for (const button of document.querySelectorAll('button'))
                button.toggleAttribute('data-unavailable', button.matches(':disabled'));
        }, 250);
    });
    availability.observe(document.body, {
        subtree: true,
        attributes: true,
        attributeFilter: ['disabled', 'aria-busy'],
    });
    installIcons();
    /** One message, at the place of its kind (shell/notice.ts). */
    function message(text: string, kind: MessageKind = 'refusal') {
        const at =
            kind === 'refusal' && text
                ? placeOf(
                      ports.frame,
                      activePane === 'document',
                      document.querySelector(
                          '#source-pane .cm-cursor-primary, #source-pane .cm-cursor',
                      ),
                  )
                : null;
        showNotice($('notice'), text, kind, at);
    }
    // Presentation only: a brief operation need not flash, and adjacent updates
    // share one animation. No command eligibility or IME state depends on a timer.
    function progress(updating: boolean) {
        const indicator = $('preview-progress');
        if (updating) {
            clearTimeout(progressHide);
            progressHide = 0;
            if (indicator.hidden && !progressShow)
                progressShow = window.setTimeout(() => {
                    progressShow = 0;
                    indicator.hidden = false;
                }, 100);
        } else {
            clearTimeout(progressShow);
            progressShow = 0;
            if (!indicator.hidden && !progressHide)
                progressHide = window.setTimeout(() => {
                    progressHide = 0;
                    indicator.hidden = true;
                }, 250);
        }
    }
    function statusText(id: string, value: string) {
        const element = $(id);
        if (element.textContent !== value) element.textContent = value;
    }
    const status = statusSchedule(statusNow, ports, () => ports.mirrorCommit());
    const declared = declaredCommands(ports, () => status());
    const problemPorts = {
        get view() {
            return ports.view;
        },
        busy: () => !ports.current || !!ports.pending.length || ports.sourceComposition,
        showSource: () => showSource(true, 'source'),
        declared,
        redraw: () => status(),
    };
    function statusNow() {
        ports.mirror();
        syncMenuFrame();
        // Where a paginate's pages stop is visible; text is never dropped or shrunk.
        const flow = ports.current?.flow.outcome;
        const unplaced = ports.current?.flow.unplaced ?? 0;
        statusText(
            'composition-view',
            flow === 'unplaceable'
                ? say('editor.flow-unplaceable')
                : flow === 'limit'
                  ? say('editor.flow-limit')
                  : unplaced
                    ? unplaced === 1
                        ? say('editor.unplaced-story')
                        : say('editor.unplaced-stories', { count: unplaced })
                    : '',
        );
        if (!ports.current) return;
        if (
            (ports.continuation.recovery || ports.continuation.recoveryActions.length) &&
            $('notice').hidden
        )
            message(say('input.text-kept'));
        writeField(ports.hosts.name, 'document', ports.current.name);
        const title = `${ports.current.name} — Litryn Editor`;
        if (document.title !== title) document.title = title;
        // The encoding, save and connection states are the status bar's, from the store: dirty
        // state describes recoverable work, not each transport acknowledgement.
        const updating =
            !ports.disconnected &&
            (ports.busy ||
                !!ports.pending.length ||
                ports.sourceComposition ||
                ports.wantedRender ||
                ports.renderSchedule.pending ||
                !!ports.preparedFrame ||
                !!ports.installation);
        statusText(
            'preview-state',
            !ports.current.authorized
                ? ports.trustWaiting
                    ? say('editor.trust-chosen')
                    : say('editor.needs-trust')
                : ports.current.preview === 'outdated' && !updating
                  ? say('editor.pages-outdated')
                  : say('editor.pages-current'),
        );
        progress(updating);
        // Out of date (a problem that stands in leaves its publication current; the status bar
        // counts it) or untrusted: Retry, or Trust (§9).
        const failed = !ports.upToDate() && !updating;
        $('stale-banner').hidden = !failed && ports.current.authorized;
        $('stale-text').textContent = failed
            ? say('editor.preview-outdated')
            : say('editor.lua-not-run');
        document.querySelector<HTMLButtonElement>('[data-run="session.render"]')!.hidden = !failed;
        $('document-pane').setAttribute('aria-busy', String(updating));
        const observed = ports.frame.contentWindow?.litrynPreview?.selectionState(),
            pages = observed?.pages || 0,
            focusPage = observed?.focusPage ?? null;
        if (!updating || focusPage !== null)
            statusText(
                'page-state',
                pages
                    ? focusPage === null
                        ? `${pages} page${pages === 1 ? '' : 's'}`
                        : `Page ${focusPage + 1} of ${pages}`
                    : '',
            );
        $('empty-state').hidden = !!pages || ports.current.preview !== 'current';
        const trust = document.querySelector<HTMLButtonElement>('[data-run="session.trust"]')!;
        trust.hidden = ports.current.authorized;
        // A press waiting for the update is taken (one is enough); in source composition or
        // disconnected Trust cannot act, and says so.
        trust.disabled = !!ports.trustWaiting || ports.sourceComposition || ports.disconnected;
        // A press being honoured is the kit's loading state: busy, and inert until it lands.
        trust.setAttribute('aria-busy', String(!!ports.trustWaiting));
        const trustLabel = ports.trustWaiting
            ? 'Trusting after this update…'
            : ports.disconnected
              ? 'Trust after reconnecting'
              : ports.sourceComposition
                ? 'Trust after composing'
                : 'Trust and run this document';
        if (trust.textContent !== trustLabel) trust.textContent = trustLabel;
        // Undo and Redo's enabled state is the menus', from the store (edit.undo's spec).
        $('problem-list').textContent =
            ports.current.diagnostic ||
            (ports.current.preview === 'outdated'
                ? say(
                      ports.current.renderStatus === 2
                          ? 'editor.needs-memory'
                          : 'editor.pages-failed',
                  )
                : ports.current.problems?.length
                  ? '' // Its rows follow: never "no problems" beside them.
                  : say('editor.no-problems'));
        const ready = problemTextsReady(ports.current.problems, status);
        if (!ports.pending.length && !ports.sourceComposition && ready)
            for (const p of ports.current.problems || [])
                $('problem-list').append(...problemRow(p, problemName(p), problemPorts));
        const lineSelect = $<HTMLSelectElement>('diagnostic-line');
        const lineKey =
            ports.current.document + ':' + ports.current.revision + ':' + ports.current.preview;
        if (lineSelect.dataset.revision !== lineKey) {
            const selected = lineSelect.value;
            lineSelect.replaceChildren();
            for (const row of ports.current.usage.lineDetails) {
                const option = document.createElement('option');
                option.value = String(row.line);
                option.textContent = `Line ${row.line + 1}, page ${row.page + 1}`;
                lineSelect.append(option);
            }
            lineSelect.value = selected || '0';
            if (lineSelect.selectedIndex < 0) lineSelect.selectedIndex = 0;
            lineSelect.dataset.revision = lineKey;
        }
        showLineFacts();
        $('diagnostics').textContent = JSON.stringify(
            {
                document: ports.current.document,
                revision: ports.current.revision,
                history: ports.current.cursor + '/' + ports.current.steps,
                timing: ports.stageTiming,
                queue: {
                    pendingCommands: ports.pending.length,
                    pendingBytes: ports.pendingBytes,
                    visualPending: ports.continuation.pending,
                    busy: ports.busy,
                    querying: ports.querying,
                    wantedRender: ports.wantedRender,
                    scheduled: ports.renderSchedule.pending,
                    installing: !!ports.installation,
                    draining: ports.draining,
                    preparing: !!ports.preparedFrame,
                    installationUrl: ports.installationUrl,
                    installedUrl: ports.installedUrl,
                },
                flow: ports.current.flow,
                allocationBytes: {
                    retained: ports.current.liveBytes,
                    sessionPeak: ports.current.peakBytes,
                },
                composition: ports.store.get().model.composition?.state ?? null,
                usage:
                    ports.current.preview === 'current'
                        ? ports.current.usage
                        : {
                              available: false,
                              // A diagnostic, never shown as a message.
                              why: 'no current render: effect and provider counters unavailable',
                              cpuUs: ports.current.usage.cpuUs,
                          },
                cpuStageNames: [
                    'semantic preview',
                    'shaping',
                    'linebreak',
                    'hyphen discovery',
                    'selection/replay',
                    'geometry',
                    'display capture',
                    'outlines',
                    'inspection',
                    'serialization',
                ],
                cpuUnits: 'host process CPU microseconds; zero may be below clock resolution',
                protocols: ports.current.protocols,
                build: ports.current.build,
                worker: ports.current.workerBuild,
                policies: ports.current.policies,
                fonts: ports.current.fonts,
            },
            null,
            2,
        );
        ports.refreshPublishing();
        $('build-info').textContent =
            `${ports.current.build}${ports.current.buildDirty ? ' (dirty build)' : ''} · worker ${ports.current.workerBuild.slice(0, 12)} · app ${ports.current.protocols.app} · packet ${ports.current.protocols.inspection} / ABI ${ports.current.protocols.abi}\nPolicies: ${JSON.stringify(ports.current.policies)}\nStartup font resources: ${ports.current.fonts.map((font) => font.name + ' ' + font.sha256).join('; ')}`;
    }
    function nextPageCount() {
        return ports.frame.contentWindow?.litrynPreview?.selectionState().pages || 0;
    }
    function focusEditor(pane = activePane) {
        if (pane === 'source') return ports.focusSource();
        const p = ports.frame.contentWindow?.litrynPreview;
        activePane = 'document';
        if (ports.upToDate() && p) {
            ports.frame.focus({ preventScroll: true });
            if (p.focusInput(p.publication)) return;
        }
        // Never leave a hidden source widget receiving keys after Document mode.
        // Focusing the frame creates no caret or editing permission.
        ports.frame.focus({ preventScroll: true });
    }
    // A mouse choice in a shell menu gives the keyboard back to the pane being edited, as Word.
    document.addEventListener(RETURN_KEYBOARD, () => focusEditor());
    // In a narrow window an open source pane fills the centre: the page shows when it closes.
    const narrow = () => matchMedia('(max-width:900px)').matches;
    let sourceOpen = $('workspace').dataset.sourcePane === 'open';
    function showSource(open: boolean, focus: boolean | 'source' = true) {
        if (ports.sourceComposition) {
            message(say('editor.composing'));
            return;
        }
        $('workspace').dataset.sourcePane = open ? 'open' : 'closed';
        sourceOpen = open;
        ports.showView({ sourcePane: open });
        applyZoom(ports.frame, true);
        if (focus === 'source') activePane = 'source';
        if (focus)
            focusEditor(open && (narrow() || activePane === 'source') ? 'source' : 'document');
    }
    function applyZoom(target = ports.frame, keepCaret = false) {
        const doc = target.contentDocument;
        if (!doc) return;
        const caret =
            keepCaret && activePane === 'document'
                ? doc.querySelector<SVGElement>('[data-native-edit=caret]')
                : null;
        const before = caret?.getBoundingClientRect();
        const visible =
            before &&
            before.bottom > 0 &&
            before.top < target.clientHeight &&
            before.right >= 0 &&
            before.left < target.clientWidth;
        const pages = [...doc.querySelectorAll<SVGSVGElement>('#document svg.page')];
        // SVG width is native-produced viewport geometry; never measure text or reflow
        // the document to fit the pane. Each newly published page starts unscaled.
        const width = Math.max(0, ...pages.map((page) => Number(page.getAttribute('width')) || 0));
        if (!fitWidth && width) zoom = opening.fitted(target) ?? zoom;
        if (fitWidth && width && ports.frame.clientWidth)
            zoom = zoomBounded((ports.frame.clientWidth - 48) / width);
        // Scale the SVG viewport itself: Firefox's getScreenCTM does not include an
        // ancestor CSS zoom. Attribute dimensions and native viewBox stay unchanged.
        pages.forEach((page) => {
            page.style.width = `${Number(page.getAttribute('width')) * zoom}px`;
            page.style.height = `${Number(page.getAttribute('height')) * zoom}px`;
        });
        zoomSpreads(doc, zoom);
        // Canvas glyph layers draw again at the shown scale.
        target.contentWindow?.litrynGlyphRescale?.(zoom);
        ports.showView({ zoom, fitWidth });
        if (caret) {
            if (visible && before) {
                const after = caret.getBoundingClientRect();
                target.contentWindow?.scrollBy(after.left - before.left, after.top - before.top);
            }
            // A larger caret can extend below its old top even after anchoring.
            const r = caret.getBoundingClientRect(),
                pad = 12;
            target.contentWindow?.scrollBy(
                r.left < pad
                    ? r.left - pad
                    : r.right > target.clientWidth - pad
                      ? r.right - target.clientWidth + pad
                      : 0,
                r.top < pad
                    ? r.top - pad
                    : r.bottom > target.clientHeight - pad
                      ? r.bottom - target.clientHeight + pad
                      : 0,
            );
        }
        const preview = target.contentWindow?.litrynPreview;
        preview?.positionInput(preview.publication);
    }
    function showLineFacts() {
        const row = ports.current?.usage.lineDetails.find(
            (line) => line.line === Number($<HTMLSelectElement>('diagnostic-line').value),
        );
        $('diagnostic-line-facts').textContent =
            ports.current?.preview === 'current' && row
                ? Object.entries(row)
                      .map(([key, value]) =>
                          [
                              'body',
                              'target',
                              'logical',
                              'optical',
                              'residual',
                              'origin',
                              'left',
                              'right',
                          ].includes(key)
                              ? `${key}: ${(Number(value) / 4294967296).toFixed(8)} in (${value} Q31.32)`
                              : `${key}: ${value}`,
                      )
                      .join('\n') +
                  '\nflags: 1 soft justified, 2 optical policy, 4 both edges fitted, 8 overfull. Origin is content-local; page margins apply once.'
                : '';
    }
    $('diagnostic-line').addEventListener('change', showLineFacts);
    // Write is the document view with its text tool; Design only restores chrome; Review
    // shows the problems.
    let workspace = ports.store.get().workspace.workspace;
    ports.store.watch(
        (s) => s.workspace.workspace,
        (next) => {
            $('problems').hidden = next !== 'review';
            if (next === workspace) return;
            workspace = next;
            if (next === 'write') {
                showSource(false, false);
                $<HTMLButtonElement>('publishing-text-tool').click();
            }
        },
    );
    // A starter is copied through the ordinary Open lifecycle: new document, empty
    // history, exact bytes. No starter identity reaches the session.
    async function openStarter(starter: Starter) {
        const previous = ports.current?.document;
        ports.newDocumentCaret = true;
        await ports.replaceDocument('open', {
            bytes: base64(starter.source),
            name: starter.filename,
            ...(starter.assets ? { assets: starter.assets } : {}),
        });
        if (ports.current?.document !== previous) {
            $<HTMLDialogElement>('new-publication').close();
            showSource(false);
        }
    }
    async function openExample(example: Example) {
        const previous = ports.current?.document;
        await ports.replaceDocument('open', {
            bytes: base64(example.source),
            name: example.filename,
            ...(example.assets ? { assets: example.assets } : {}),
            ...(example.libraries
                ? {
                      libraries: example.libraries.map(({ path, source }) => ({
                          path,
                          bytes: base64(source),
                      })),
                  }
                : {}),
        });
        if (ports.current?.document !== previous) {
            $<HTMLDialogElement>('examples').close();
            await ports.command('trust');
            message(say('editor.try-this', { hint: example.tryThis }), 'confirmation');
        }
    }
    // The example and starter lists load with their catalogues when their dialog first opens.
    let lists: Promise<void> | null = null;
    const loadLists = () =>
        (lists ??= loadPart(() => import('./ui/dialogs/example_list')).then((module) => {
            $('example-list').append(
                module.createExampleList({ open: (example) => void openExample(example) }).root,
            );
            $('starter-list').append(
                module.createStarterList({ open: (starter) => void openStarter(starter) }).root,
            );
        }));
    // The shell's consumers of the session's requests and renderers of its facts.
    ports.events.on('focus-source', () => {
        // An open menu or dialog, or a field the person moved to meanwhile, keeps focus.
        if (ports.menus.isOpen || document.querySelector('dialog[open]')) return;
        if (document.activeElement?.matches('input, textarea, select')) return;
        activePane = 'source';
        ports.focusSource();
    });
    ports.events.on('open-dialog', (name) => {
        if (name !== 'about' && name !== 'examples' && name !== 'new-publication') return;
        const dialog = $<HTMLDialogElement>(name);
        if (name === 'about') dialog.showModal();
        else
            void loadLists().then(
                () => dialog.showModal(),
                (error) => {
                    fault(error);
                    message(say('editor.examples-unloaded'));
                },
            );
    });
    ports.events.on('close-dialog', (name) => {
        if (name === 'about' || name === 'examples' || name === 'new-publication')
            $<HTMLDialogElement>(name).close();
    });
    ports.events.on('focus-page', () => focusEditor());
    // A pinch zooms the page, never the interface (`ui/canvas/pinch.ts`).
    const pinch = createPinch({
        frame: () => ports.frame,
        zoom: () => zoom,
        zoomAt: (scale, x, y) => keepPoint(ports.frame, x, y, () => setZoom(scale)),
    });
    pinch.install(document, false);
    let menuFrame: Document | null = null;
    let menuFrameLifetime: AbortController | null = null;
    const syncMenuFrame = () => {
        const next = ports.frame?.contentDocument ?? null;
        if (next === menuFrame) return;
        menuFrameLifetime?.abort();
        menuFrame = next;
        menuFrameLifetime = next ? new AbortController() : null;
        next?.addEventListener('pointerdown', () => ports.menus.close(), {
            capture: true,
            signal: menuFrameLifetime!.signal,
        });
        if (next) pinch.install(next, true, menuFrameLifetime!.signal);
        // A key pressed on the page with no caret reaches the page's document; the page's text
        // input passes its own keys to the editor itself.
        next?.addEventListener(
            'keydown',
            (event) => {
                if (!(event.target as Element).matches?.('textarea, [role="textbox"]'))
                    shortcut(event);
            },
            { signal: menuFrameLifetime!.signal },
        );
    };
    // A zoom from the status bar or the View menu: a scale, the width of the pane, or the whole
    // widest page once (it stays that scale as the pane resizes). A zoom is the page's, so in a
    // narrow window, where the open source pane hides the page, it shows the page first.
    function setZoom(value: ZoomChoice) {
        if (sourceOpen && narrow()) showPage();
        fitWidth = value === 'fit';
        opening.chosen();
        if (typeof value === 'number') zoom = zoomBounded(value);
        if (value === 'page') zoom = zoomBounded(fitPageScale(ports.frame) ?? zoom);
        applyZoom(ports.frame, true);
    }
    // The page shown is the first whose foot is in the window: Previous goes to its top when it
    // is scrolled into, else to the page before; Next to the page after.
    function stepPage(by: -1 | 1) {
        const pages = [...(ports.frame.contentDocument?.querySelectorAll('svg.page') ?? [])];
        const boxes = pages.map((page) => page.getBoundingClientRect());
        const shown = Math.max(
            0,
            boxes.findIndex((box) => box.bottom > 1),
        );
        const into = by < 0 && (boxes[shown]?.top ?? 0) < -1;
        pages[Math.max(0, Math.min(pages.length - 1, into ? shown : shown + by))]?.scrollIntoView({
            block: 'start',
        });
    }
    // The page takes the keyboard; in a narrow window the open pane closes to show it.
    function showPage() {
        if (narrow()) showSource(false, false);
        activePane = 'document';
        const p = ports.frame.contentWindow?.litrynPreview;
        if (!p?.focusInput(p.publication)) ports.frame.focus();
    }
    // F6: the source pane and the page take turns holding the keyboard. A closed pane opens; in a
    // narrow window, where the open pane hides the page, the page closes it.
    function switchPane() {
        if (ports.sourceComposition) return message(say('editor.composing'));
        if (activePane === 'source' && sourceOpen) showPage();
        else {
            if (!sourceOpen) showSource(true, false);
            ports.view.focus();
            activePane = 'source';
        }
    }
    // Text commands act in the page and the source pane; a form field keeps its own keys.
    function keyContext(event: KeyboardEvent): KeyContext {
        const target = event.target as Element | null;
        if (!target || target.ownerDocument !== document) return 'text';
        if (ports.view?.contentDOM.contains(target)) return 'text';
        return target.closest('input, textarea, select') ? 'field' : 'text';
    }
    function shortcut(event: KeyboardEvent): boolean {
        if (event.isComposing || ports.sourceComposition || event.target === ports.hosts.name)
            return false;
        const command = ports.commands.match(event, keyContext(event));
        if (!command) return false;
        event.preventDefault();
        void ports.commands.run(command);
        return true;
    }
    document.addEventListener('keydown', shortcut);
    window.addEventListener('resize', () => {
        if (narrow() && sourceOpen && activePane === 'document') focusEditor('source');
    });
    return {
        get activePane() {
            return activePane;
        },
        set activePane(value) {
            activePane = value;
        },
        get zoom() {
            return zoom;
        },
        set zoom(value) {
            zoom = value;
        },
        get fitWidth() {
            return fitWidth;
        },
        set fitWidth(value) {
            fitWidth = value;
        },
        get progressShow() {
            return progressShow;
        },
        set progressShow(value) {
            progressShow = value;
        },
        get progressHide() {
            return progressHide;
        },
        set progressHide(value) {
            progressHide = value;
        },
        message,
        progress,
        statusText,
        status,
        nextPageCount,
        focusEditor,
        showSource,
        applyZoom,
        setZoom,
        stepPage,
        showLineFacts,
        shortcut,
        switchPane,
        sourceOpen: () => sourceOpen,
    };
}

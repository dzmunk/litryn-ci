import {
    generatedSourceFormat,
    setGeneratedSourceFormat,
    type SourceFormat,
} from './source_format';
import { EditorView } from '@codemirror/view';
import { $, encoder } from './dom';
import { writeField } from './form_draft';
import type { EditorPorts } from './editor_ports';
import { examples } from './examples';
import { starters } from './starters';
import { initWorkspaceView } from './workspace_view';
import { installIcons } from './icons';
import type { NativePreview } from './native_bridge';
import type { CompositionState } from './protocol';
import { type PublicationTransfer } from './publication';
import { isRangePart, RANGE_PARTS, rangeEntry, rangeHelp } from './typography_units';

// Owns activePane, zoom, fitWidth, progressShow, progressHide, typographyKey, typographyState, pointerZoom, split.
// Foreign access is restricted to these explicit application ports.
export function createUi(
    ports: Pick<
        EditorPorts,
        | 'refreshPublishing'
        | 'current'
        | 'installation'
        | 'draining'
        | 'preparedFrame'
        | 'sourceComposition'
        | 'disconnected'
        | 'continuation'
        | 'continuationReason'
        | 'pending'
        | 'busy'
        | 'historyWaiting'
        | 'wantedRender'
        | 'renderSchedule'
        | 'upToDate'
        | 'frame'
        | 'problemName'
        | 'view'
        | 'pendingBytes'
        | 'querying'
        | 'installationUrl'
        | 'installedUrl'
        | 'barrierWaiters'
        | 'post'
        | 'queryWaiters'
        | 'pump'
        | 'dispatch'
        | 'sourceBarrier'
        | 'interruptContinuation'
        | 'command'
        | 'replaceDocument'
        | 'newDocumentCaret'
        | 'filenameInput'
    >,
): Pick<
    EditorPorts,
    | 'activePane'
    | 'zoom'
    | 'fitWidth'
    | 'progressShow'
    | 'progressHide'
    | 'reuseStatistics'
    | 'stageTiming'
    | 'message'
    | 'progress'
    | 'statusText'
    | 'status'
    | 'nextPageCount'
    | 'focusEditor'
    | 'mode'
    | 'applyZoom'
    | 'showLineFacts'
    | 'typographyKey'
    | 'typographyState'
    | 'positionTypography'
    | 'refreshTypography'
    | 'beginTypographyAction'
    | 'pointerZoom'
    | 'splitter'
    | 'split'
    | 'setSplit'
    | 'shortcut'
> {
    const sourceFormat = $('generated-source-format') as HTMLSelectElement;
    sourceFormat.value = generatedSourceFormat();
    sourceFormat.addEventListener('change', () =>
        setGeneratedSourceFormat(sourceFormat.value as SourceFormat),
    );
    let activePane = 'source';
    let zoom = 1;
    let fitWidth = false;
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
    // Bounded diagnostics only. Timings never decide queue order or frame authority.
    function reuseStatistics(p: NativePreview | undefined) {
        const values = p?.planReuse();
        if (!values || values.length !== 10 || values[0] !== 1) return null;
        return {
            version: 1,
            hits: values[1],
            misses: values[2],
            keyBytes: values[3],
            comparisonBytes: values[4],
            probes: values[5],
            avoidedSearch: {
                candidates: values[6],
                states: values[7],
                edges: values[8],
                materializations: values[9],
            },
        };
    }
    const stageTiming: {
        publication?: {
            document: string;
            revision: string;
            publication: string;
            generation?: string;
            phase: string;
            error?: string;
        };
        command?: {
            document: string;
            revision: string;
            kind: unknown;
            cpuUs: number;
            roundTripMs: number;
        };
        render?: {
            document: string;
            revision: string;
            roundTripMs: number;
        };
        sourceQueueWaitMs?: number;
        frame?: {
            document: string;
            revision: string;
            publication: string;
            readinessMs: number;
            transfer?: PublicationTransfer;
            planReuse?: ReturnType<typeof reuseStatistics>;
            paint?: {
                pages: number;
                reusedPages: number;
                parsedPages: number;
                reusedOutlines: number;
            };
            readerMarks: {
                name: string;
                ms: number;
            }[];
        };
    } = {};
    installIcons();
    function message(text: string) {
        $('notice').textContent = text;
        $('notice').hidden = !text;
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
    // Several owners report in one task (an adoption, its pump, its commit); the shell and
    // diagnostics are rebuilt once, before any later task can observe them.
    let statusQueued = false;
    function status() {
        if (statusQueued) return;
        statusQueued = true;
        queueMicrotask(() => {
            statusQueued = false;
            statusNow();
        });
    }
    function statusNow() {
        syncMenuFrame();
        syncTypographyFeedback();
        // Continuation failures are visible; they never drop or shrink text.
        const flow = ports.current?.flow.outcome;
        statusText(
            'composition-view',
            flow === 'unplaceable'
                ? 'Continuation stopped: text does not fit the text area of its pages'
                : flow === 'limit'
                  ? 'Continuation stopped at the most pages a page number can count'
                  : flow === 'search'
                    ? 'Continuation stopped: paragraph search allowance exhausted'
                    : ports.current?.flow.unplaced
                      ? `${ports.current.flow.unplaced} unplaced ${ports.current.flow.unplaced === 1 ? 'story' : 'stories'}: add a paginate or frame to export`
                      : ports.current?.compositionView || 'Publication',
        );
        if (!ports.current) return;
        if (
            (ports.continuation.recovery || ports.continuation.recoveryActions.length) &&
            $('notice').hidden
        )
            message(
                ports.continuationReason +
                    ' Unsent text is retained under Problems → Download recovery bundle.',
            );
        const filename = $<HTMLInputElement>('document-name');
        writeField(filename, 'document', ports.current.name);
        const title = `${ports.current.name} — Litryn Editor`;
        if (document.title !== title) document.title = title;
        $('encoding').textContent =
            `UTF-8${ports.current.bom ? ' BOM' : ''} · inserted ${ports.current.eol}`;
        // Dirty state describes recoverable work, not each transport acknowledgement.
        // Routine activity has one smoothed indicator; text labels do not cycle per key.
        statusText(
            'save-state',
            ports.pending.length
                ? 'Unsaved changes'
                : ports.current.saved
                  ? 'Saved'
                  : ports.current.exported
                    ? 'Exported copy · no linked file'
                    : 'Unsaved changes',
        );
        statusText(
            'connection-state',
            (ports.disconnected ? 'Disconnected draft — text retained' : 'In-memory document') +
                (ports.current.truncated ? ' · Older Undo steps discarded' : ''),
        );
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
                ? 'Needs trust: its Lua calls show as blocks; export waits for trust'
                : ports.current.preview === 'outdated' && !updating
                  ? 'Preview out of date'
                  : 'Native pages',
        );
        progress(updating);
        // Out of date, or untrusted (even while it updates): the banner offers Trust beside the
        // page, whose Lua calls stand as Needs trust blocks (LANGUAGE_12 §9a).
        const stale = !ports.upToDate() && !updating;
        $('stale-banner').hidden = !stale && ports.current.authorized;
        $('stale-text').textContent = stale
            ? 'Preview out of date. Edit source to repair the document.'
            : 'Its Lua has not run: each call shows as a Needs trust block.';
        document.querySelector<HTMLButtonElement>('[data-command=render]')!.hidden = !stale;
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
        const trust = document.querySelector<HTMLButtonElement>('[data-command=trust]')!;
        trust.hidden = ports.current.authorized;
        for (const name of ['undo', 'redo']) {
            const disabled =
                ports.busy ||
                ports.historyWaiting > 0 ||
                !!ports.pending.length ||
                ports.sourceComposition ||
                ports.disconnected ||
                (name === 'undo'
                    ? ports.current.cursor === 0
                    : ports.current.cursor === ports.current.steps);
            // Toolbar and Edit menu entries present one command state.
            document
                .querySelectorAll<HTMLButtonElement>(
                    `[data-command=${name}],[data-menu-command=${name}]`,
                )
                .forEach((button) => (button.disabled = disabled));
        }
        $('problem-list').textContent =
            ports.current.diagnostic ||
            (ports.current.preview === 'outdated'
                ? `${ports.current.renderStatus === 2 ? 'This document needs more memory than this editor route has; the source is kept. ' : ''}Native rendering unavailable (phase ${ports.current.phase}, result ${ports.current.renderStatus}, document ${ports.current.documentOutcome}). Source and Undo remain available.`
                : 'No current problems.');
        if (!ports.pending.length && !ports.sourceComposition)
            for (const p of ports.current.problems || []) {
                const button = document.createElement('button');
                // A warning never blocks output (LANGUAGE_12 §12): shown apart from errors.
                const warning = p.code >= 4000;
                button.dataset.severity = warning ? 'warning' : 'error';
                button.textContent = `${warning ? 'Warning: ' : ''}${ports.problemName(p)} · source position ${p.from}`;
                button.addEventListener('click', () => {
                    if (
                        !ports.current ||
                        ports.pending.length ||
                        ports.sourceComposition ||
                        p.to > ports.view.state.doc.length
                    )
                        return;
                    mode('source');
                    ports.view.dispatch({
                        selection: { anchor: p.from, head: p.to },
                        effects: EditorView.scrollIntoView(p.from, { y: 'center' }),
                    });
                    ports.view.focus();
                });
                $('problem-list').append(button);
            }
        const warnings = (ports.current.problems || []).filter((p) => p.code >= 4000).length;
        const errors = (ports.current.problems?.length ?? 0) - warnings;
        $('problems-button').textContent =
            `Problems${errors ? ' (' + errors + ')' : ''}${warnings ? ` · ${warnings} warning${warnings === 1 ? '' : 's'}` : ''}`;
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
                timing: stageTiming,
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
                composition: typographyState,
                usage:
                    ports.current.preview === 'current'
                        ? ports.current.usage
                        : {
                              available: false,
                              reason: 'No current accepted render; effect/provider counters are unavailable.',
                              searchUsed: ports.current.usage.searchUsed,
                              exhausted: ports.current.usage.exhausted,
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
        if (
            ports.disconnected ||
            (!ports.busy && !ports.querying && !ports.pending.length && !ports.sourceComposition)
        )
            ports.barrierWaiters.splice(0).forEach((resolve) => resolve());
        ports.refreshPublishing();
        if (!$('typography-panel').hidden) {
            positionTypography();
            queueMicrotask(() => void refreshTypography());
        }
        $('typography-effect').textContent =
            ports.current.preview === 'current'
                ? `Native optimized result: ${ports.current.usage.lines} lines, ${ports.current.usage.spaces} adjusted spaces; ${ports.current.usage.candidates} automatic candidates, ${ports.current.usage.automaticBreaks} selected marks, ${ports.current.usage.unavailableLanguages} unavailable language spans; ${ports.current.usage.expansion} expanded fragments, ${ports.current.usage.tracking} tracked pairs, ${ports.current.usage.optical} optical edges. ${ports.current.usage.overfull} overfull lines. ${ports.current.usage.spaces ? '' : 'Zero use: start alignment, final/forced lines, zero capacity or no residual.'}`
                : ports.current.usage.exhausted
                  ? `Optimization work limit reached: ${['', 'candidates', 'states', 'edges', 'materializations'][ports.current.usage.exhausted]}. Source and Undo are preserved; Retry does not recommit.`
                  : ports.current.usage.unavailable
                    ? 'Requested policy is not available in this native coordinator. Source and Undo remain available.'
                    : 'Waiting for a current native render.';
        $('build-info').textContent =
            `${ports.current.build}${ports.current.buildDirty ? ' (dirty build)' : ''} · worker ${ports.current.workerBuild.slice(0, 12)} · app ${ports.current.protocols.app} · packet ${ports.current.protocols.inspection} / ABI ${ports.current.protocols.abi}\nPolicies: ${JSON.stringify(ports.current.policies)}\nStartup font resources: ${ports.current.fonts.map((font) => font.name + ' ' + font.sha256).join('; ')}`;
    }
    function nextPageCount() {
        return ports.frame.contentWindow?.litrynPreview?.selectionState().pages || 0;
    }
    function focusEditor(pane = activePane) {
        if (pane === 'source') {
            ports.view.focus();
            return;
        }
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
    function mode(value: string, focus = true) {
        if (value === 'split' && matchMedia('(max-width:900px)').matches) value = 'source';
        if (ports.sourceComposition) {
            message('Finish or cancel source composition before changing panes.');
            return;
        }
        $('workspace').dataset.mode = value;
        document
            .querySelectorAll<HTMLButtonElement>('[data-mode]')
            .forEach((b) => b.setAttribute('aria-pressed', String(b.dataset.mode === value)));
        applyZoom(ports.frame, true);
        if (focus) focusEditor(value === 'split' ? activePane : value);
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
        if (fitWidth && width && ports.frame.clientWidth)
            zoom = (ports.frame.clientWidth - 48) / width;
        // Scale the SVG viewport itself: Firefox's getScreenCTM does not include an
        // ancestor CSS zoom. Attribute dimensions and native viewBox stay unchanged.
        pages.forEach((page) => {
            page.style.width = `${Number(page.getAttribute('width')) * zoom}px`;
            page.style.height = `${Number(page.getAttribute('height')) * zoom}px`;
        });
        // Canvas glyph layers draw again at the shown scale.
        target.contentWindow?.litrynGlyphRescale?.(zoom);
        const select = $<HTMLSelectElement>('zoom');
        select.value = fitWidth ? 'fit' : String(zoom);
        select.querySelector<HTMLOptionElement>('[value=fit]')!.textContent =
            `Fit width (${Math.round(zoom * 100)}%)`;
        document
            .querySelector('[data-command=fit]')!
            .setAttribute('aria-pressed', String(fitWidth));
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
    let typographyKey = '';
    let typographyState: CompositionState | null = null;
    // One panel-action result (presets/reset, source reveal and blocked pointer
    // activation), separate from query status and the existing per-form results.
    let typographyDocument: string | null = null;
    let typographyAttempt = 0;
    function syncTypographyFeedback() {
        const identity = ports.current?.document ?? null;
        if (identity === typographyDocument) return;
        typographyDocument = identity;
        typographyAttempt++;
        statusText('typography-action-error', '');
        statusText('typography-error', '');
    }
    function beginTypographyAction(): (text: string) => void {
        syncTypographyFeedback();
        const identity = typographyDocument;
        const attempt = ++typographyAttempt;
        statusText('typography-action-error', '');
        return (text) => {
            syncTypographyFeedback();
            if (identity === typographyDocument && attempt === typographyAttempt)
                statusText('typography-action-error', text);
        };
    }
    function positionTypography() {
        const top = document.querySelector('.toolbar')!.getBoundingClientRect().bottom + 4;
        const panel = $('typography-panel');
        panel.style.top = top + 'px';
        panel.style.maxHeight = Math.max(100, innerHeight - top - 40) + 'px';
    }
    // Values last written from the native settings query. A refresh never replaces
    // a field the user changed since then: the query may complete after an edit
    // that was not yet applied. Submitting clears the record (see typographyKey).
    const shownTypography = new Map<string, string>();
    // A refused stale intention is consumed: show the current native values again.
    function staleSettings() {
        shownTypography.clear();
        typographyKey = '';
        queueMicrotask(() => void refreshTypography());
        return Error(
            'Settings changed while input was pending. Review the refreshed native values.',
        );
    }
    function nativeValue(id: string, value: string) {
        const field = $<HTMLInputElement | HTMLSelectElement>(id),
            shown = shownTypography.get(id);
        if (shown === undefined || field.value === shown) field.value = value;
        shownTypography.set(id, value);
    }
    async function refreshTypography() {
        syncTypographyFeedback();
        if (
            !ports.current ||
            ports.busy ||
            ports.querying ||
            ports.pending.length ||
            ports.sourceComposition ||
            ports.disconnected ||
            $('typography-panel').hidden
        )
            return;
        const key = ports.current.document + ':' + ports.current.revision;
        if (key === typographyKey) return;
        ports.querying = true;
        for (const input of document.querySelectorAll<HTMLInputElement | HTMLButtonElement>(
            '#typography-panel input,#typography-panel select,#typography-panel form button',
        ))
            input.disabled = true;
        try {
            const result = await ports.post('composition-state', {
                document: ports.current.document,
                revision: ports.current.revision,
            });
            if (!ports.current || key !== ports.current.document + ':' + ports.current.revision)
                return;
            typographyKey = key;
            typographyState = result.composition;
            // Query completion refreshes native values, not the result of a user action.
            // In particular, a post-barrier refusal must survive this asynchronous refresh.
            // The form's next submission acknowledges and clears its own refusal.
            const state = typographyState;
            if (result.status || !state) {
                statusText(
                    'typography-error',
                    'Native configuration query refused. Edit source to repair the settings.',
                );
                return;
            }
            statusText(
                'typography-error',
                state.outcome
                    ? `Native configuration refusal (${state.outcome}). Repair the source or Undo.`
                    : '',
            );
            $('typography-state').textContent = state.present
                ? `Requested: ${state.objective === 1 ? 'score-only' : 'fit-first'}, optimized, ${state.justify ? 'justify' : 'start'}.`
                : 'No composition record: fit-first, start alignment. Applying a setting writes an explicit record.';
            state.scoring.forEach((value, i) => {
                nativeValue('scoring-' + i, String(value));
            });
            nativeValue('composition-objective', String(state.objective));
            nativeValue('composition-alignment', String(state.alignment));
            nativeValue('composition-hyphenation', state.hyphenation ? '1' : '0');
            nativeValue('composition-language', state.language.text);
            $('language-help').textContent = state.language.outcome
                ? 'Native language value is not editable. Go to Source to repair it.'
                : state.language.present
                  ? `Declared default: ${state.language.text}. Local overrides retain their own language. Audited packs: en-us and da only.`
                  : 'No document-default language is declared. Enter en-us, da, or a custom tag. This never changes keyboard settings.';
            // Each range's min, desired and max; desired glyph scaling is shown, not edited.
            for (const [name, range] of [
                ['word-spacing', state.wordSpacing],
                ['letter-spacing', state.letterSpacing],
                ['glyph-scaling', state.glyphScaling],
            ] as const) {
                nativeValue(name + '-min', range.min.slice(0, -1));
                nativeValue(name + '-max', range.max.slice(0, -1));
                if (name === 'glyph-scaling') $(name + '-desired').textContent = range.desired;
                else nativeValue(name + '-desired', range.desired.slice(0, -1));
            }
            nativeValue('composition-protrusion', state.protrusion ? '1' : '0');
            for (const input of document.querySelectorAll<HTMLInputElement | HTMLButtonElement>(
                '#typography-panel input,#typography-panel select,#typography-panel form button',
            ))
                input.disabled = !!state.outcome;
            $<HTMLSelectElement>('composition-hyphenation').options[1].disabled = !(
                state.capabilities & 4
            );
            $('composition-availability').textContent =
                (state.capabilities & 2
                    ? 'Available: optimized line breaking and bounded word-space justification.'
                    : 'The paragraph optimizer is unavailable in this worker; documents do not compose.') +
                (state.capabilities & 4
                    ? ' Automatic hyphenation uses the pinned en-us/da packs.'
                    : ' Liang automatic hyphenation is unavailable in this worker.') +
                ' Every line takes the desired word and letter spacing; justified lines then adjust word spacing, glyph scaling and letter spacing between their min and max. Letter spacing and glyph scaling adjust only proved compatible Latin left-to-right clusters, and optical margin alignment uses the fixed Latin edge table. Other scripts are not adjusted. Zero adjustments mean no eligible residual or edge; final/forced lines remain ragged.';
        } catch (error) {
            if (!ports.current || key !== ports.current.document + ':' + ports.current.revision)
                return;
            statusText('typography-error', String(error));
            typographyKey = key;
        } finally {
            ports.querying = false;
            ports.queryWaiters.splice(0).forEach((resolve) => resolve());
            // The revision whose native values the panel now shows and accepts.
            if (typographyKey === key) $('typography-panel').dataset.revision = key;
            status();
            void ports.pump();
        }
    }
    $('typography-panel').addEventListener('keydown', (event) => {
        if (event.key === 'Escape') {
            event.preventDefault();
            event.stopPropagation();
            void ports.dispatch('typography');
        }
    });
    $('typography-panel').addEventListener(
        'pointerdown',
        (event) => {
            if (ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent) {
                event.preventDefault();
                event.stopImmediatePropagation();
                beginTypographyAction()(
                    'Finish or cancel document composition before applying settings.',
                );
            }
        },
        true,
    );
    // Composition settings; the baseline grid's form writes \document (publishing.ts).
    for (const form of document.querySelectorAll<HTMLFormElement>(
        '#typography-panel form[data-setting]',
    )) {
        const error = document.createElement('p');
        error.className = 'setting-error';
        error.hidden = true;
        error.id = 'setting-error-' + form.dataset.setting;
        error.setAttribute('role', 'alert');
        form.append(error);
        const input = form.querySelector<HTMLInputElement | HTMLSelectElement>('input,select')!;
        input.setAttribute(
            'aria-describedby',
            [input.getAttribute('aria-describedby'), error.id].filter(Boolean).join(' '),
        );
        if (input.tagName === 'SELECT')
            input.addEventListener('change', () => form.requestSubmit());
        const fail = (text: string) => {
            error.textContent = text;
            error.hidden = !text;
        };
        form.addEventListener('submit', (event) => {
            event.preventDefault();
            fail('');
            void (async () => {
                if (!ports.current || ports.sourceComposition || ports.continuation.active) {
                    fail(
                        'Wait for pending input, or finish/cancel composition, before applying document settings.',
                    );
                    return;
                }
                const identity = ports.current.document,
                    field = form.dataset.setting!,
                    language = field === 'language',
                    raw = form.querySelector<HTMLInputElement | HTMLSelectElement>(
                        'input,select',
                    )!.value,
                    part = isRangePart(field) ? field : null,
                    value = part ? rangeEntry(raw, part) : Number(raw);
                if (part && value === null) {
                    const decimals = RANGE_PARTS[part].decimals;
                    fail(
                        `Enter a percentage from ${rangeHelp(part)}${decimals ? ` with at most ${decimals} decimal places` : ', whole'}.`,
                    );
                    return;
                }
                // A range keeps min <= desired <= max; the native owner checks it too.
                if (part && typographyState) {
                    const record = part.startsWith('word-spacing.')
                            ? typographyState.wordSpacing
                            : part.startsWith('glyph-scaling.')
                              ? typographyState.glyphScaling
                              : typographyState.letterSpacing,
                        parts = { ...record, [part.slice(part.indexOf('.') + 1)]: value as string },
                        n = (v: string) => Number(v.slice(0, -1));
                    if (n(parts.min) > n(parts.desired) || n(parts.desired) > n(parts.max)) {
                        fail(
                            `Keep min ≤ desired ≤ max: here min is ${parts.min}, desired ${parts.desired} and max ${parts.max}. Change the other part first.`,
                        );
                        return;
                    }
                }
                if (field === 'align' && value === 0 && typographyState?.objective === 1) {
                    fail('Score-only requires Justify. Choose fit-first first.');
                    return;
                }
                if (field === 'objective' && value === 1 && !typographyState?.justify) {
                    fail('Score-only requires Justify. Apply Justify first.');
                    return;
                }
                try {
                    await ports.sourceBarrier();
                    if (
                        !ports.current ||
                        ports.current.document !== identity ||
                        typographyKey !== ports.current.document + ':' + ports.current.revision
                    )
                        throw staleSettings();
                    ports.interruptContinuation(
                        'A document setting interrupted pending visual typing.',
                    );
                    const preview = ports.frame.contentWindow?.litrynPreview;
                    if (preview?.observe().input?.hasIntent)
                        throw Error(
                            'Finish or cancel document composition before applying settings.',
                        );
                    const target =
                        activePane === 'document'
                            ? preview?.commandSelection(preview.publication)
                            : null;
                    const next = await ports.command(language ? 'language' : 'composition', {
                        ...(language ? { value: raw } : { field, value }),
                        ...(target ? { target } : {}),
                    });
                    if (!next || next.status)
                        throw Error(
                            'Native settings planner refused this edit. The combination or source footprint is unsupported; edit the source instead.',
                        );
                    typographyKey = '';
                    shownTypography.clear();
                    await refreshTypography();
                } catch (error) {
                    fail(String(error));
                }
            })();
        });
    }
    for (const button of document.querySelectorAll<HTMLButtonElement>('[data-composition-preset]'))
        button.addEventListener(
            'click',
            () =>
                void (async () => {
                    const feedback = beginTypographyAction();
                    if (
                        !ports.current ||
                        ports.sourceComposition ||
                        ports.continuation.active ||
                        ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
                    ) {
                        feedback('Finish or cancel composition before applying settings.');
                        return;
                    }
                    const identity = ports.current.document;
                    try {
                        await ports.sourceBarrier();
                        if (
                            !ports.current ||
                            identity !== ports.current.document ||
                            typographyKey !== ports.current.document + ':' + ports.current.revision
                        )
                            throw staleSettings();
                        ports.interruptContinuation(
                            'A document preset interrupted pending visual typing.',
                        );
                        if (ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent)
                            throw Error(
                                'Finish or cancel document composition before applying settings.',
                            );
                        const preview = ports.frame.contentWindow?.litrynPreview;
                        const target =
                            activePane === 'document'
                                ? preview?.commandSelection(preview.publication)
                                : null;
                        const next = await ports.command('composition-preset', {
                            value: Number(button.dataset.compositionPreset),
                            ...(target ? { target } : {}),
                        });
                        if (!next || next.status)
                            throw Error(
                                'Native preset/reset refused: computed, malformed or comment-bearing settings need source editing. No source was changed.',
                            );
                        typographyKey = '';
                        shownTypography.clear();
                        await refreshTypography();
                    } catch (error) {
                        feedback(String(error));
                    }
                })(),
        );
    // A starter is copied through the ordinary Open lifecycle: new document, empty
    // history, exact bytes. No starter identity reaches the session.
    for (const starter of starters) {
        const button = document.createElement('button'),
            description = document.createElement('p');
        button.textContent = starter.name;
        button.dataset.starter = starter.id;
        description.textContent = starter.description;
        button.addEventListener(
            'click',
            () =>
                void (async () => {
                    const previous = ports.current?.document;
                    ports.newDocumentCaret = true;
                    let binary = '';
                    for (const byte of encoder.encode(starter.source))
                        binary += String.fromCharCode(byte);
                    await ports.replaceDocument('open', {
                        bytes: btoa(binary),
                        name: starter.filename,
                        ...(starter.assets ? { assets: starter.assets } : {}),
                    });
                    if (ports.current?.document !== previous) {
                        $<HTMLDialogElement>('new-publication').close();
                        mode('document');
                    }
                })(),
        );
        $('starter-list').append(button, description);
    }
    initWorkspaceView((view) => {
        // Writing is the document view with its text tool; Design only restores chrome.
        if (view === 'writing') {
            mode('document', false);
            $<HTMLButtonElement>('publishing-text-tool').click();
        }
    });
    for (const example of examples) {
        const article = document.createElement('article'),
            button = document.createElement('button'),
            description = document.createElement('p');
        button.textContent = example.name;
        description.textContent = 'Try this: ' + example.tryThis;
        button.addEventListener(
            'click',
            () =>
                void (async () => {
                    const previous = ports.current?.document;
                    let binary = '';
                    for (const byte of encoder.encode(example.source))
                        binary += String.fromCharCode(byte);
                    await ports.replaceDocument('open', {
                        bytes: btoa(binary),
                        name: example.filename,
                        ...(example.assets ? { assets: example.assets } : {}),
                        ...(example.libraries
                            ? {
                                  libraries: example.libraries.map(({ path, source }) => {
                                      let text = '';
                                      for (const byte of encoder.encode(source))
                                          text += String.fromCharCode(byte);
                                      return { path, bytes: btoa(text) };
                                  }),
                              }
                            : {}),
                    });
                    if (ports.current?.document !== previous) {
                        $<HTMLDialogElement>('examples').close();
                        await ports.command('trust');
                        message('Try this: ' + example.tryThis);
                    }
                })(),
        );
        article.append(button, description);
        $('example-list').append(article);
    }
    document.querySelectorAll<HTMLButtonElement>('[data-command]').forEach((button) => {
        if (
            ['bold', 'italic', 'strike', 'reveal-source', 'reveal-document', 'fit'].includes(
                button.dataset.command!,
            )
        )
            button.addEventListener('pointerdown', (event) => event.preventDefault());
        button.addEventListener('click', () => void ports.dispatch(button.dataset.command!));
    });
    document
        .querySelectorAll<HTMLButtonElement>('[data-menu-command]')
        .forEach((button) =>
            button.addEventListener(
                'click',
                () => void ports.dispatch(button.dataset.menuCommand!),
            ),
        );
    const menus = [...document.querySelectorAll<HTMLDetailsElement>('.app-menu')];
    const closeMenus = (except?: Element | null) => {
        for (const menu of menus) if (menu !== except) menu.open = false;
    };
    for (const menu of menus) {
        menu.addEventListener('toggle', () => {
            if (menu.open) closeMenus(menu);
        });
        menu.addEventListener('click', (event) => {
            if ((event.target as Element).closest('button')) closeMenus();
        });
    }
    document.addEventListener(
        'pointerdown',
        (event) => {
            closeMenus((event.target as Element).closest?.('.app-menu'));
        },
        true,
    );
    document.addEventListener('focusin', (event) => {
        closeMenus((event.target as Element).closest?.('.app-menu'));
    });
    document.addEventListener(
        'keydown',
        (event) => {
            if (event.key !== 'Escape') return;
            const open = menus.find((menu) => menu.open);
            if (!open) return;
            event.preventDefault();
            closeMenus();
            open.querySelector('summary')?.focus();
        },
        true,
    );
    let menuFrame: Document | null = null;
    let menuFrameLifetime: AbortController | null = null;
    const syncMenuFrame = () => {
        const next = ports.frame?.contentDocument ?? null;
        if (next === menuFrame) return;
        menuFrameLifetime?.abort();
        menuFrame = next;
        menuFrameLifetime = next ? new AbortController() : null;
        next?.addEventListener('pointerdown', () => closeMenus(), {
            capture: true,
            signal: menuFrameLifetime!.signal,
        });
    };
    document.querySelectorAll<HTMLButtonElement>('button[data-mode]').forEach((button) => {
        button.addEventListener('pointerdown', (event) => event.preventDefault());
        button.addEventListener('click', () => mode(button.dataset.mode!));
    });
    let pointerZoom = false;
    $('zoom').addEventListener('pointerdown', () => {
        pointerZoom = true;
    });
    $('zoom').addEventListener('keydown', (event) => {
        pointerZoom = false;
        if (event.key === 'Enter' || event.key === 'Escape') {
            event.preventDefault();
            focusEditor();
        }
    });
    $<HTMLSelectElement>('zoom').addEventListener('change', (event) => {
        const value = (event.target as HTMLSelectElement).value;
        fitWidth = value === 'fit';
        if (!fitWidth) zoom = Number(value);
        applyZoom(ports.frame, true);
        if (pointerZoom) {
            pointerZoom = false;
            focusEditor();
        }
    });
    const splitter = $('splitter');
    let split = 45;
    const setSplit = (value: number) => {
        split = Math.max(25, Math.min(75, value));
        document.documentElement.style.setProperty('--split', `${split}%`);
        splitter.setAttribute('aria-valuenow', String(Math.round(split)));
    };
    splitter.addEventListener('keydown', (event) => {
        if (event.key === 'ArrowLeft' || event.key === 'ArrowRight') {
            event.preventDefault();
            setSplit(split + (event.key === 'ArrowLeft' ? -2 : 2));
        }
    });
    splitter.addEventListener('pointerdown', (event) => {
        splitter.focus({ preventScroll: true });
        splitter.setPointerCapture(event.pointerId);
        event.preventDefault();
    });
    splitter.addEventListener('pointermove', (event) => {
        if (splitter.hasPointerCapture(event.pointerId)) {
            const rect = $('workspace').getBoundingClientRect();
            setSplit(((event.clientX - rect.left) / rect.width) * 100);
        }
    });
    function shortcut(event: KeyboardEvent): boolean {
        if (event.isComposing || ports.sourceComposition || event.target === ports.filenameInput)
            return false;
        if (event.key === 'F6') {
            event.preventDefault();
            if (activePane === 'source') {
                if ($('workspace').dataset.mode !== 'split') mode('document');
                activePane = 'document';
                const p = ports.frame.contentWindow?.litrynPreview;
                if (!p?.focusInput(p.publication)) ports.frame.focus();
            } else {
                if ($('workspace').dataset.mode !== 'split') mode('source');
                ports.view.focus();
                activePane = 'source';
            }
            return true;
        }
        if (!(event.ctrlKey || event.metaKey) || event.altKey) return false;
        const key = event.key.toLowerCase();
        const action =
            key === 'z'
                ? event.shiftKey
                    ? 'redo'
                    : 'undo'
                : key === 'y' && !event.metaKey
                  ? 'redo'
                  : key === 'b'
                    ? 'bold'
                    : key === 'i'
                      ? 'italic'
                      : key === 'x' && event.shiftKey
                        ? 'strike'
                        : key === '.'
                          ? 'superscript'
                          : key === ','
                            ? 'subscript'
                            : key === 'f'
                              ? 'find'
                              : key === 's'
                                ? 'save'
                                : null;
        if (action) {
            event.preventDefault();
            void ports.dispatch(action);
            return true;
        }
        return false;
    }
    document.addEventListener('keydown', shortcut);
    window.addEventListener('resize', () => {
        if (!$('typography-panel').hidden) positionTypography();
        if (matchMedia('(max-width:900px)').matches && $('workspace').dataset.mode === 'split')
            mode('source', activePane === 'document');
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
        reuseStatistics,
        stageTiming,
        message,
        progress,
        statusText,
        status,
        nextPageCount,
        focusEditor,
        mode,
        applyZoom,
        showLineFacts,
        get typographyKey() {
            return typographyKey;
        },
        set typographyKey(value) {
            typographyKey = value;
        },
        get typographyState() {
            return typographyState;
        },
        set typographyState(value) {
            typographyState = value;
        },
        positionTypography,
        refreshTypography,
        beginTypographyAction,
        get pointerZoom() {
            return pointerZoom;
        },
        set pointerZoom(value) {
            pointerZoom = value;
        },
        splitter,
        get split() {
            return split;
        },
        set split(value) {
            split = value;
        },
        setSplit,
        shortcut,
    };
}

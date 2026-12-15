import { convertibleType, convertOnPlace } from './image_repair';
import { trapFocus } from './ui/kit/dialog';
import { pageRow, pageRowMenu } from './ui/pages/page_row';
import { embeddingOffers } from './ui/dialogs/embedding_licence';
import { EditorView } from '@codemirror/view';
import type { createLayersPanel } from './layers_panel';
import { createOutlinePanel } from './outline_panel';
import { restoredTarget, type Restored } from './edits/history_object';
import { showAdded, showRestored, watchChoice } from './ui/canvas/show_object';
import { objectByKey, objectChange, type CanvasObject } from './edits/object_change';
import { createCanvasOverlay, type CanvasContext, type CanvasTool } from './ui/canvas/overlay';
import { $ } from './dom';
import { whenShown } from './ui/kit/dom';
import { colorOf, paintOf, releaseColours } from './edits/paint_values';
import {
    carryDrafts,
    clearDrafts,
    keepChoice,
    formFields,
    writeChecked,
    writeField,
    writeRebuilt,
} from './form_draft';
import type { EditorPorts } from './editor_ports';
import { problemName } from './core/problem_names';
import { problemItems } from './ui/dialogs/export_problems';
import { objectSubject } from './core/selection';
import { currentTextObjects } from './core/text_objects_reading';
import type {
    PublishingState,
    PublishingChange,
    ExactInches,
    FrameField,
    ProofRequest,
    ContentAlign,
    GroupFit,
    SignedInches,
    BoxCorner,
    BoxEdge,
    BoxField,
    BoxPaint,
    BoxValues,
} from './protocol';
import { objectStyleChanges } from './edits/heading_source';
import { nameableStyle } from './edits/styles';
import { onChange } from './state/store';
import { inTextCommands } from './edits/in_text_commands';
import type { PageAction } from './state/events';
import {
    add,
    frameTextStates,
    grid,
    inchesOf,
    ownlyTransformed,
    objectKey,
    ordinalKey,
    ordinalShape,
    rational,
    treeShape,
} from './edits/geometry';
import { declaredArtwork, storyName, type HeadShow } from './protocol';
import { MOST_COLUMNS, producerName } from './edits/pages';
import { refusal, say, shown } from './messages/say';
import { keepOptions, writeDisabled } from './ui/kit/steady';
import { base64Encode } from './edits/base64';
import { loadPart } from './state/code_parts';
import { marginOverset } from './ui/properties/header_footer_facts';

const frameFields: FrameField[] = ['x', 'y', 'width', 'height', 'inset', 'gutter'];
// Parse UI quantities exactly. Native schema/planning still owns geometry.
function inches(text: string, scale = 1n): ExactInches {
    const spelling = text.trim();
    if (!/^[0-9]{1,20}(?:\.[0-9]{1,12}|\/[0-9]{1,20})?$/.test(spelling))
        throw refusal('publishing.number');
    const [whole, fraction] = spelling.split('.');
    const parts = spelling.split('/');
    let numerator = BigInt(fraction === undefined ? parts[0] : whole + fraction);
    let denominator =
        (fraction === undefined ? BigInt(parts[1] ?? '1') : 10n ** BigInt(fraction.length)) * scale;
    if (!denominator) throw refusal('publishing.number');
    let a = numerator,
        b = denominator;
    while (b) {
        const remainder = a % b;
        a = b;
        b = remainder;
    }
    numerator /= a;
    denominator /= a;
    if (numerator > (1n << 64n) - 1n || denominator > (1n << 64n) - 1n)
        throw refusal('publishing.number-too-large');
    return { numerator: String(numerator), denominator: String(denominator) };
}
// Read-only panel evidence. Source, operation admission and publication adoption
// stay with the session owner. Queries never acknowledge an explicit action.
/** What decorates a page: itself when declared, else the flow that generated it. */
function decorationOwnerOf(graph: PublishingState, pageId: string) {
    const page = graph.pages.find((row) => row.id === pageId);
    return !page ? '' : page.flow === null ? page.id : graph.flows[page.flow].id;
}

/** A declared page's or a flow's decorations, artwork names in paint order: its top-level
 * instance nodes with no id of their own. Null when they are by page (`first:`, `rest:`): those
 * are edited in source. */
function decorationsOf(graph: PublishingState | null, ownerId: string): string[] | null {
    if (!graph || graph.outcome !== 0) return [];
    const owner = graph.owners.findIndex(
        (row) => (row.kind === 'page' || row.kind === 'flow') && row.id === ownerId,
    );
    if (owner < 0) return [];
    const rows = graph.nodes.filter(
        (node) => node.owner === owner && node.kind === 'instance' && !node.id && node.depth === 0,
    );
    if (rows.some((node) => node.on !== 'all')) return null;
    return rows.map((node) => (node.artwork === undefined ? '' : graph.owners[node.artwork].id));
}

/** A length in points as the width and corner controls write it: up to four decimals. */
function pointsText(q: { numerator: string; denominator: string }) {
    return String(Math.round((Number(q.numerator) * 72 * 10000) / Number(q.denominator)) / 10000);
}

/** A box's paint choices (LANGUAGE §5): none, the built-in colours and the document's colours
 * and gradients (a fill and every line take either); a paint written otherwise than by a name
 * shows as written. */
function paintChoices(
    select: HTMLSelectElement,
    graph: PublishingState | null,
    paint: BoxPaint | undefined,
    lead?: string,
) {
    const option = (value: string, label = value) => {
        const o = document.createElement('option');
        o.value = value;
        o.textContent = label;
        select.append(o);
    };
    select.replaceChildren();
    // An action select's first entry chooses nothing.
    if (lead) option('', lead);
    option('none', 'None');
    if (paint?.kind === 'written') option('', 'As written in Source');
    for (const name of ['black', 'white', 'paper', 'registration']) option(name);
    for (const { id } of releaseColours(graph?.values ?? [])) option(id);
    for (const v of graph?.values ?? []) if (colorOf(v.spelled) || paintOf(v.spelled)) option(v.id);
    select.value =
        !paint || paint.kind === 'none'
            ? 'none'
            : paint.kind === 'written'
              ? ''
              : (paint.name ?? graph?.values[paint.value ?? -1]?.id ?? '');
}

/** Whether a field of the publishing controls is in use: work in flight disables their
 * fieldsets (sync), and a disabled fieldset takes the focus from its field. */
function fieldInUse(field: Element | null) {
    return (
        !!field?.closest('fieldset[id^="publishing-"]') && field.matches('select, input, textarea')
    );
}

export function createPublishing(
    ports: Pick<
        EditorPorts,
        | 'commands'
        | 'events'
        | 'store'
        | 'showObject'
        | 'showCaret'
        | 'showPage'
        | 'upToDate'
        | 'current'
        | 'busy'
        | 'querying'
        | 'pending'
        | 'disconnected'
        | 'sourceComposition'
        | 'continuation'
        | 'frame'
        | 'readPublishing'
        | 'readComposition'
        | 'queryOutline'
        | 'querySourceAt'
        | 'queryExplanation'
        | 'selectionKey'
        | 'showSource'
        | 'activePane'
        | 'view'
        | 'queryProof'
        | 'completePages'
        | 'settled'
        | 'holdCompletion'
        | 'bytes'
        | 'download'
        | 'selectStory'
        | 'changePublishing'
        | 'supplyLibrary'
        | 'queryTypography'
        | 'queryLibraries'
        | 'licenseEmbedding'
    >,
): { refreshPublishing(): void; revealSubject(): boolean } {
    // The Layers part loads when first shown, or when the Object menu first acts: until then no
    // object is hidden or locked, and there is nothing to draw.
    let layers: ReturnType<typeof createLayersPanel> | null = null;
    let loadingLayers: Promise<void> | null = null;
    const early = ports.events.on('object-action', (verb) => {
        void loadLayers().then(() => ports.events.emit('object-action', verb));
    });
    const layersPart = () => loadPart(() => import('./layers_panel'));
    const loadLayers = () =>
        (loadingLayers ??= layersPart().then(({ createLayersPanel }) => {
            early();
            layers = createLayersPanel({
                graph: () => graph,
                page: () => selectedPage,
                selectedObject: () => selectedObject,
                selectObject(id) {
                    selectedObject = id;
                    ports.showObject(objectSubject(graph, id, readPublication), true);
                    if (graph?.images.some((image) => objectKey(image) === id)) {
                        imageChoice.value = id;
                        imageValues();
                    }
                },
                change: (change) => workspaceChange(change),
                reveal(start, length) {
                    ports.showSource(true);
                    ports.view.dispatch({
                        selection: { anchor: start, head: start + length },
                        effects: EditorView.scrollIntoView(start, { y: 'center', x: 'start' }),
                    });
                    ports.activePane = 'source';
                    ports.view.focus();
                },
                root: () => ports.frame.contentDocument ?? null,
                retireEditing(stories) {
                    const preview = ports.frame.contentWindow?.litrynPreview;
                    const story = preview?.selectionState().story;
                    if (story && stories.has(story)) preview?.clearSelection?.();
                },
                length(value) {
                    const trimmed = value.trim(),
                        negative = trimmed.startsWith('-'),
                        exact = inches(negative ? trimmed.slice(1) : trimmed);
                    return { ...exact, negative: negative && exact.numerator !== '0' };
                },
                exact: (q) => exactText(q),
                source: (start, length) => ports.view.state.doc.sliceString(start, start + length),
                events: ports.events,
            });
            layers.render();
            part.inert = false;
        }));
    // Inert until then, so no control in it takes a click with nothing to handle it.
    const part = $('layers');
    whenShown(part, () => void loadLayers());
    const outlinePanel = createOutlinePanel(ports);
    const panel = $('publishing-panel'),
        choice = $<HTMLSelectElement>('publishing-story'),
        submit = $<HTMLButtonElement>('publishing-select'),
        composer = $<HTMLSelectElement>('publishing-composer'),
        frameChoice = $<HTMLSelectElement>('publishing-frame'),
        pageChoice = $<HTMLSelectElement>('publishing-page'),
        pageOrder = $<HTMLSelectElement>('publishing-page-order'),
        decorationOwner = $<HTMLSelectElement>('publishing-decorations-owner'),
        decorationArtwork = $<HTMLSelectElement>('publishing-decorations-artwork'),
        decorationFrame = $<HTMLSelectElement>('publishing-decorations-frame'),
        imageChoice = $<HTMLSelectElement>('publishing-image'),
        imagePage = $<HTMLSelectElement>('publishing-image-page'),
        imageFit = $<HTMLSelectElement>('publishing-image-fit'),
        imageAlign = $<HTMLSelectElement>('publishing-image-content-align'),
        graphicChoice = $<HTMLSelectElement>('publishing-graphic'),
        graphicPage = $<HTMLSelectElement>('publishing-graphic-page'),
        graphicShape = $<HTMLSelectElement>('publishing-graphic-shape'),
        afterChoice = $<HTMLSelectElement>('publishing-after');
    let documentId: string | null = null,
        key = '',
        readPublication = '',
        attempt = 0,
        reading = false;
    // The graph read in flight, which a proof waits for.
    let readingGraph: Promise<void> | null = null;
    let graph: PublishingState | null = null;
    let frameMode = false;
    let tool: CanvasTool = 'select';
    let selectedObject = '';
    // An id-less image a wrapping crop or fit moves from `#N` to `#N+1` (followWrap).
    let follow: { from: string; to: string; digest: string } | null = null,
        imageFollow = '';
    let selectedShape = '';
    let selectedOrdinals = '';
    let revealNode: number | null = null;
    let selectedPage = '';
    // The unit the editor's own page move just placed, and the source it moved it from.
    let movedUnit: { index: number; from: string } | null = null,
        followUnit: string | null = null;
    let workspaceKey = '';
    let displayedSelection: ReturnType<
        NonNullable<Window['litrynPreview']>['selectionState']
    > | null = null;
    let threadAfter = '';
    let placing: File | null = null;
    let interaction = 0;
    let focusRequest: {
        document: string;
        revision: string;
        interaction: number;
        prior: Set<string>;
    } | null = null;
    let focusRoot: Document | null = null;
    let focusLifetime: AbortController | null = null;
    const userInteraction = () => {
        ++interaction;
        focusRequest = null;
    };
    document.addEventListener('pointerdown', userInteraction, true);
    document.addEventListener('keydown', userInteraction, true);
    let capacityKey = '';
    let proofKey = '',
        proofAttempt = 0,
        proofBusy = false;
    // The export a document with problems is waiting on, asked once (LANGUAGE "Problems and their
    // stand-ins"): Show problems, the default, or Export anyway.
    let asked: Exclude<ProofRequest, { kind: 'preflight' }> | null = null;
    const text = (id: string, value: string) => {
        if ($(id).textContent !== value) $(id).textContent = value;
        // Show in Source reveals a refused frame's text only while the canvas line says so.
        if (id === 'publishing-canvas-error') revealNode = null;
    };
    const sourceKey = () =>
        ports.current ? `${ports.current.document}:${ports.current.revision}` : '';
    // Resolved occurrences are derived by composition (trust, fonts, text): the graph
    // is read again when the publication changes, even at the same source revision.
    const publicationKey = () => ports.current?.artifact?.publication ?? '';
    const pendingInput = () =>
        ports.sourceComposition ||
        ports.continuation.active ||
        !!ports.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent;
    // Why an action waits: a character being composed, or typed input still landing.
    const busy = () =>
        refusal(ports.sourceComposition ? 'editor.composing' : 'editor.still-updating');
    const changed = () => refusal('editor.changed-meanwhile');
    const idle = () =>
        !ports.busy &&
        !ports.querying &&
        !ports.pending.length &&
        !ports.disconnected &&
        !ports.sourceComposition;
    // The chosen story's composer is its text's composition (LANGUAGE §6), read from the
    // session once per story and source revision, when nothing is pending, the story list is not
    // being chosen from and no canvas gesture is under way (a read makes the session busy, which
    // disables that list and would end the gesture). Until it is read, and for text no story ID
    // names (a frame's own), the composer control is off.
    const addressable = (story: string) =>
        /^@@paginate[1-9][0-9]*$/.test(story) ||
        (story.length < 64 && /^[A-Za-z_][A-Za-z0-9_-]*$/.test(story));
    const composerWanted = () =>
        ports.current && choice.value ? `${sourceKey()}:${choice.value}` : '';
    let followedStory = '';
    // The canvas's gesture state, once the canvas exists (below).
    let gesturing = () => false;
    let composerShown = '',
        composerStory = '', // Its composer shown: the control stays on while it is read again.
        composerReading = false,
        composerTried = '',
        composerTries = 0;
    // Decided after the event that asked: a canvas press selects its object's story before its
    // gesture starts.
    const storyComposer = (): Promise<void> => Promise.resolve().then(readComposer);
    function readComposer(): Promise<void> {
        const current = ports.current,
            story = choice.value,
            wanted = composerWanted();
        if (
            !current ||
            !wanted ||
            wanted === composerShown ||
            composerReading ||
            gesturing() ||
            !idle() ||
            pendingInput() ||
            key !== sourceKey() ||
            document.activeElement === choice ||
            !addressable(story)
        )
            return Promise.resolve();
        if (composerTried !== wanted) {
            composerTried = wanted;
            composerTries = 0;
        }
        // A read that threw is tried once more; a refusal leaves the control off.
        if (composerTries++ >= 2) return Promise.resolve();
        composerReading = true;
        return ports
            .queryTypography({ story }, current.document, current.revision)
            .then((r) => {
                if (wanted !== composerWanted()) return;
                if (!r.status && r.composition) {
                    if (composer.value !== r.composition.composer)
                        composer.value = r.composition.composer;
                    composerShown = wanted;
                    composerStory = story;
                    composerTries = 0;
                } else composerTries = 2;
            })
            .catch(() => undefined)
            .finally(() => {
                composerReading = false;
                sync();
                void storyComposer();
            });
    }
    // Every document is a publication: its tools open by default once per
    // document. Applied on change only, so View toggles remain the person's choice.
    let shownFor = '';
    let storyShown = false;
    function workflowPanels() {
        const key = ports.current?.document ?? '';
        if (!ports.current || key === shownFor) return;
        shownFor = key;
        // Narrow layouts keep these as closed drawers. The left panel's markup is hidden until
        // here: unmounted, its forms have no handlers, so a click on one would submit the page.
        for (const shown of [panel, $('pages-panel')]) {
            shown.hidden = false;
            shown.dataset.open = 'false';
        }
    }
    function sync() {
        workflowPanels();
        if (documentId !== (ports.current?.document ?? null)) {
            documentId = ports.current?.document ?? null;
            key = '';
            storyShown = false;
            composerStory = '';
            graph = null;
            displayedSelection = null;
            frameMode = false;
            tool = 'select';
            selectedObject = selectedPage = threadAfter = workspaceKey = '';
            layers?.reset();
            placing = null;
            attempt++;
            choice.replaceChildren();
            pageOrder.replaceChildren();
            decorationOwner.replaceChildren();
            decorationArtwork.replaceChildren();
            imageChoice.replaceChildren();
            imagePage.replaceChildren();
            input('image-file').value = '';
            graphicChoice.replaceChildren();
            graphicPage.replaceChildren();
            text('publishing-action-error', '');
            text('publishing-query-error', '');
            text('publishing-canvas-error', '');
            proofAttempt++;
            proofKey = '';
            text('publishing-proof-error', '');
            text('publishing-proof-result', '');
            $('publishing-preflight-stories').replaceChildren();
        }
        // The controls follow the graph of the current source: a read of it (a publication's, the
        // selection's typography once typing rests) leaves them as they are, so a click then is
        // not lost. What they ask waits the read out (workspaceChange, the source barrier).
        const available = key === sourceKey() && graph?.outcome === 0;
        const hasStory = available && !!graph?.stories.length;
        // Steady while a key lands and the graph is read again (an action meanwhile is refused).
        if (idle() && key === sourceKey()) storyShown = hasStory;
        writeDisabled(choice, !storyShown);
        writeDisabled(composer, !storyShown || !choice.value || composerStory !== choice.value);
        writeDisabled($<HTMLFieldSetElement>('publishing-page-controls'), !available);
        const units = graph?.outcome === 0 ? pageUnits(graph) : [];
        const pageIndex = units.findIndex((unit) => unit.id === pageOrder.value);
        writeDisabled(
            $<HTMLButtonElement>('publishing-page-earlier'),
            !available || pageIndex <= 0,
        );
        writeDisabled(
            $<HTMLButtonElement>('publishing-page-later'),
            !available || pageIndex < 0 || pageIndex + 1 >= units.length,
        );
        text('publishing-flow', flowText());
        writeDisabled(submit, !storyShown || !ports.current?.authorized);
        writeDisabled(
            $<HTMLButtonElement>('publishing-canvas'),
            !available || !ports.current?.authorized,
        );
        writeDisabled($<HTMLFieldSetElement>('publishing-image-controls'), !available);
        writeDisabled(
            $<HTMLButtonElement>('publishing-image-apply'),
            $<HTMLButtonElement>('publishing-image-delete'),
            !available || !imageChoice.value,
        );
        writeDisabled($<HTMLFieldSetElement>('publishing-graphic-controls'), !available);
        writeDisabled(
            $<HTMLButtonElement>('publishing-graphic-apply'),
            $<HTMLButtonElement>('publishing-graphic-delete'),
            !available || !graphicChoice.value,
        );
        writeDisabled($<HTMLFieldSetElement>('publishing-decorations-controls'), !available);
        const decorations = decorationsOf(graph, decorationOwner.value);
        writeDisabled(
            $<HTMLButtonElement>('publishing-decorations-add'),
            !available || !decorations || !decorationArtwork.value,
        );
        writeDisabled(
            $<HTMLButtonElement>('publishing-decorations-remove'),
            !available || !decorations?.length,
        );
        writeDisabled(
            $<HTMLButtonElement>('publishing-decorations-detach'),
            !available ||
                !decorations?.includes(decorationArtwork.value) ||
                !graph?.pages.some(
                    (page) => page.id === decorationOwner.value && page.flow === null,
                ),
        );
        writeDisabled(
            $<HTMLButtonElement>('publishing-decorations-head'),
            $<HTMLButtonElement>('publishing-decorations-count'),
            !available || !decorationFrame.value,
        );
        writeDisabled($<HTMLFieldSetElement>('publishing-frame-controls'), !hasStory);
        const hasFrame =
            available && !!graph?.frames.some((frame) => frame.id === frameChoice.value);
        writeDisabled($<HTMLButtonElement>('publishing-frame-apply'), !hasFrame);
        writeDisabled($<HTMLButtonElement>('publishing-frame-delete'), !hasFrame);
        writeDisabled($<HTMLButtonElement>('publishing-fit'), !hasFrame);
        writeDisabled($<HTMLButtonElement>('publishing-extend'), !hasFrame);
        const full =
            ports.current?.compositionView === 'Publication' && !ports.current?.selectedStory;
        const proofCurrent = `${sourceKey()}:${ports.current?.artifact?.publication ?? ''}`;
        if (proofKey && proofKey !== proofCurrent) {
            proofKey = '';
            text('publishing-proof-result', say('publishing.preflight-stale'));
            $('publishing-preflight-stories').replaceChildren();
        }
        // Not disabled while a publication is on its way to the page or the session reads: the
        // proof waits for both. A graph this source refused takes them away.
        writeDisabled(
            $<HTMLFieldSetElement>('publishing-proof-controls'),
            (key === sourceKey() && !!graph && graph.outcome !== 0) ||
                !full ||
                !ports.current?.authorized ||
                proofBusy,
        );
        // The question an export of a document with problems asks lasts while they do.
        if (!problemCount()) asked = null;
        if ($('publishing-proof-problems').hidden !== !asked)
            $('publishing-proof-problems').hidden = !asked;
        $('publishing-tools').hidden = !full;
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            writeDisabled(
                $<HTMLButtonElement>('tool-' + name),
                !available || !full || pendingInput(),
            );
        for (const [id, on] of [
            ['publishing-frame-tool', frameMode && tool === 'select'],
            ['publishing-text-tool', !frameMode],
        ] as const)
            if ($(id).getAttribute('aria-pressed') !== String(on))
                $(id).setAttribute('aria-pressed', String(on));
        syncTextRefusals();
        syncCanvas();
        capacity();
        workspace();
        // The object is the subject only while the select tool holds it.
        ports.showObject(frameMode ? objectSubject(graph, selectedObject, readPublication) : null);
    }
    function syncCanvas() {
        canvas.sync(canvasContext(), !!graph && key !== '' && !!ports.current?.authorized, {
            tool,
            guidesOnly: !frameMode,
        });
    }
    function capacity() {
        // While a key lands the reports stand until the graph is read again; a page not yet
        // composed at it says so, as stale results never claim capacity.
        if (graph && key !== sourceKey() && capacityKey) return;
        const currentGraph = graph?.outcome === 0 && key === sourceKey() ? graph : null;
        const valid = !!currentGraph;
        const native =
            valid && ports.upToDate()
                ? ports.frame.contentWindow?.litrynPreview?.publishing?.()
                : null;
        const reports = currentGraph
            ? currentGraph.stories.map((story) => ({
                  id: story.id,
                  readonly: false,
                  unplaced: story.firstFrame === null,
                  overset: native?.find((item) => item.id === story.id)?.overset ?? null,
              }))
            : [];
        // Repeated text from artworks (`@page/use/item`) is read-only; the native report names it.
        if (currentGraph)
            for (const report of native ?? [])
                if (report.id.startsWith('@') && !reports.some((item) => item.id === report.id))
                    reports.push({
                        id: report.id,
                        readonly: true,
                        unplaced: false,
                        overset: report.overset ?? null,
                    });
        const signature = JSON.stringify(reports);
        if (signature === capacityKey) return;
        capacityKey = signature;
        const list = $('publishing-story-status');
        list.replaceChildren();
        // Visible in every workspace view; the detail list stays in Advanced publication.
        text(
            'capacity-status',
            reports
                .filter((r) => r.overset === true || r.unplaced)
                .map((r) => `${r.id}: ${r.unplaced ? 'unplaced' : 'overset'}`)
                .join(' · '),
        );
        text(
            'publishing-capacity',
            !valid
                ? ''
                : say(
                      reports.some((r) => r.overset === null)
                          ? 'publishing.capacity-composing'
                          : 'publishing.capacity',
                      {
                          overset: reports.filter((r) => r.overset === true).length,
                          unplaced: reports.filter((r) => r.unplaced).length,
                      },
                  ),
        );
        for (const report of reports) {
            const li = document.createElement('li');
            const label = document.createElement('span');
            const story = { story: report.id };
            label.textContent =
                say(
                    report.unplaced
                        ? 'publishing.story-unplaced'
                        : report.overset === true
                          ? 'publishing.story-overset'
                          : report.overset === false
                            ? 'publishing.story-fits'
                            : 'publishing.story-composing',
                    story,
                ) + ' ';
            if (report.readonly) {
                label.textContent =
                    marginOverset(report) ??
                    say(
                        report.overset === true
                            ? 'publishing.repeat-overset'
                            : report.overset === false
                              ? 'publishing.repeat-fits'
                              : 'publishing.repeat-composing',
                        story,
                    );
                li.append(label);
                list.append(li);
                continue;
            }
            const select = document.createElement('button');
            select.type = 'button';
            select.textContent = `Select ${report.id} controls`;
            select.addEventListener('click', () => {
                if (!idle() || pendingInput()) {
                    text('publishing-action-error', busy().message);
                    return;
                }
                choice.value = report.id;
                frameChoices();
                void storyComposer();
                choice.focus();
            });
            li.append(label, select);
            list.append(li);
        }
    }
    const input = (key: string) => $<HTMLInputElement>(`publishing-${key}`);
    // The edge each inspector's edge controls show and change, chosen by its Edge control.
    const chosenEdge: Record<'frame' | 'graphic', BoxEdge> = { frame: 'top', graphic: 'top' };
    // Which corner each Corner field shows and writes: all four, or one.
    const CORNERS: readonly BoxCorner[] = ['top-left', 'top-right', 'bottom-right', 'bottom-left'];
    const chosenCorner: Record<'frame' | 'graphic', BoxCorner | 'all'> = {
        frame: 'all',
        graphic: 'all',
    };
    const shownCorner: Record<'frame' | 'graphic', [string, BoxValues | undefined]> = {
        frame: ['', undefined],
        graphic: ['', undefined],
    };
    const cornerOf = (panel: 'frame' | 'graphic') => {
        const which = chosenCorner[panel];
        return which === 'all' ? undefined : which;
    };
    const shownBox: Record<'frame' | 'graphic', Parameters<typeof edgeValues>> = {
        frame: ['frame', false, undefined, { painted: false, width: null, named: false }],
        graphic: ['graphic', false, undefined, { painted: false, width: null, named: false }],
    };
    // An output's refusal reason or PDF/X-4 warning in the export dialog: its name, and Show in
    // source where it has a place (OUTPUT "PDF/X-4", LANGUAGE "Fonts").
    const reasonRow = (
        reason: { code: number; from: number | null; to: number | null },
        detail: string,
    ) => {
        const row = document.createElement('li');
        row.dataset.code = String(reason.code);
        row.textContent = `${problemName({ code: reason.code })}${detail}. `;
        const { from, to } = reason;
        if (from !== null && to !== null) {
            const button = document.createElement('button');
            button.type = 'button';
            button.textContent = 'Show in source';
            button.addEventListener('click', () => {
                if (
                    proofKey !== `${sourceKey()}:${ports.current?.artifact?.publication ?? ''}` ||
                    to > ports.view.state.doc.length
                ) {
                    text('publishing-proof-error', say('publishing.export-stale'));
                    return;
                }
                ports.showSource(true);
                ports.view.dispatch({
                    selection: { anchor: from, head: to },
                    effects: EditorView.scrollIntoView(from, { y: 'center', x: 'start' }),
                });
                ports.activePane = 'source';
                ports.view.focus();
            });
            row.append(button);
        }
        return row;
    };
    // The errors Problems lists: a document with any is exported only when the user says so.
    function errors() {
        return (ports.current?.problems ?? []).filter((p) => p.code < 4000);
    }
    function problemCount() {
        return errors().length;
    }
    function exportOrAsk(request: Exclude<ProofRequest, { kind: 'preflight' }>) {
        const listed = errors(),
            problems = listed.length;
        if (!problems) return void proof(request);
        asked = request;
        text(
            'publishing-proof-problems-text',
            problems === 1
                ? say('publishing.export-problem')
                : say('publishing.export-problems', { count: problems }),
        );
        const key = sourceKey();
        $('publishing-proof-problem-list').replaceChildren(
            ...problemItems(listed, problemName, {
                view: ports.view,
                asked: () => sourceKey() === key,
                show() {
                    $<HTMLDialogElement>('export-dialog').close();
                    ports.showSource(true);
                    ports.activePane = 'source';
                },
            }),
        );
        sync();
        $<HTMLButtonElement>('publishing-proof-show-problems').focus();
    }
    $('publishing-proof-show-problems').addEventListener('click', () => {
        asked = null;
        sync();
        $<HTMLDialogElement>('export-dialog').close();
        void ports.commands.run('view.workspace-review');
    });
    $('publishing-proof-anyway').addEventListener('click', () => {
        const request = asked;
        asked = null;
        sync();
        if (request) void proof({ ...request, problems: true });
    });
    async function proof(request: ProofRequest) {
        if (proofBusy) return;
        const mine = ++proofAttempt;
        text('publishing-proof-error', '');
        try {
            // Output reads every page: pages left pending are completed first (PUBLISHING), and
            // the proof waits, on the session's own transitions, for that publication to be shown
            // with the session idle and its graph read, the reads its showing starts included:
            // it never refuses for the completion it asked for. A change it did not make refuses.
            await ports.completePages();
            const completed = sourceKey();
            for (let reads = 0, turns = 0; ; ) {
                await ports.settled();
                if (sourceKey() !== completed) throw changed();
                if (pendingInput() || ++turns > 64) throw busy();
                if (readingGraph) await readingGraph;
                else if (key !== completed || readPublication !== publicationKey()) {
                    if (++reads > 3) throw busy();
                    await read();
                } else if (idle()) break;
            }
        } catch (error) {
            if (mine === proofAttempt) text('publishing-proof-error', shown(error));
            return;
        }
        // Nothing awaited since the loop's last check: the proof is asked in the same turn.
        if (mine !== proofAttempt) return;
        const current = ports.current,
            captured = sourceKey(),
            activeGraph = graph,
            publication = current?.artifact?.publication;
        try {
            if (
                !current ||
                !publication ||
                !idle() ||
                pendingInput() ||
                !ports.upToDate() ||
                key !== captured ||
                !activeGraph ||
                activeGraph.outcome !== 0
            )
                throw busy();
            proofBusy = true;
            sync();
            const result = await ports.queryProof(
                request,
                current.document,
                current.revision,
                publication,
            );
            if (mine !== proofAttempt || captured !== sourceKey()) return;
            if (
                ports.current?.artifact?.publication !== publication ||
                !ports.upToDate() ||
                pendingInput()
            )
                throw refusal('publishing.export-changed');
            proofKey = `${captured}:${publication}`;
            const list = $('publishing-preflight-stories');
            if (request.kind === 'preflight') {
                const report = result.preflight!;
                if (
                    report.pages !== activeGraph.pages.length ||
                    report.flags.length !==
                        activeGraph.stories.length + activeGraph.instances.length
                )
                    throw refusal('publishing.export-changed');
                list.replaceChildren();
                text(
                    'publishing-proof-result',
                    report.pages
                        ? say('publishing.preflight', {
                              pages: report.pages,
                              blocked: report.blocked,
                          })
                        : say('publishing.preflight-no-pages', { blocked: report.blocked }),
                );
                for (const [index, flags] of report.flags.entries()) {
                    if (!flags) continue;
                    const story = activeGraph.stories[index];
                    const instance = activeGraph.instances[index - activeGraph.stories.length];
                    const page = instance ? activeGraph.pages[instance.page] : null;
                    const item = instance ? activeGraph.furniture[instance.item] : null;
                    const row = document.createElement('li'),
                        button = document.createElement('button');
                    const reasons = [
                        'overset',
                        'unplaced',
                        'overfull',
                        'label or reference problem',
                    ]
                        .filter((_, bit) => flags & (1 << bit))
                        .join(', ');
                    row.textContent = `${story ? storyName(story.id) : `${producerName(graph!, page!.id)}/${item!.id}`}: ${reasons}. `;
                    button.type = 'button';
                    button.textContent = story
                        ? `Select ${storyName(story.id)} controls`
                        : `Select ${producerName(graph!, page!.id)} decorations`;
                    button.addEventListener('click', () => {
                        if (
                            proofKey !==
                                `${sourceKey()}:${ports.current?.artifact?.publication ?? ''}` ||
                            !idle() ||
                            pendingInput() ||
                            !ports.upToDate()
                        ) {
                            text('publishing-proof-error', say('publishing.preflight-stale'));
                            return;
                        }
                        if (story) {
                            choice.value = story.id;
                            frameChoices();
                            void storyComposer();
                            choice.focus();
                        } else {
                            // Repeated text is its artwork's: a declared page's or a flow's.
                            decorationOwner.value = decorationOwnerOf(graph!, page!.id);
                            decorationValues();
                            decorationOwner.focus();
                        }
                    });
                    row.append(button);
                    list.append(row);
                }
            } else if (result.proofRefusal?.length) {
                // What the output cannot take, each reason with its place (a face's licence too).
                const refused = result.proofRefusal;
                const kind = request.kind === 'pdfx' ? 'PDF/X-4' : request.kind.toUpperCase();
                list.replaceChildren(...refused.map((reason) => reasonRow(reason, '')));
                // A font whose licence forbids embedding: the person may hold one that allows it.
                if (refused.some((reason) => reason.code === 3360))
                    void embeddingOffers(
                        { ...ports, confirm: (question) => confirm(question) },
                        () => void proof(request),
                        (message) => text('publishing-proof-error', message),
                    ).then((rows) => list.append(...rows));
                text(
                    'publishing-proof-result',
                    refused.length === 1
                        ? say('publishing.proof-refused-one', { kind })
                        : say('publishing.proof-refused', { kind, count: refused.length }),
                );
            } else {
                const bytes = ports.bytes(result.proof!);
                const prefix = new TextDecoder().decode(bytes.subarray(0, 8));
                if (
                    prefix !==
                    (request.kind === 'pdf'
                        ? '%PDF-1.7'
                        : request.kind === 'pdfx'
                          ? '%PDF-1.6'
                          : '<svg xml')
                )
                    throw Error('Unexpected native proof format; no output downloaded.');
                const stem = current.name.replace(/\.litryn$/, '');
                const file =
                    request.kind === 'svg'
                        ? `${stem}-${request.page + 1}.svg`
                        : request.kind === 'pdfx'
                          ? `${stem}-x4.pdf`
                          : `${stem}.pdf`;
                ports.download(bytes, file);
                list.replaceChildren();
                // What PDF/X-4 wrote with a warning, which never refuses: each with its place.
                const warned = (request.kind === 'pdfx' && result.pdfxWarnings) || [];
                for (const warning of warned)
                    list.append(reasonRow(warning, ` (ICC version ${warning.version})`));
                text(
                    'publishing-proof-result',
                    warned.length === 0
                        ? say('publishing.exported', { file })
                        : warned.length === 1
                          ? say('publishing.exported-warning', { file })
                          : say('publishing.exported-warnings', { file, count: warned.length }),
                );
            }
        } catch (error) {
            if (mine === proofAttempt && captured === sourceKey())
                text('publishing-proof-error', shown(error));
        } finally {
            proofBusy = false;
            sync();
        }
    }
    // A form's Apply ends its drafts: the next render writes what the publication then holds.
    document.addEventListener(
        'submit',
        (event) => {
            if (event.target instanceof HTMLFormElement) clearDrafts(formFields(event.target));
        },
        true,
    );
    // View › Baseline Grid: screen-only lines, redrawn with every publication while shown.
    onChange(ports.store, (s) => s.workspace.baselineGrid, sync);
    // A reading of the objects in text draws their handles: the canvas alone takes it.
    onChange(ports.store, (s) => s.model.textObjects, syncCanvas);
    $('publishing-preflight').addEventListener('click', () => void proof({ kind: 'preflight' }));
    $('publishing-proof-pdf').addEventListener('click', () => exportOrAsk({ kind: 'pdf' }));
    // PDF/X-4 for a press, dated now (OUTPUT "PDF/X-4"): a tool setting, not source.
    $('publishing-proof-pdfx').addEventListener('click', () =>
        exportOrAsk({ kind: 'pdfx', time: Math.floor(Date.now() / 1000) }),
    );
    $('publishing-proof-svg').addEventListener('click', () => {
        exportOrAsk({ kind: 'svg', page: Number(input('proof-page').value) - 1 });
    });
    // Display numbers follow resolved page order. Generated pages also name their
    // flow occurrence (`@flow/N`), which is their identity.
    function pageLabel(state: PublishingState, index: number) {
        const page = state.pages[index];
        return page.flow === null
            ? `Page ${index + 1}`
            : `Page ${index + 1} · ${producerName(state, state.flows[page.flow].id)} · ${page.occurrence}`;
    }
    // Page order moves declaration units: declared pages and declared flows, a
    // flow with all its generated pages and the pages written in its text.
    function pageUnits(state: PublishingState) {
        const units: { id: string; label: string }[] = [];
        for (const [index, page] of state.pages.entries()) {
            // The blank page before a root spread is no unit: it follows the spread.
            if (page.opening === 'blank' && page.flow === null) continue;
            const owner = page.flow ?? page.written;
            const flow = owner == null ? null : state.flows[owner];
            const id = flow ? flow.id : page.id;
            if (units.at(-1)?.id === id) continue;
            units.push({
                id,
                label: flow
                    ? `${/^@/.test(id) ? producerName(state, id) : `Paginate ${id}`} (from page ${index + 1})`
                    : pageLabel(state, index),
            });
        }
        return units;
    }
    function pageUnit(state: PublishingState, id: string) {
        const page = state.pages.find((page) => page.id === id);
        const owner = page ? (page.flow ?? page.written) : null;
        return owner == null ? id : state.flows[owner].id;
    }
    function flowText() {
        const flow = ports.current?.flow;
        if (!flow) return '';
        if (flow.outcome === 'ready')
            return !flow.unplaced
                ? ''
                : flow.unplaced === 1
                  ? say('publishing.unplaced-one')
                  : say('publishing.unplaced-many', { count: flow.unplaced });
        if (flow.failed === null)
            return say(
                flow.outcome === 'unplaceable'
                    ? 'publishing.flow-unplaceable'
                    : 'publishing.flow-limit',
            );
        return say(
            flow.outcome === 'unplaceable'
                ? 'publishing.flow-unplaceable-in'
                : 'publishing.flow-limit-in',
            { paginate: graph?.flows[flow.failed]?.id ?? '' },
        );
    }
    function frameValues() {
        const frame = graph?.frames.find((frame) => frame.id === frameChoice.value);
        const values = frameFields.map((_, i) => {
            const value = frame?.lengths[i];
            return value ? exactText(value) : ['1', '1', '3', '2', '0', '0'][i]!;
        });
        /* A field the user has edited keeps its text across renders (form_draft.ts). */
        const owner = frame?.id ?? '';
        frameFields.forEach((key, i) => writeField(input(key), owner, values[i]!));
        // An auto-size frame's height is derived from its text (`grow`): shown, never written.
        input('height').readOnly = !!frame?.grow;
        input('height').title = frame?.grow
            ? say('publishing.height-grows', { direction: frame.grow })
            : '';
        writeField(input('columns'), owner, String(frame?.columns ?? 1));
        writeChecked(input('column-balance'), owner, frame?.columnBalance ?? false);
        if (frame && graph) pageChoice.value = graph.pages[frame.page].id;
        afterChoice.value = frame?.id ?? '';
        frameBoxValues(frame && frame.node !== null ? graph?.nodes[frame.node]?.box : undefined);
        frameShapeValues(frame);
    }
    // A frame's shape (LANGUAGE §5): a rectangle by its box, an ellipse of its box, or a
    // declared outline by name; one Undo step. Its size is then its shape's, so the width and
    // height fields are not its to change.
    const frameShape = $<HTMLSelectElement>('publishing-frame-shape');
    function frameShapeValues(frame: PublishingState['frames'][number] | undefined) {
        const shape = frame?.frameShape;
        const option = (value: string, label: string) => {
            const o = document.createElement('option');
            o.value = value;
            o.textContent = label;
            // Drawn in Source: shown, never chosen here.
            o.disabled = value === 'other';
            frameShape.append(o);
        };
        // Rebuilt each render, keeping what it showed (form_draft.ts keepChoice).
        keepChoice(frameShape, () => {
            frameShape.replaceChildren();
            option('rectangle', 'Rectangle');
            option('ellipse', 'Ellipse');
            const declared = (graph?.shapes ?? []).filter((s) => s.id);
            for (const s of declared) option(s.id, s.id);
            // Text on a path: one line along a declared outline.
            for (const s of declared) option('along:' + s.id, 'Along ' + s.id);
            if (
                shape?.kind === 'other' ||
                shape?.kind === 'rectangle' ||
                shape?.kind === 'along-other'
            )
                option('other', 'Drawn in Source');
        });
        const outline =
            shape?.outline !== null && shape?.outline !== undefined
                ? graph?.shapes.filter((s) => s.id)[shape.outline]?.id
                : undefined;
        writeField(
            frameShape,
            frameChoice.value,
            !shape
                ? 'rectangle'
                : shape.kind === 'named'
                  ? (outline ?? 'other')
                  : shape.kind === 'along'
                    ? outline
                        ? 'along:' + outline
                        : 'other'
                    : shape.kind === 'rectangle' || shape.kind === 'along-other'
                      ? 'other'
                      : shape.kind,
        );
        frameShape.disabled = !frame || frame.generated;
        for (const key of ['width', 'height'] as const) input(key).disabled = !!shape;
        const along = shape?.kind === 'along' || shape?.kind === 'along-other';
        writeField(pathSide, frameChoice.value, shape?.bottom ? 'bottom' : 'top');
        pathSide.disabled = !frame || frame.generated || !along;
        writeField(pathAlign, frameChoice.value, shape?.align ?? 'baseline');
        pathAlign.disabled = !frame || frame.generated || !along;
        writeField(pathEffect, frameChoice.value, shape?.effect ?? 'rainbow');
        pathEffect.disabled = !frame || frame.generated || !along;
        writeField(verticalAlign, frameChoice.value, frame?.verticalAlign ?? 'top');
        verticalAlign.disabled = !frame || frame.generated || along;
        writeField(firstBaseline, frameChoice.value, frame?.firstBaseline ?? 'ascent');
        firstBaseline.disabled = !frame || frame.generated || along;
        const fixed = frame?.firstBaseline === 'length';
        writeField(
            firstBaselineLength,
            frameChoice.value,
            fixed && frame ? pointsText(frame.firstBaselineLength) : '12',
        );
        firstBaselineLength.disabled = !frame || frame.generated || along || !fixed;
    }
    frameShape.addEventListener('change', () => {
        if (frameShape.value === 'other') return;
        boxEdit(frameChoice.value, 'shape', frameShape.value);
    });
    // A path frame's side: top, or bottom reading the path backwards; one Undo step.
    const pathSide = $<HTMLSelectElement>('publishing-frame-path-side');
    pathSide.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-side', pathSide.value),
    );
    // Which line of its text stands on the path: baseline (the default), center, ascender
    // or descender; one Undo step.
    const pathAlign = $<HTMLSelectElement>('publishing-frame-path-align');
    pathAlign.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-align', pathAlign.value),
    );
    // How each letter stands at its place: rainbow (the default), skew, ribbon, stair or
    // gravity; one Undo step.
    const pathEffect = $<HTMLSelectElement>('publishing-frame-path-effect');
    pathEffect.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-effect', pathEffect.value),
    );
    // Where the frame's composed text stands in its box (LANGUAGE §5): top (the default),
    // center, bottom or justify; one Undo step.
    const verticalAlign = $<HTMLSelectElement>('publishing-frame-vertical-align');
    verticalAlign.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'vertical-align', verticalAlign.value),
    );
    // Where each column's first baseline stands (LANGUAGE §5): ascent (the default), the cap
    // height, the x-height, the leading, or Fixed at the length in points beside it; one Undo step.
    const firstBaseline = $<HTMLSelectElement>('publishing-frame-first-baseline');
    const firstBaselineLength = $<HTMLInputElement>('publishing-frame-first-baseline-length');
    firstBaseline.addEventListener('change', () =>
        boxEdit(
            frameChoice.value,
            'first-baseline',
            firstBaseline.value === 'length' ? firstBaselineLength.value : firstBaseline.value,
        ),
    );
    firstBaselineLength.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'first-baseline', firstBaselineLength.value),
    );
    // A frame's own paint and corners (LANGUAGE §5): each control writes one option of the
    // chosen frame, one Undo step. A stroke written as a line's name is edited at its \let.
    function frameBoxValues(box: BoxValues | undefined) {
        const fill = $<HTMLSelectElement>('publishing-frame-fill'),
            stroke = $<HTMLSelectElement>('publishing-frame-stroke'),
            width = input('frame-stroke-width');
        paintChoices(fill, graph, box?.fill);
        paintChoices(stroke, graph, box?.stroke);
        // A column rule (LANGUAGE §5): a paint's name writes `column-rule: name` in place of
        // the line written there, None removes it; it shows no current value.
        const rule = $<HTMLSelectElement>('publishing-frame-column-rule');
        paintChoices(rule, graph, undefined, 'Choose…');
        rule.value = '';
        rule.disabled = !box;
        // A stroke by edge is edited edge by edge.
        const edged = box?.strokeForm === 'edges';
        stroke.disabled = box?.strokeForm === 'named' || edged;
        writeField(width, frameChoice.value, box?.strokeWidth ? pointsText(box.strokeWidth) : '1');
        width.disabled = !box || box.stroke.kind === 'none' || box.strokeForm === 'named' || edged;
        cornerValues('frame', frameChoice.value, box);
        // What it takes from its object style (LANGUAGE §6): a change here is the frame's own.
        const styled = box
            ? (['fill', 'stroke', 'corner'] as const).filter((k) => box.styled[k])
            : [];
        text(
            'publishing-frame-styled',
            styled.length ? say('publishing.frame-styled', { fields: styled.join(', ') }) : '',
        );
        edgeValues('frame', true, box, {
            painted: box ? box.stroke.kind !== 'none' : false,
            paint: box?.stroke,
            width: box?.strokeWidth ?? null,
            named: box?.strokeForm === 'named',
        });
    }
    // A box's stroke by edge (LANGUAGE §12): the chosen edge's paint and width, from its edge
    // record, or the box's one line when it is stroked whole (changing an edge then writes the
    // line out as its four edges). A line's name is edited at its \let; on a rounded box each
    // edge's line runs along its corners' arcs.
    // A box's Corner field (LANGUAGE §5): with All, its one radius, or empty when written per
    // corner; with one corner chosen, that corner's radius, 0 when square.
    function cornerValues(panel: 'frame' | 'graphic', owner: string, box: BoxValues | undefined) {
        shownCorner[panel] = [owner, box];
        const which = chosenCorner[panel];
        $<HTMLSelectElement>(`publishing-${panel}-corner-which`).value = which;
        const k = CORNERS.indexOf(which as BoxCorner);
        const corner = input(`${panel}-corner`);
        writeField(
            corner,
            `${owner}:${which}`,
            k >= 0
                ? box?.radii
                    ? pointsText(box.radii[k])
                    : '0'
                : box?.corner === 'record'
                  ? ''
                  : box?.radius && box.corner === 'length'
                    ? pointsText(box.radius)
                    : '0',
        );
        corner.placeholder = k < 0 && box?.corner === 'record' ? 'per corner' : '';
    }
    function edgeValues(
        panel: 'frame' | 'graphic',
        enabled: boolean,
        box: BoxValues | undefined,
        whole: { painted: boolean; paint?: BoxPaint; width: SignedInches | null; named: boolean },
    ) {
        shownBox[panel] = [panel, enabled, box, whole];
        const choice = $<HTMLSelectElement>(`publishing-${panel}-edge`),
            paint = $<HTMLSelectElement>(`publishing-${panel}-edge-paint`),
            width = input(`${panel}-edge-width`);
        choice.value = chosenEdge[panel];
        const edge = box?.edges?.find((e) => e.edge === chosenEdge[panel]);
        const shown = box?.edges
            ? { paint: edge?.paint, width: edge?.width ?? null, named: edge?.form === 'named' }
            : whole.painted
              ? {
                    paint: whole.paint ?? { kind: 'written' as const },
                    width: whole.width,
                    named: whole.named,
                }
              : { paint: undefined, width: null, named: false };
        paintChoices(paint, graph, shown.paint);
        const selected = panel === 'frame' ? frameChoice.value : graphicChoice.value;
        writeField(
            width,
            `${selected}:${chosenEdge[panel]}`,
            shown.width ? pointsText(shown.width) : '1',
        );
        const off = !enabled;
        choice.disabled = off;
        paint.disabled = off || shown.named;
        width.disabled = off || shown.named || !shown.paint || shown.paint.kind === 'none';
    }
    function frameChoices() {
        const remembered = frameChoice.value;
        const rememberedPage = followUnit ?? pageOrder.value;
        followUnit = null;
        frameChoice.replaceChildren();
        pageChoice.replaceChildren();
        pageOrder.replaceChildren();
        afterChoice.replaceChildren();
        const add = (select: HTMLSelectElement, value: string, label = value) => {
            const option = document.createElement('option');
            option.value = value;
            option.textContent = label;
            select.append(option);
        };
        add(afterChoice, '', 'Start of story');
        const objectStyle = $<HTMLSelectElement>('object-style');
        const objectNamed = objectStyle.value;
        objectStyle.replaceChildren();
        add(objectStyle, '', 'None');
        for (const named of graph?.outcome === 0 ? graph.styles : [])
            if (nameableStyle(named.id)) add(objectStyle, named.id);
        objectStyle.value = objectNamed;
        if (objectStyle.selectedIndex < 0) objectStyle.value = '';
        // The mask tool's artworks (LANGUAGE §10); None takes a mask away.
        const mask = $<HTMLSelectElement>('object-mask');
        const masked = mask.value;
        mask.replaceChildren();
        add(mask, '', 'None');
        for (const owner of graph?.outcome === 0 ? graph.owners : [])
            if (owner.kind === 'artwork' && declaredArtwork(owner.id)) add(mask, owner.id);
        mask.value = masked;
        if (mask.selectedIndex < 0) mask.value = '';
        if (!graph || graph.outcome !== 0) return;
        const story = graph.stories.findIndex((story) => story.id === choice.value);
        // Generated body frames belong to their flow; they are not editable frames.
        const frames = graph.frames.filter((frame) => frame.story === story && !frame.generated);
        for (const frame of frames) {
            add(frameChoice, frame.id);
            add(afterChoice, frame.id);
        }
        for (const [index, page] of graph.pages.entries())
            add(
                pageChoice,
                page.id,
                page.id.startsWith('@')
                    ? pageLabel(graph, index)
                    : `${pageLabel(graph, index)} (${page.id})`,
            );
        const units = pageUnits(graph);
        for (const unit of units) add(pageOrder, unit.id, unit.label);
        if (units.some((unit) => unit.id === rememberedPage)) pageOrder.value = rememberedPage;
        if (frames.some((frame) => frame.id === remembered)) frameChoice.value = remembered;
        const order: string[] = [];
        let at = graph.stories[story]?.firstFrame ?? null;
        for (let visits = 0; at !== null && visits < graph.frames.length; visits++) {
            const frame = graph.frames[at];
            order.push(frame.id);
            at = frame.next;
        }
        input('order').value = order.join(', ');
        frameValues();
        decorationChoices();
        graphicChoices();
        imageChoices();
        sync();
    }
    // Properties' Composition section reads the document's settings while it shows. Both
    // readings take the session's one query slot: the graph's goes first, since the canvas and
    // Layers act on it, the composition's waits for the slot, and a reading of a new revision is
    // followed by the graph's. Neither starts while source or a render is in flight.
    function readComposition() {
        if (
            panel.hidden ||
            ports.busy ||
            ports.pending.length ||
            ports.disconnected ||
            ports.sourceComposition ||
            ports.store.get().selection.subject.kind !== 'nothing'
        )
            return;
        const at = () => {
            const reading = ports.store.get().model.composition;
            return reading && `${reading.document}:${reading.revision}`;
        };
        const before = at();
        void ports.readComposition().then(() => {
            if (at() !== before) void read();
        });
    }
    async function read() {
        sync();
        if (
            reading ||
            !ports.current ||
            !idle() ||
            (key === sourceKey() && readPublication === publicationKey())
        )
            return readComposition();
        const captured = sourceKey(),
            capturedPublication = publicationKey();
        let leaveStory = false;
        reading = true;
        let readDone = () => {};
        readingGraph = new Promise<void>((resolve) => (readDone = resolve));
        try {
            const query = ports.readPublishing();
            readComposition();
            const result = await query;
            if (captured !== sourceKey() || ports.pending.length) return;
            key = captured;
            readPublication = capturedPublication;
            graph = result.publishing ?? null;
            // A page without an id is `@pageN` of one revision, numbered in source order: after
            // the editor's own page move, the selection follows the moved unit to its new place.
            if (graph && movedUnit && movedUnit.from !== captured) {
                const unit = pageUnits(graph)[movedUnit.index],
                    page = !unit
                        ? undefined
                        : (graph.pages.find((p) => p.id === unit.id) ??
                          graph.pages.find((p) => {
                              const owner = p.flow ?? p.written;
                              return owner !== null && graph!.flows[owner].id === unit.id;
                          }));
                if (page) selectedPage = page.id;
                followUnit = unit?.id ?? null;
                movedUnit = null;
            }
            // An object with no id is `#N` of one revision: once the tree changes shape, N may
            // name another object, so that selection is dropped.
            const shape = treeShape(graph);
            if (shape !== selectedShape) {
                const moved = followed(graph);
                const keep = (held: string) => (moved && held === moved.from ? moved.to : '');
                imageFollow = keep(imageChoice.value);
                for (const held of [imageChoice, graphicChoice])
                    if (held.value.startsWith('#')) held.value = '';
                if (selectedObject.startsWith('#')) selectedObject = keep(selectedObject);
            }
            selectedShape = shape;
            // An id-less frame, page or paginate is `@frameN`, `@pageN` or `@paginateN` (its text
            // `@@frameN`, `@@paginateN`) of one revision likewise: once an id-less one is written
            // before it, N names another, so a held choice of one is dropped, and a story view of
            // such a text returns to the publication.
            const numbered = ordinalShape(graph);
            if (numbered !== selectedOrdinals) {
                if (ordinalKey(selectedObject)) selectedObject = '';
                if (ordinalKey(selectedPage)) selectedPage = '';
                for (const held of [choice, frameChoice, pageOrder])
                    if (ordinalKey(held.value)) held.value = '';
                leaveStory = ordinalKey(ports.current?.selectedStory ?? '');
            }
            selectedOrdinals = numbered;
            if (result.status || !graph) throw refusal('editor.not-current');
            const remembered = choice.value;
            keepOptions(
                choice,
                graph.outcome === 0
                    ? graph.stories.map((story) => [
                          story.id,
                          `${storyName(story.id)}${story.firstFrame === null ? ' · unplaced' : ''}`,
                      ])
                    : [],
            );
            if (graph.outcome === 0) {
                const selected = ports.current?.selectedStory ?? remembered;
                if (graph.stories.some((story) => story.id === selected)) choice.value = selected;
                text('publishing-query-error', '');
                frameChoices();
                await storyComposer();
                void followRestored();
            } else {
                // Every nonzero outcome is a source-located refusal of the whole graph.
                const reason =
                    [
                        'structure',
                        'unsupported value',
                        'duplicate name',
                        'missing reference',
                        'cycle',
                        'geometry',
                        'library dependency',
                    ][graph.outcome - 1] ?? `outcome ${graph.outcome}`;
                text('publishing-query-error', say('publishing.graph-refused', { reason }));
            }
        } catch (error) {
            if (captured !== sourceKey() || ports.pending.length) return;
            key = captured;
            readPublication = capturedPublication;
            graph = null;
            text('publishing-query-error', shown(error));
        } finally {
            reading = false;
            readingGraph = null;
            readDone();
            sync();
            readComposition();
            if (leaveStory) show(null);
            // A status refresh while this query was pending could not start another
            // read. Hand it back to the current document or publication; never replay
            // an action.
            if (captured !== sourceKey() || capturedPublication !== publicationKey())
                queueMicrotask(() => void read());
        }
    }
    /** The key of the publication and source the canvas stands on, idle or not: a read in
     * flight changes neither, so a gesture on it goes on and its change waits the read out. */
    function canvasKey() {
        const state = ports.current;
        return !state ||
            key !== sourceKey() ||
            graph?.outcome !== 0 ||
            ports.pending.length ||
            ports.disconnected ||
            ports.sourceComposition ||
            pendingInput() ||
            !ports.upToDate() ||
            state.selectedStory ||
            state.compositionView !== 'Publication' ||
            !ports.frame.contentDocument
            ? ''
            : `${sourceKey()}:${state.artifact?.publication}`;
    }
    function canvasContext(): CanvasContext | null {
        const state = ports.current,
            held = canvasKey();
        const root = ports.frame.contentDocument;
        if (!state || !held || !idle() || !graph || !root) return null;
        return {
            key: held,
            document: state.document,
            revision: state.revision,
            graph,
            root,
            tool,
            guidesOnly: !frameMode,
            gridLines: ports.store.get().workspace.baselineGrid,
            cropTarget: tool === 'crop' ? selectedObject : '',
            selected: selectedObject,
            inText: commandsInText(ports.store.get().model.textObjects, state),
        };
    }
    const commandsInText = inTextCommands();
    /* Each frame's reach for visual text: plain, mapped by a translation, or refused with a reason. */
    function textStates() {
        return graph && graph.outcome === 0 ? frameTextStates(graph) : [];
    }
    function textRefused(frame?: PublishingState['frames'][number]) {
        const state = textStates().find((s) => s.id === frame?.id);
        text('publishing-canvas-error', state?.reason || say('publishing.frame-no-caret'));
        revealNode = frame ? frame.node : null;
    }
    function syncTextRefusals() {
        const preview = ports.frame.contentWindow?.litrynPreview;
        if (!preview || key !== sourceKey()) return;
        // A graph refused or unread for this source places no frame: the page waits for none.
        preview.setFrameMap?.(
            preview.publication,
            graph?.outcome === 0 ? textStates() : null,
            (id) => textRefused(graph?.frames.find((frame) => frame.id === id)),
        );
    }
    // A click on an object selects it and opens Properties on it; Undo selects it (`open` false)
    // and leaves the panels as they are.
    function selectOnCanvas(frame: CanvasObject, open = true) {
        if (!graph) return;
        selectedObject = objectKey(frame);
        ports.showObject(objectSubject(graph, selectedObject, readPublication), true);
        selectedPage = graph.pages[frame.page].id;
        if (open) {
            $<HTMLDetailsElement>('publication-advanced').open = false;
            panel.hidden = false;
            panel.dataset.open = 'true';
        }
        if ('shape' in frame) {
            graphicChoice.value = objectKey(frame);
            graphicValues();
            workspace();
            return;
        }
        if ('digest' in frame) {
            imageChoice.value = objectKey(frame);
            imageValues();
            workspace();
            return;
        }
        const story = graph.stories[frame.story];
        if (choice.value !== story.id) {
            choice.value = story.id;
            frameChoices();
        }
        frameChoice.value = frame.id;
        frameValues();
        workspace();
    }
    // Undo or Redo of an object's step selects the object it changed and shows it, once the
    // publication of that revision is read (edits/history_object): at once when it already is,
    // else after that reading, and never over a choice the person made since.
    type Following = Restored & { document: string; choice: ReturnType<typeof watchChoice> };
    // The step waiting for its publication; the one last taken, which a later step supersedes.
    let restored: Following | null = null,
        latest: Following | null = null;
    ports.events.on('history-object', (r) => {
        latest?.choice.stop();
        const view = typeof window === 'undefined' ? null : window;
        const choice = watchChoice([view, ports.frame.contentWindow]);
        restored = latest = { ...r, document: ports.current?.document ?? '', choice };
        if (!reading) void followRestored();
    });
    async function followRestored() {
        const r = restored;
        const read = (at: Following) =>
            ports.current?.document === at.document && key === `${at.document}:${at.revision}`;
        if (
            r &&
            (ports.current?.document !== r.document || ports.current.revision !== r.revision)
        ) {
            r.choice.stop();
            restored = null;
        }
        if (!r || !graph || graph.outcome !== 0 || !read(r)) return;
        restored = null;
        await ports.commands.run('object.read-in-text');
        r.choice.stop();
        if (latest !== r || graph?.outcome !== 0 || !read(r) || r.choice.made) return;
        const objects = currentTextObjects(ports.store.get(), ports.current);
        const target = restoredTarget(graph, objects, r, selectedObject);
        const object = target?.kind === 'object' ? objectByKey(graph, target.key) : undefined;
        if (object) selectOnCanvas(object, false);
        else if (target) await ports.commands.run('object.select-in-text', target.key);
        const page =
            object?.page ?? objects?.find((o) => `${o.story} ${o.figure}` === target?.key)?.page;
        if (target) requestAnimationFrame(() => showRestored(ports.frame, target, page ?? null));
    }
    const canvas = createCanvasOverlay({
        context: canvasContext,
        held: canvasKey,
        layerBlocked: (id) => layers?.blocked(id) ?? false,
        select: (frame) => selectOnCanvas(frame),
        edit: (frame, context) => void editFrame(frame, `${context.document}:${context.revision}`),
        create: (page, bounds, context) => void createObject(page, bounds, context),
        readInText: (painted, wanted) =>
            void ports.commands.run('object.read-in-text', wanted ? undefined : painted),
        selectInText: (key) => void ports.commands.run('object.select-in-text', key),
        action: (action, object) => {
            selectedObject = objectKey(object);
            if (action === 'thread') beginThread(object);
            else void objectAction(action);
        },
        report: (message, captured) => {
            if (captured.document === ports.current?.document)
                text('publishing-canvas-error', message);
        },
        refusedText: (frame) => textRefused(frame),
        relationship(bound, intention, captured) {
            pendingRelationship = { bound, intention, document: captured.document };
            $('relationships').hidden = false;
            relationshipsRender();
        },
        async change(intention, captured) {
            const action = ++attempt;
            text('publishing-canvas-error', '');
            try {
                if (canvasKey() !== captured.key) throw refusal('publishing.select-again');
                followWrap(intention);
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                follow = null;
                if (ports.current?.document === captured.document && action === attempt)
                    text('publishing-canvas-error', shown(error));
            } finally {
                sync();
                void read();
            }
        },
    });
    gesturing = canvas.gesturing;
    // Completion starts after a gesture, a waiting press or a field in use; installs after a drag.
    ports.holdCompletion(() => gesturing() || fieldInUse(document.activeElement), canvas.moving);
    for (const [id, value] of [
        ['publishing-frame-tool', true],
        ['publishing-text-tool', false],
    ] as const) {
        $(id).addEventListener(
            'pointerdown',
            (event) => {
                if (pendingInput()) {
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    text('publishing-canvas-error', busy().message);
                }
            },
            true,
        );
        $(id).addEventListener('click', () => {
            if (pendingInput()) {
                text('publishing-canvas-error', busy().message);
                return;
            }
            frameMode = value;
            tool = 'select';
            threadAfter = '';
            refreshPublishing();
        });
    }
    function refreshPublishing() {
        sync();
        queueMicrotask(() => void read());
    }
    // File › Document Settings: nothing is selected, on the canvas or in the text, so Properties
    // shows the page and the document.
    ports.events.on('show-document', () => {
        selectedObject = '';
        frameMode = false;
        tool = 'select';
        ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
        displayedSelection = null;
        ports.showPage(selectedPage, true);
        panel.hidden = false;
        panel.dataset.open = 'true';
        refreshPublishing();
    });
    // Window › Properties shows or hides its panel.
    ports.events.on('toggle-panel', (name) => {
        if (name === 'properties') {
            panel.hidden = !panel.hidden;
            panel.dataset.open = String(!panel.hidden);
            refreshPublishing();
        }
    });
    $('publication-advanced').addEventListener('toggle', () => sync());
    $('publishing-refresh').addEventListener('click', () => {
        key = '';
        refreshPublishing();
    });
    // Refuse before focus changes can cancel preedit/accepted continuation.
    panel.addEventListener(
        'pointerdown',
        (event) => {
            if (pendingInput()) {
                event.preventDefault();
                event.stopImmediatePropagation();
                sync();
                attempt++;
                text('publishing-action-error', busy().message);
            }
        },
        true,
    );
    choice.addEventListener('change', () => {
        frameChoices();
        sync();
        void storyComposer();
    });
    choice.addEventListener('blur', () => void storyComposer());
    composer.addEventListener('change', () =>
        $<HTMLFormElement>('publishing-composer-form').requestSubmit(),
    );
    $('publishing-composer-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            story = choice.value,
            value = composer.value,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                if (
                    key !== sourceKey() ||
                    !graph?.stories.some((item) => item.id === story) ||
                    (value !== 'paragraph' && value !== 'line')
                )
                    throw changed();
                await ports.changePublishing(
                    {
                        kind: 'story-composition',
                        story,
                        field: 'composer',
                        inherit: false,
                        value: value === 'line' ? 1 : 0,
                    },
                    captured.document,
                    captured.revision,
                );
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                // A refused change leaves the revision: the shown composer is read again.
                composerShown = '';
                sync();
                void read();
                void storyComposer();
            }
        })();
    });
    // A drawn shape or image in a list: what it is and its `#N` (neither has an id).
    const shapeNames = {
        rectangle: 'Rectangle',
        ellipse: 'Ellipse',
        line: 'Line',
        path: 'Path',
        shape: 'Shape',
    };
    // A drawn outline by its declared name, or a boolean by its operation.
    const leafLabel = (
        o: PublishingState['graphics'][number] | PublishingState['images'][number],
    ) =>
        `${
            'digest' in o
                ? 'Image'
                : o.shape !== 'shape' || !o.outline
                  ? shapeNames[o.shape]
                  : ['union', 'intersect', 'subtract'].includes(o.outline)
                    ? o.outline[0].toUpperCase() + o.outline.slice(1)
                    : o.outline
        } ${objectKey(o)}`;
    const addOption = (select: HTMLSelectElement, value: string, label = value) => {
        const option = document.createElement('option');
        option.value = value;
        option.textContent = label;
        select.append(option);
    };
    // A shape's stroke (LANGUAGE §5): each control writes one part into its `stroke:`, one
    // Undo step; a part the shape does not take, a stroke that paints nothing, and a line's name
    // (edited at its \let) leave the controls off.
    const strokeParts = ['width', 'dash', 'cap', 'join', 'position', 'start', 'end'] as const;
    // What each control shows with no stroke written: the line record's own defaults.
    const strokeDefaults: Record<(typeof strokeParts)[number], string> = {
        width: '1',
        dash: 'solid',
        cap: 'butt',
        join: 'miter',
        position: 'center',
        start: 'none',
        end: 'none',
    };
    const strokeControl = (part: (typeof strokeParts)[number]) =>
        $(`publishing-graphic-line-${part}`) as HTMLInputElement | HTMLSelectElement;
    // Print colour (LANGUAGE §5): the shape's fill, or a line's stroke, written as CMYK, and
    // which of its paints overprint. Each is one checked edit of the shape.
    const inkInputs = ['c', 'm', 'y-ink', 'k'].map((id) => input('graphic-' + id));
    const overprintChoice = $<HTMLSelectElement>('publishing-graphic-overprint');
    const wrapChoice = $<HTMLSelectElement>('publishing-graphic-wrap');
    const wrapGap = input('graphic-wrap-gap');
    const wrapSide = $<HTMLSelectElement>('publishing-graphic-wrap-side');
    function printValues(g: PublishingState['graphics'][number] | null) {
        const cmyk = g?.cmyk;
        const owner = g ? objectKey(g) : '';
        inkInputs.forEach((control, k) => {
            writeField(control, owner, cmyk ? String(cmyk[k]! / 100) : k === 3 ? '100' : '0');
            control.disabled = !g;
        });
        $<HTMLButtonElement>('publishing-graphic-cmyk').disabled = inkInputs[0]!.disabled;
        writeField(overprintChoice, owner, g?.overprint ?? 'none');
        overprintChoice.disabled = !g;
        // Text wrap (LANGUAGE §5): a rectangle or ellipse on a page wraps the text beside it.
        writeField(wrapChoice, owner, g?.wrap ?? 'none');
        // Its gap as written: points, none, or by edge (shown in Source only).
        const gap = g?.wrapGap ?? '';
        writeField(wrapGap, owner, gap === 'edges' ? '' : gap);
        wrapGap.placeholder = gap === 'edges' ? 'by edge' : '0';
        // Any drawn shape on a page wraps, in groups too, what shows of it under a clip;
        // one drawn from an artwork is refused when written.
        wrapChoice.disabled = wrapGap.disabled = !g;
        // Its side: both sets the text on both sides of it.
        writeField(wrapSide, owner, g?.wrapSide ?? 'largest');
        wrapSide.disabled =
            wrapChoice.disabled || !g || (g.wrap !== 'bounds' && g.wrap !== 'outline');
        // Around its outline: a line has none to follow.
        for (const option of wrapChoice.querySelectorAll('option'))
            if (option.value === 'outline') option.disabled = g?.shape === 'line';
        // A line has a stroke only.
        for (const option of overprintChoice.querySelectorAll('option'))
            option.disabled =
                g?.shape === 'line' && (option.value === 'fill' || option.value === 'both');
    }
    function printEdit(
        part: 'cmyk' | 'overprint' | 'wrap' | 'wrap-gap' | 'wrap-side',
        value: string,
        refused:
            | 'publishing.cmyk-refused'
            | 'publishing.overprint-refused'
            | 'publishing.wrap-refused'
            | 'publishing.wrap-side-refused'
            | 'publishing.wrap-gap-refused',
    ) {
        const live = ports.current,
            graphicId = graphicChoice.value;
        if (!live || !graph?.graphics.some((g) => objectKey(g) === graphicId)) return;
        text('publishing-action-error', '');
        void ports
            .changePublishing(
                { kind: 'graphic-line', graphic: graphicId, part, value },
                live.document,
                live.revision,
            )
            .catch(() => text('publishing-action-error', say(refused)));
    }
    $('publishing-graphic-cmyk').addEventListener('click', () => {
        const shares = inkInputs.map((control) => control.value.trim());
        if (shares.some((v) => !/^\d{1,3}(?:\.\d{1,2})?$/.test(v) || Number(v) > 100)) {
            text('publishing-action-error', say('publishing.cmyk-values'));
            return;
        }
        // As source writes a number: no trailing zero after the point.
        const spelled = shares.map((v) => String(Number(v)));
        printEdit('cmyk', spelled.join(' '), 'publishing.cmyk-refused');
    });
    overprintChoice.addEventListener('change', () =>
        printEdit('overprint', overprintChoice.value, 'publishing.overprint-refused'),
    );
    wrapChoice.addEventListener('change', () =>
        printEdit('wrap', wrapChoice.value, 'publishing.wrap-refused'),
    );
    wrapSide.addEventListener('change', () =>
        printEdit('wrap-side', wrapSide.value, 'publishing.wrap-side-refused'),
    );
    wrapGap.addEventListener('change', () => {
        const gap = wrapGap.value.trim();
        if (!/^\d{1,4}(?:\.\d{1,2})?$/.test(gap)) {
            text('publishing-action-error', say('publishing.wrap-gap-value'));
            return;
        }
        printEdit('wrap-gap', String(Number(gap)), 'publishing.wrap-gap-refused');
    });
    function strokeValues(g: PublishingState['graphics'][number] | null) {
        const stroke = g?.stroke;
        const kind = shape(g);
        // A rectangle's or ellipse's whole stroke by name (a line's paint is its swatch). The
        // record names no paint, so a painted one shows as written; a line's name and a stroke
        // by edge are edited at the \let and edge by edge.
        const paint = $<HTMLSelectElement>('publishing-graphic-stroke-paint');
        paintChoices(
            paint,
            graph,
            stroke?.painted && stroke.form !== 'none' ? { kind: 'written' } : { kind: 'none' },
        );
        paint.disabled =
            !g ||
            (kind !== 'rectangle' && kind !== 'ellipse') ||
            stroke?.form === 'named' ||
            stroke?.form === 'edges';
        const heads = kind === 'line' || kind === 'path' || kind === 'named';
        for (const part of strokeParts) {
            const control = strokeControl(part);
            const taken =
                part === 'position'
                    ? kind !== 'line'
                    : part === 'start' || part === 'end'
                      ? heads
                      : true;
            control.disabled =
                !g ||
                !stroke ||
                !stroke.painted ||
                stroke.form === 'named' ||
                stroke.form === 'edges' ||
                !taken;
            control.value =
                part === 'width'
                    ? stroke
                        ? points(stroke.width)
                        : '1'
                    : stroke
                      ? stroke[part]
                      : strokeDefaults[part];
        }
    }
    // Which parts a shape takes: a line no align; a line, a path and a declared outline heads.
    const shape = (g: PublishingState['graphics'][number] | null | undefined) =>
        !g
            ? null
            : g.shape === 'shape' && !['union', 'intersect', 'subtract'].includes(g.outline)
              ? 'named'
              : g.shape;
    // A width in points, as the width control writes it: up to four decimals.
    const points = (q: { numerator: string; denominator: string }) =>
        String(Math.round((Number(q.numerator) * 72 * 10000) / Number(q.denominator)) / 10000);
    const strokePaint = $<HTMLSelectElement>('publishing-graphic-stroke-paint');
    strokePaint.addEventListener('change', () => {
        if (strokePaint.value) boxEdit(graphicChoice.value, 'stroke', strokePaint.value);
    });
    for (const part of strokeParts) {
        const control = strokeControl(part);
        if (part === 'width')
            control.addEventListener('keydown', (event) => {
                if ((event as KeyboardEvent).key !== 'Enter') return;
                event.preventDefault();
                control.dispatchEvent(new Event('change'));
            });
        control.addEventListener('change', () => {
            const live = ports.current,
                graphicId = graphicChoice.value;
            if (!live || !graph?.graphics.some((g) => objectKey(g) === graphicId)) return;
            text('publishing-action-error', '');
            void ports
                .changePublishing(
                    { kind: 'graphic-line', graphic: graphicId, part, value: control.value.trim() },
                    live.document,
                    live.revision,
                )
                .catch(() => text('publishing-action-error', say('publishing.stroke-refused')));
        });
    }
    // One option of a box (LANGUAGE §5): a frame by its id, a rectangle by its #N.
    function boxEdit(
        box: string,
        field: BoxField,
        value: string,
        edge?: BoxEdge,
        style = false,
        corner?: BoxCorner,
    ) {
        const live = ports.current;
        if (!live || !box || !value) return;
        text('publishing-action-error', '');
        void ports
            .changePublishing(
                {
                    kind: 'box-edit',
                    box,
                    field,
                    value,
                    ...(edge ? { edge } : {}),
                    ...(style ? { style: true as const } : {}),
                    ...(corner ? { corner } : {}),
                },
                live.document,
                live.revision,
            )
            .catch(() =>
                text(
                    'publishing-action-error',
                    say(
                        field === 'column-rule'
                            ? 'publishing.column-rule-refused'
                            : field === 'first-baseline'
                              ? 'publishing.first-baseline-refused'
                              : field === 'vertical-align'
                                ? 'publishing.vertical-align-refused'
                                : field === 'path-side' ||
                                    field === 'path-align' ||
                                    field === 'path-effect'
                                  ? 'publishing.path-option-refused'
                                  : field === 'shape'
                                    ? 'publishing.shape-refused'
                                    : field === 'inset' || field === 'box-width'
                                      ? 'publishing.box-refused'
                                      : field === 'fill' || field === 'stroke'
                                        ? 'publishing.paint-refused'
                                        : field === 'stroke-width'
                                          ? 'publishing.stroke-width-refused'
                                          : field === 'edge-paint' || field === 'edge-width'
                                            ? 'publishing.edge-refused'
                                            : 'publishing.corner-refused',
                    ),
                ),
            );
    }
    // The edge controls of both inspectors: the Edge choice shows that edge; its paint and width
    // are each one edit of the chosen frame or rectangle.
    for (const panel of ['frame', 'graphic'] as const) {
        const choice = $<HTMLSelectElement>(`publishing-${panel}-edge`);
        choice.addEventListener('change', () => {
            const edge = (['top', 'right', 'bottom', 'left'] as const).find(
                (e) => e === choice.value,
            );
            if (!edge) return;
            chosenEdge[panel] = edge;
            edgeValues(...shownBox[panel]);
        });
        const target = () => (panel === 'frame' ? frameChoice.value : graphicChoice.value);
        const paint = $<HTMLSelectElement>(`publishing-${panel}-edge-paint`);
        paint.addEventListener('change', () =>
            boxEdit(target(), 'edge-paint', paint.value, chosenEdge[panel]),
        );
        const width = input(`${panel}-edge-width`);
        width.addEventListener('keydown', (event) => {
            if ((event as KeyboardEvent).key !== 'Enter') return;
            event.preventDefault();
            width.dispatchEvent(new Event('change'));
        });
        width.addEventListener('change', () =>
            boxEdit(target(), 'edge-width', width.value.trim(), chosenEdge[panel]),
        );
    }
    const columnRule = $<HTMLSelectElement>('publishing-frame-column-rule');
    columnRule.addEventListener('change', () => {
        if (columnRule.value) boxEdit(frameChoice.value, 'column-rule', columnRule.value);
    });
    const boxControls = [
        ['fill', 'publishing-frame-fill'],
        ['stroke', 'publishing-frame-stroke'],
        ['stroke-width', 'publishing-frame-stroke-width'],
        ['corner', 'publishing-frame-corner'],
        ['corner', 'publishing-graphic-corner'],
    ] as const;
    for (const [field, id] of boxControls) {
        const control = $<HTMLInputElement | HTMLSelectElement>(id);
        // The lengths are typed: Enter applies them, as a change does.
        if (field === 'stroke-width' || field === 'corner')
            control.addEventListener('keydown', (event) => {
                if ((event as KeyboardEvent).key !== 'Enter') return;
                event.preventDefault();
                control.dispatchEvent(new Event('change'));
            });
        const panel = id === 'publishing-graphic-corner' ? 'graphic' : 'frame';
        control.addEventListener('change', () =>
            boxEdit(
                panel === 'graphic' ? graphicChoice.value : frameChoice.value,
                field,
                control.value.trim(),
                undefined,
                false,
                field === 'corner' ? cornerOf(panel) : undefined,
            ),
        );
    }
    for (const panel of ['frame', 'graphic'] as const) {
        const which = $<HTMLSelectElement>(`publishing-${panel}-corner-which`);
        which.addEventListener('change', () => {
            const chosen = which.value === 'all' ? 'all' : CORNERS.find((c) => c === which.value);
            if (!chosen) return;
            chosenCorner[panel] = chosen;
            cornerValues(panel, ...shownCorner[panel]);
        });
    }
    function graphicChoices() {
        const old = graphicChoice.value;
        graphicChoice.replaceChildren();
        keepChoice(graphicPage, () => {
            graphicPage.replaceChildren();
            if (graph?.outcome === 0) for (const p of graph.pages) addOption(graphicPage, p.id);
        });
        if (graph?.outcome === 0) {
            for (const g of graph.graphics) addOption(graphicChoice, objectKey(g), leafLabel(g));
            if (graph.graphics.some((g) => objectKey(g) === old)) graphicChoice.value = old;
        }
        graphicValues();
    }
    function graphicValues() {
        const g = graph?.graphics.find((g) => objectKey(g) === graphicChoice.value);
        const owner = g ? objectKey(g) : '';
        writeField(graphicShape, owner, g?.shape ?? 'rectangle');
        if (g && graph) writeField(graphicPage, owner, graph.pages[g.page].id);
        ['x', 'y', 'width', 'height', 'stroke'].forEach((field, i) => {
            const q = g?.lengths[i];
            writeField(
                input('graphic-' + field),
                owner,
                q ? exactText(q) : i === 4 ? '1/72' : i < 2 ? '1' : '2',
            );
        });
        // A chosen shape's colour: a new one is drawn as its defaults draw it.
        ['r', 'g', 'b'].forEach((field, i) => {
            writeField(input('graphic-' + field), owner, String(g?.rgb[i] ?? 0));
            input('graphic-' + field).disabled = !g;
        });
        swatches(g ? objectKey(g) : null);
        strokeValues(g ?? null);
        printValues(g ?? null);
        // A rectangle's corners (LANGUAGE §5): one radius for all four, or one corner's.
        const box = g ? graph?.nodes[g.node]?.box : undefined;
        const corner = input('graphic-corner');
        corner.disabled = !g || g.shape !== 'rectangle';
        $<HTMLSelectElement>('publishing-graphic-corner-which').disabled = corner.disabled;
        cornerValues('graphic', owner, box);
        // A rectangle's stroke by edge (LANGUAGE §12).
        const rectangle = !!g && g.shape === 'rectangle';
        edgeValues('graphic', rectangle, rectangle ? box : undefined, {
            painted: rectangle && !!g.stroke?.painted && g.stroke.form !== 'none',
            width: g?.stroke?.width ?? null,
            named: g?.stroke?.form === 'named',
        });
        sync();
    }
    // The document's colour values and the built-in ones (LANGUAGE §5): one press writes
    // `fill: name` on the chosen shape, or a line's `stroke`, one Undo step.
    function swatches(graphicId: string | null) {
        const named = (graph?.values ?? []).flatMap((v) => {
            const paint = paintOf(v.spelled);
            return paint ? [{ id: v.id, paint }] : [];
        });
        const all = [
            ...named,
            { id: 'black', paint: 'rgb(0 0 0)' },
            { id: 'white', paint: 'rgb(255 255 255)' },
            ...releaseColours(graph?.values ?? []),
        ];
        $('publishing-graphic-swatches').replaceChildren(
            ...all.map(({ id, paint }) => {
                const button = document.createElement('button');
                button.type = 'button';
                button.className = 'swatch';
                button.dataset.swatch = id;
                button.dataset.test = 'graphic.swatch';
                button.disabled = !graphicId;
                button.title = `Color ${id}`;
                button.setAttribute('aria-label', `Use the colour ${id}`);
                const chip = document.createElement('span');
                chip.className = 'swatch-chip';
                chip.setAttribute('aria-hidden', 'true');
                chip.style.background = paint;
                button.append(chip, document.createTextNode(id));
                button.addEventListener('click', () => {
                    const live = ports.current;
                    if (!live || !graphicId) return;
                    text('publishing-action-error', '');
                    void ports
                        .changePublishing(
                            { kind: 'graphic-paint', graphic: graphicId, color: id },
                            live.document,
                            live.revision,
                        )
                        .catch(() =>
                            text('publishing-action-error', say('publishing.colour-refused')),
                        );
                });
                return button;
            }),
        );
    }
    graphicChoice.addEventListener('change', graphicValues);
    $('publishing-graphic-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                if (key !== sourceKey() || graph?.outcome !== 0) throw changed();
                const button = (event as SubmitEvent).submitter?.id;
                const operation =
                    button === 'publishing-graphic-create'
                        ? 'create'
                        : button === 'publishing-graphic-apply'
                          ? 'update'
                          : button === 'publishing-graphic-delete'
                            ? 'delete'
                            : null;
                if (!operation) throw Error('Unknown graphic action');
                // A drawn shape has no id: a new one is created with none, an existing one is its
                // `#N`.
                const graphicId = operation === 'create' ? '' : graphicChoice.value;
                const existing = graph.graphics.find((g) => objectKey(g) === graphicId);
                if (operation !== 'create' && !existing) throw refusal('publishing.choose-graphic');
                let intention: PublishingChange;
                if (operation === 'delete')
                    intention = { kind: 'page-tree', action: 'delete', ids: [graphicId] };
                else {
                    const shape = graphicShape.value;
                    if (shape !== 'rectangle' && shape !== 'ellipse' && shape !== 'line')
                        throw refusal('publishing.choose-shape');
                    if (operation === 'update' && existing?.shape !== shape)
                        throw refusal('publishing.shape-kept');
                    if (!graph.pages.some((p) => p.id === graphicPage.value))
                        throw refusal('publishing.choose-page');
                    const lengths = ['x', 'y', 'width', 'height', 'stroke'].map((field, i) => {
                        if (i === 4 && shape !== 'line')
                            return { numerator: '0', denominator: '1', negative: false };
                        const spelling = input('graphic-' + field).value.trim(),
                            negative = spelling.startsWith('-');
                        if (negative && !(shape === 'line' && (i === 2 || i === 3)))
                            throw refusal('publishing.negative-line');
                        const value = inches(negative ? spelling.slice(1) : spelling);
                        return { ...value, negative: negative && value.numerator !== '0' };
                    });
                    const integer = (field: string, max: number) => {
                        const spelling = input('graphic-' + field).value.trim(),
                            value = Number(spelling);
                        if (
                            !/^\d+$/.test(spelling) ||
                            !Number.isSafeInteger(value) ||
                            value < 0 ||
                            value > max
                        )
                            throw refusal('publishing.rgb-value', {
                                channel: field.toUpperCase(),
                                max,
                            });
                        return value;
                    };
                    intention = {
                        kind: 'graphic-edit',
                        operation,
                        graphicId,
                        pageId: graphicPage.value,
                        shape,
                        lengths,
                        rgb: ['r', 'g', 'b'].map((f) =>
                            operation === 'create' ? 0 : integer(f, 255),
                        ),
                    };
                }
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    // A crop or fit that wraps an image with no id puts its new group just before it in the tree,
    // so its `#N` becomes `#N+1`: that one image stays chosen, checked against the new graph.
    function followWrap(change: PublishingChange) {
        follow = null;
        if (change.kind !== 'image-edit' || !change.imageId.startsWith('#') || !graph) return;
        const image = graph.images.find((row) => objectKey(row) === change.imageId);
        if (!image || image.group !== null) return;
        const boxed = image.parent !== null && !!graph.nodes[image.parent]?.values?.box;
        if (
            change.operation === 'crop' ||
            (change.operation === 'fit' && change.fit !== 'none' && !boxed)
        )
            follow = { from: change.imageId, to: `#${image.node + 1}`, digest: image.digest };
    }
    function followed(next: PublishingState | null) {
        const held = follow;
        follow = null;
        const image = held && next?.images.find((row) => objectKey(row) === held.to);
        return image && image.digest === held!.digest && image.parent === image.node - 1
            ? held
            : null;
    }
    function imageChoices() {
        const old = imageFollow || imageChoice.value;
        imageFollow = '';
        imageChoice.replaceChildren();
        keepChoice(imagePage, () => {
            imagePage.replaceChildren();
            if (graph?.outcome === 0) for (const page of graph.pages) addOption(imagePage, page.id);
        });
        if (graph?.outcome === 0) {
            for (const image of graph.images)
                addOption(imageChoice, objectKey(image), leafLabel(image));
            if (graph.images.some((image) => objectKey(image) === old)) imageChoice.value = old;
        }
        imageValues();
    }
    function imageValues() {
        const image = graph?.images.find((image) => objectKey(image) === imageChoice.value);
        const owner = image ? objectKey(image) : '';
        if (image && graph) writeField(imagePage, owner, graph.pages[image.page].id);
        writeField(input('image-digest'), owner, image?.digest ?? '');
        ['x', 'y', 'width', 'height'].forEach((field, i) => {
            const q = image?.lengths[i];
            writeField(
                input('image-' + field),
                owner,
                q ? exactText(q) : image || i === 3 ? '' : i < 2 ? '1' : '2',
            );
        });
        // Fitting, aligning and clipping are the group's that holds the image alone.
        const group = image?.parent == null ? null : graph?.nodes[image.parent]?.values;
        writeField(imageFit, owner, group?.fit ?? 'none');
        writeField(imageAlign, owner, group?.fit ? group.contentAlign : 'center');
        text(
            'publishing-image-group-state',
            !image
                ? ''
                : image.group !== null
                  ? `Fit and Crop edit the group holding this image${group?.box ? ', and its box' : ''}. Its clip is in Layers.`
                  : image.parent !== null && group?.box
                    ? 'Fit edits the group holding this image. That group turns, scales, masks or clips by a shape, so Crop wraps the image in a new group inside it.'
                    : image.parent !== null
                      ? 'Its group turns, scales, masks or clips by a shape, so Fit and Crop wrap the image in a new group inside it.'
                      : 'Fit and Crop wrap this image in a new group, so nothing moves.',
        );
        $<HTMLButtonElement>('publishing-image-fit-once').disabled =
            !image || (group?.fit !== 'contain' && group?.fit !== 'cover');
        $<HTMLButtonElement>('publishing-image-fit-apply').disabled = !image;
        sync();
    }
    imageChoice.addEventListener('change', imageValues);
    $('publishing-image-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                if (key !== sourceKey() || graph?.outcome !== 0) throw changed();
                const button = (event as SubmitEvent).submitter?.id;
                const operation =
                    button === 'publishing-image-create'
                        ? 'create'
                        : button === 'publishing-image-apply'
                          ? 'update'
                          : button === 'publishing-image-delete'
                            ? 'delete'
                            : null;
                if (!operation) throw Error('Unknown image action');
                // An image has no id: a new one is asked for with none, an existing one by `#N`.
                const imageId = operation === 'create' ? '' : imageChoice.value;
                const existing = graph.images.find((image) => objectKey(image) === imageId);
                if (operation !== 'create' && !existing) throw refusal('publishing.choose-image');
                let intention: PublishingChange;
                const file = input('image-file').files?.[0];
                if (operation === 'delete')
                    intention = { kind: 'page-tree', action: 'delete', ids: [imageId] };
                else {
                    const pageId = imagePage.value;
                    if (!graph.pages.some((page) => page.id === pageId))
                        throw refusal('publishing.choose-page');
                    const lengths = ['x', 'y', 'width', 'height'].map((field, i) => {
                        const spelling = input('image-' + field).value.trim();
                        if (i >= 2 && spelling === '') return null;
                        const negative = spelling.startsWith('-');
                        if (negative && i >= 2) throw refusal('publishing.size-positive');
                        const exact = inches(negative ? spelling.slice(1) : spelling);
                        if (i >= 2 && exact.numerator === '0')
                            throw refusal('publishing.size-positive');
                        return { ...exact, negative: negative && exact.numerator !== '0' };
                    });
                    if (lengths[2] && lengths[3]) throw refusal('publishing.image-one-size');
                    let digest = input('image-digest').value,
                        png: string | undefined;
                    // Capture all controls and this immutable File before either await.
                    // Native admission still verifies exact bytes, profile, dimensions and geometry.
                    if (file) {
                        if (!file.size) throw refusal('publishing.choose-image-file');
                        let bytes = new Uint8Array(await file.arrayBuffer());
                        if (bytes.length !== file.size) throw refusal('publishing.file-changed');
                        // A WebP, GIF, BMP or AVIF becomes a PNG copy as Place makes one
                        // (convertOnPlace); cancelling its dialog changes nothing.
                        if (convertibleType(bytes)) {
                            const made = await convertOnPlace(file);
                            if (!made) return;
                            bytes = new Uint8Array(await made.arrayBuffer());
                        }
                        digest = [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
                            .map((n) => n.toString(16).padStart(2, '0'))
                            .join('');
                        png = base64Encode(bytes);
                    } else if (!/^[0-9a-f]{64}$/.test(digest))
                        throw refusal('publishing.choose-image-file-or-copy');
                    intention = {
                        kind: 'image-edit',
                        operation,
                        imageId,
                        pageId,
                        digest,
                        lengths,
                        ...(png === undefined ? {} : { png }),
                    };
                }
                sync();
                if (captured.document !== documentId || action !== attempt) throw changed();
                await ports.changePublishing(intention, captured.document, captured.revision);
                if (
                    captured.document === documentId &&
                    action === attempt &&
                    input('image-file').files?.[0] === file
                )
                    input('image-file').value = '';
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                sync();
                void read();
            }
        })();
    });

    function decorationChoices() {
        const owner = decorationOwner.value;
        decorationOwner.replaceChildren();
        if (graph?.outcome === 0) {
            for (const [index, item] of graph.pages.entries())
                if (item.flow === null)
                    addOption(decorationOwner, item.id, pageLabel(graph, index));
            for (const flow of graph.flows)
                addOption(
                    decorationOwner,
                    flow.id,
                    /^@/.test(flow.id) ? producerName(graph, flow.id) : `Flow ${flow.id}`,
                );
        }
        if (
            [...decorationOwner.children].some(
                (option) => (option as HTMLOptionElement).value === owner,
            )
        )
            decorationOwner.value = owner;
        decorationValues();
    }
    function decorationValues() {
        const artwork = decorationArtwork.value;
        decorationArtwork.replaceChildren();
        if (graph?.outcome === 0)
            for (const owner of graph.owners)
                if (owner.kind === 'artwork' && declaredArtwork(owner.id))
                    addOption(decorationArtwork, owner.id);
        if (
            [...decorationArtwork.children].some(
                (option) => (option as HTMLOptionElement).value === artwork,
            )
        )
            decorationArtwork.value = artwork;
        decorationFrames();
        const current = decorationsOf(graph, decorationOwner.value);
        // A page written in a paginate's text with no list of its own paints the paginate's.
        const page = graph?.pages.find((row) => row.id === decorationOwner.value);
        const from = page?.inherits && page.written !== null ? graph!.flows[page.written].id : '';
        text(
            'publishing-decorations-current',
            !decorationOwner.value
                ? say('publishing.decorations-no-owner')
                : from
                  ? say('publishing.decorations-inherited', { paginate: from })
                  : !current
                    ? say('publishing.decorations-by-page')
                    : current.length
                      ? say('publishing.decorations-list', { artworks: current.join(', ') })
                      : say('publishing.decorations-none'),
        );
    }
    decorationOwner.addEventListener('change', () => {
        decorationValues();
        sync();
    });
    /** The chosen artwork's text frames, by id, where a running head or the page count goes. */
    function decorationFrames() {
        const frame = decorationFrame.value;
        decorationFrame.replaceChildren();
        const owner = graph?.owners.findIndex(
            (row) => row.kind === 'artwork' && row.id === decorationArtwork.value,
        );
        if (graph?.outcome === 0 && owner !== undefined && owner >= 0) {
            const frames = graph.nodes.filter((n) => n.owner === owner && n.kind === 'frame');
            for (const node of frames) if (node.id) addOption(decorationFrame, node.id);
            // A frame written without an id is reached as the artwork's first text frame.
            if (frames.length && !frames[0].id) addOption(decorationFrame, '*', 'First text frame');
        }
        if (
            [...decorationFrame.children].some(
                (option) => (option as HTMLOptionElement).value === frame,
            )
        )
            decorationFrame.value = frame;
    }
    decorationArtwork.addEventListener('change', () => {
        decorationFrames();
        sync();
    });
    $('publishing-decorations-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                const operation = (event as SubmitEvent).submitter?.id;
                if (
                    operation === 'publishing-decorations-head' ||
                    operation === 'publishing-decorations-count'
                ) {
                    // A field at the end of the artwork frame's text (LANGUAGE §8).
                    if (key !== sourceKey() || graph?.outcome !== 0 || !decorationFrame.value)
                        throw changed();
                    const head = operation === 'publishing-decorations-head';
                    const which = $<HTMLSelectElement>('publishing-decorations-which').value as
                        | ''
                        | 'first'
                        | 'last';
                    const show = $<HTMLSelectElement>('publishing-decorations-show')
                        .value as HeadShow;
                    await ports.changePublishing(
                        head
                            ? {
                                  kind: 'decoration-field',
                                  artwork: decorationArtwork.value,
                                  frame: decorationFrame.value === '*' ? '' : decorationFrame.value,
                                  field: 'running-head',
                                  level: Number(
                                      $<HTMLSelectElement>('publishing-decorations-level').value,
                                  ),
                                  which,
                                  show,
                              }
                            : {
                                  kind: 'decoration-field',
                                  artwork: decorationArtwork.value,
                                  frame: decorationFrame.value === '*' ? '' : decorationFrame.value,
                                  field: 'page-count',
                              },
                        captured.document,
                        captured.revision,
                    );
                    return;
                }
                const owner = decorationOwner.value;
                if (key !== sourceKey() || graph?.outcome !== 0 || !owner) throw changed();
                if (operation === 'publishing-decorations-detach') {
                    // A copy of the artwork on this page, where it painted (LANGUAGE §7).
                    if (!graph.pages.some((page) => page.id === owner && page.flow === null))
                        throw refusal('publishing.detach-designed');
                    await ports.changePublishing(
                        {
                            kind: 'page-tree',
                            action: 'detach',
                            ids: [],
                            target: owner,
                            name: decorationArtwork.value,
                        },
                        captured.document,
                        captured.revision,
                    );
                    return;
                }
                const current = decorationsOf(graph, owner);
                if (!current) throw refusal('publishing.decorations-by-page');
                let decorations: string[];
                if (operation === 'publishing-decorations-add') {
                    if (
                        !graph.owners.some(
                            (o) => o.kind === 'artwork' && o.id === decorationArtwork.value,
                        )
                    )
                        throw refusal('publishing.choose-artwork');
                    decorations = [...current, decorationArtwork.value];
                } else if (operation === 'publishing-decorations-remove') {
                    if (!current.length) throw refusal('publishing.decorations-none');
                    decorations = current.slice(0, -1);
                } else throw Error('Unknown decorations action');
                await ports.changePublishing(
                    { kind: 'owner-decorations', owner, decorations },
                    captured.document,
                    captured.revision,
                );
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    pageOrder.addEventListener('change', () => {
        movedUnit = null;
        sync();
    });
    /** Moves a page or a paginate's pages one place, as one checked edit; '' or why not. */
    async function movePage(unit: string, direction: string) {
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        try {
            if (!captured || pendingInput()) throw busy();
            if (key !== sourceKey() || graph?.outcome !== 0) throw changed();
            if (direction !== 'earlier' && direction !== 'later') throw Error('Unknown page move');
            if (graph.flows.some((flow) => !flow.occurrences))
                throw refusal('publishing.page-move-empty-paginate');
            const order = pageUnits(graph).map((unit) => unit.id);
            const at = order.indexOf(unit),
                next = at + (direction === 'earlier' ? -1 : 1);
            if (at < 0 || next < 0 || next >= order.length)
                throw refusal('publishing.page-no-neighbour');
            [order[at], order[next]] = [order[next], order[at]];
            const from = sourceKey();
            await ports.changePublishing(
                { kind: 'page-order', order },
                captured.document,
                captured.revision,
            );
            movedUnit = { index: next, from };
            return '';
        } catch (error) {
            sync();
            const said = shown(error);
            if (captured?.document === documentId && action === attempt)
                text('publishing-action-error', said);
            return said;
        } finally {
            sync();
            void read();
        }
    }
    $('publishing-page-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const direction = (event as SubmitEvent).submitter?.getAttribute('value') ?? '';
        void movePage(pageOrder.value, direction);
    });
    frameChoice.addEventListener('change', frameValues);
    // Snapshot actions: one explicit measurement and plain source. Nothing reruns them.
    for (const [id, action] of [
        ['publishing-fit', 'fit'],
        ['publishing-extend', 'extend'],
    ] as const)
        $(id).addEventListener('click', () => {
            const frame = frameChoice.value;
            text('publishing-fit-status', '');
            void (async () => {
                if (await workspaceChange({ kind: 'frame-fit', frame, action })) {
                    const fit = ports.current?.fit;
                    text(
                        'publishing-fit-status',
                        fit?.outcome === 'unchanged'
                            ? say(
                                  action === 'fit'
                                      ? 'publishing.fit-unchanged'
                                      : 'publishing.extend-unchanged',
                              )
                            : action === 'fit'
                              ? say('publishing.fit-done')
                              : fit?.added === 1
                                ? say('publishing.extend-done-one')
                                : say('publishing.extend-done', { count: fit?.added ?? 0 }),
                    );
                }
            })();
        });
    $('publishing-frame-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                if (key !== sourceKey() || graph?.outcome !== 0) throw changed();
                const operation =
                    (event as SubmitEvent).submitter?.getAttribute('value') ?? 'geometry';
                const frame = frameChoice.value,
                    story = choice.value;
                const validId = (id: string) =>
                    /^(?=.{1,63}$)[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/.test(id);
                if (!validId(story)) throw refusal('publishing.choose-story');
                if (operation !== 'thread' && operation !== 'create' && !validId(frame))
                    throw refusal('publishing.choose-frame');
                let intention: PublishingChange;
                if (operation === 'thread') {
                    const spelling = input('order').value.trim();
                    const order = spelling ? spelling.split(',').map((id) => id.trim()) : [];
                    if (order.some((id) => !validId(id))) throw refusal('publishing.thread-order');
                    intention = { kind: 'frame-thread', story, order };
                } else if (operation === 'delete') {
                    intention = { kind: 'page-tree', action: 'delete', ids: [frame] };
                } else {
                    const growing = graph?.frames.find((f) => f.id === frame)?.grow;
                    const values = Object.fromEntries(
                        frameFields
                            // An auto-size frame's derived height is never written.
                            .filter(
                                (key) => !(growing && operation === 'geometry' && key === 'height'),
                            )
                            .map((key) => [key, inches(input(key).value)]),
                    ) as Record<FrameField, ExactInches>;
                    if (operation === 'create') {
                        const columns = Number(input('columns').value);
                        if (
                            !validId(input('new-id').value) ||
                            !validId(pageChoice.value) ||
                            (afterChoice.value !== '' && !validId(afterChoice.value)) ||
                            input('columns').value.trim() === '' ||
                            !Number.isInteger(columns) ||
                            columns < 1 ||
                            columns > MOST_COLUMNS
                        )
                            throw refusal('publishing.new-frame');
                        intention = {
                            kind: 'frame-create',
                            frame: input('new-id').value,
                            pageId: pageChoice.value,
                            story,
                            after: afterChoice.value,
                            values,
                            columns: Number(input('columns').value),
                            unit: 'in',
                        };
                    } else if (operation === 'geometry')
                        intention = { kind: 'frame-geometry', frame, values, unit: 'in' };
                    else throw Error('Unknown frame operation');
                }
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    let objectStyleOf = '';
    function selected() {
        return graph && selectedObject ? objectByKey(graph, selectedObject) : undefined;
    }
    const decimal = (q: ExactInches) => Number(q.numerator) / Number(q.denominator);
    // Exact display: integral inches need no "/1"; nothing is rounded.
    function exactText(q: { numerator: string; denominator: string; negative?: boolean }) {
        return `${q.negative ? '-' : ''}${q.numerator}${q.denominator === '1' ? '' : '/' + q.denominator}`;
    }
    // Shared values and the fields reading them: the graph's explanation, and the two separate
    // decisions it offers. Only checked native commands change anything.
    let pendingRelationship: {
        bound: PublishingState['bindings'];
        intention: PublishingChange;
        document: string;
    } | null = null;
    // A field computed by a value function's call reads no shared value by name.
    const nameOf = (value: number) => graph?.values[value]?.id ?? 'a value function';
    async function relationshipChange(change: PublishingChange) {
        const state = ports.current;
        if (!state) return;
        text('relationship-error', '');
        try {
            await ports.changePublishing(change, state.document, state.revision);
        } catch (error) {
            if (ports.current?.document === state.document)
                text('relationship-error', shown(error));
            throw error;
        }
    }
    async function relationshipResolve(apply: boolean) {
        const pending = pendingRelationship;
        pendingRelationship = null;
        relationshipsRender();
        if (!pending || !apply || ports.current?.document !== pending.document) return;
        try {
            await relationshipChange({
                kind: 'value-fix',
                starts: pending.bound.map((b) => b.start),
            });
            await relationshipChange(pending.intention);
        } catch {
            // Reported at the control; the relationship stays or the fixed value stands, each
            // an exact, undoable source state.
        } finally {
            sync();
            void read();
        }
    }
    function relationshipsRender() {
        const section = $('relationships');
        const fields = $('relationship-fields');
        const values = $('shared-values');
        const object = selected();
        const reads =
            object && graph ? graph.bindings.filter((b) => b.owner === objectKey(object)) : [];
        section.hidden =
            !graph || (!graph.values.length && !graph.bindings.length && !pendingRelationship);
        fields.replaceChildren(
            ...reads.map((b) => {
                const row = document.createElement('li');
                row.dataset.relationshipField = b.field;
                const label = document.createElement('span');
                label.textContent = `${b.field} reads ${nameOf(b.value)} = ${b.spelled}`;
                const fix = document.createElement('button');
                fix.type = 'button';
                fix.textContent = 'Use fixed value';
                fix.title = `Replace this field's expression with ${b.spelled}. Other readers keep the shared value.`;
                fix.addEventListener('click', () => {
                    void relationshipChange({ kind: 'value-fix', starts: [b.start] })
                        .catch(() => undefined)
                        .finally(() => void read());
                });
                row.append(label, fix);
                return row;
            }),
        );
        $('relationship-object-heading').hidden = !reads.length;
        /* A definition being written survives a new graph: rows are rebuilt on every render, and
         * a background publication would otherwise wipe it. It is kept while the value's
         * definition under it is unchanged, with its focus and selection. */
        /* A definition being written survives a new graph (rows are rebuilt on every render):
         * kept, with its focus and selection, while the value's definition under it is unchanged. */
        const drafts = carryDrafts(
            [...values.querySelectorAll<HTMLElement>('li[data-shared-value]')].flatMap((row) => {
                const input = row.querySelector('input');
                return input
                    ? [[row.dataset.sharedValue!, input] as [string, HTMLInputElement]]
                    : [];
            }),
        );
        const refocus: (() => void)[] = [];
        values.replaceChildren(
            ...(graph?.values ?? []).map((v) => {
                const row = document.createElement('li');
                row.dataset.sharedValue = v.id;
                row.dataset.test = 'shared-value.row';
                const label = document.createElement('label');
                label.textContent = `${v.id} = ${v.spelled} · ${v.readers} ${v.readers === 1 ? 'reader' : 'readers'}`;
                // A colour value shows its colour (LANGUAGE §5).
                const paint = paintOf(v.spelled);
                if (paint) {
                    const chip = document.createElement('span');
                    chip.className = 'swatch-chip';
                    chip.dataset.test = 'shared-value.swatch';
                    chip.setAttribute('aria-hidden', 'true');
                    chip.style.background = paint;
                    label.prepend(chip);
                }
                row.append(label);
                if (!v.expression) {
                    // A library's, or too long to edit in a line.
                    const owner = document.createElement('span');
                    owner.textContent = say(
                        v.length ? 'publishing.edit-in-source' : 'publishing.edit-in-library',
                    );
                    row.append(owner);
                    return row;
                }
                const input = document.createElement('input');
                const restore = writeRebuilt(input, v.id, v.id, v.expression, drafts);
                if (restore) refocus.push(restore);
                input.maxLength = 512;
                input.setAttribute('aria-label', `Definition of ${v.id}`);
                const apply = document.createElement('button');
                apply.type = 'button';
                apply.textContent = 'Change for all readers';
                apply.addEventListener('click', () => {
                    if (input.value === v.expression) return;
                    void relationshipChange({
                        kind: 'value-set',
                        value: v.id,
                        expression: input.value,
                    })
                        .catch(() => undefined)
                        .finally(() => void read());
                });
                row.append(input, apply);
                return row;
            }),
        );
        for (const restore of refocus) restore();
        const pending = pendingRelationship;
        $('relationship-prompt').hidden = !pending;
        if (pending)
            text(
                'relationship-prompt-text',
                say('publishing.shared-prompt', {
                    fields: pending.bound
                        .map((b) =>
                            say('publishing.shared-field', {
                                field: b.field,
                                value: nameOf(b.value),
                                spelled: b.spelled,
                            }),
                        )
                        .join(' and '),
                }),
            );
    }
    $('relationship-fix').addEventListener('click', () => void relationshipResolve(true));
    $('relationship-keep').addEventListener('click', () => void relationshipResolve(false));
    function workspace() {
        relationshipsRender();
        outlinePanel.sync();
        layers?.render();
        const root = ports.frame.contentDocument ?? null;
        if (root !== focusRoot) {
            focusLifetime?.abort();
            focusRoot = root;
            focusLifetime = root ? new AbortController() : null;
            if (root)
                for (const name of ['pointerdown', 'keydown', 'pointerup', 'keyup'])
                    root.addEventListener(
                        name,
                        () => {
                            userInteraction();
                            if (name.endsWith('up')) queueMicrotask(() => sync());
                        },
                        {
                            capture: true,
                            signal: focusLifetime!.signal,
                        },
                    );
        }
        if (
            focusRequest &&
            ports.current &&
            ports.upToDate() &&
            key === sourceKey() &&
            graph?.outcome === 0
        ) {
            const request = focusRequest;
            focusRequest = null;
            const added = graph.stories.filter((s) => !request.prior.has(s.id));
            if (
                request.document === ports.current.document &&
                request.revision === ports.current.revision &&
                request.interaction === interaction &&
                added.length === 1 &&
                !pendingInput()
            ) {
                const preview = ports.frame.contentWindow?.litrynPreview;
                if (preview?.focusStory(preview.publication, added[0].id)) {
                    choice.value = added[0].id;
                    frameChoices();
                }
            }
        }
        const available = graph?.outcome === 0 && key === sourceKey();
        // Retained context is presentation only. All actions still require current
        // source/graph/publication authority through their existing admission checks.
        const object = selected();
        if (ports.upToDate())
            displayedSelection = ports.frame.contentWindow?.litrynPreview?.selectionState() ?? null;
        const nativeSelection = frameMode ? null : displayedSelection;
        // The story list follows the caret into another story, and back into its own from an object
        // selected; a story chosen from the list stays chosen while the caret stays where it is.
        const caret = nativeSelection?.story ?? '';
        const caretStory =
            caret && graph?.stories.some((s) => s.id === caret)
                ? `${ports.current?.document ?? ''}:${caret}`
                : '';
        if (caretStory ? caretStory !== followedStory : frameMode) {
            followedStory = caretStory;
            if (caret && choice.value !== caret) {
                choice.value = caret;
                frameChoices();
            }
        }
        void storyComposer();
        const scope =
            object && frameMode
                ? 'story' in object
                    ? 'frame'
                    : 'digest' in object
                      ? 'image'
                      : 'graphic'
                : nativeSelection?.nativeSelection
                  ? 'text'
                  : 'page';
        ports.showCaret(!!nativeSelection?.nativeSelection);
        // Advanced publication is an explicit inventory. Selecting a canvas object
        // leaves that inventory and restores its contextual properties.
        const advanced = $<HTMLDetailsElement>('publication-advanced').open;
        panel.dataset.advanced = String(advanced);
        for (const section of panel.querySelectorAll<HTMLElement>('[data-context]'))
            section.hidden = !advanced && !section.dataset.context!.split(' ').includes(scope);
        // A refused story has no laid-out frame to select; its composer stays
        // reachable from page scope and names the story it changes.
        text(
            'publishing-composer-label',
            choice.value ? `Story composer — ${choice.value}` : 'Story composer',
        );
        $('object-actions').hidden = !object || !frameMode;
        if (graph && object && object.node !== null && objectStyleOf !== selectedObject) {
            // A newly selected object's own `style:`, as its call writes it.
            objectStyleOf = selectedObject;
            const reveal = graph.nodes[object.node].reveal;
            const header = ports.view.state.doc
                .sliceString(reveal.start, reveal.start + reveal.length)
                .split('{')[0];
            const own =
                /[(,]\s*style\s*:\s*([A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)?)/.exec(
                    header,
                )?.[1] ?? '';
            const choice = $<HTMLSelectElement>('object-style');
            choice.value = own;
            if (choice.selectedIndex < 0) choice.value = '';
        }
        $('relationships').hidden = !graph || (!graph.values.length && !pendingRelationship);
        if (graph && object && 'digest' in object) {
            // Stating the placement never converts it: moving between an image placed on a page
            // and a figure that follows text stays an explicit source edit.
            text(
                'image-placement',
                `Placed on page ${object.page + 1}; it moves only with its page.`,
            );
        }
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            $('tool-' + name).setAttribute('aria-pressed', String(frameMode && tool === name));
        if (!available || !graph) return;
        if (!graph.pages.some((p) => p.id === selectedPage))
            selectedPage = graph.pages[0]?.id ?? '';
        ports.showPage(selectedPage);
        const signature = `${key}:${readPublication}:${selectedPage}:${selectedObject}:${frameMode}`;
        if (workspaceKey === signature) return;
        workspaceKey = signature;
        const captured = sourceKey();
        const list = $('page-list');
        list.replaceChildren();
        masterValues();
        for (const [index, page] of graph.pages.entries()) {
            const { li, button } = pageRow(graph, index, decorationsOf);
            if (page.id === selectedPage) button.setAttribute('aria-current', 'page');
            button.addEventListener('click', () => {
                if (captured !== sourceKey() || pendingInput()) {
                    text('publishing-canvas-error', busy().message);
                    return;
                }
                selectedPage = page.id;
                movedUnit = null;
                selectedObject = '';
                // The page is the subject: no object, no text selection.
                ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
                displayedSelection = null;
                ports.showPage(page.id, true);
                pageOrder.value = pageUnit(graph!, page.id);
                decorationOwner.value = decorationOwnerOf(graph!, page.id);
                decorationValues();
                ports.frame.contentDocument
                    ?.querySelectorAll('svg.page')
                    [index]?.scrollIntoView({ block: 'start' });
                // Properties shows the chosen page; page actions (order, parent) act on it.
                panel.hidden = false;
                panel.dataset.open = 'true';
                sync();
            });
            // Its menu acts on it as the Page menu does on the page chosen: choosing it first.
            pageRowMenu(button, index, page, (action) => {
                button.click();
                if (selectedPage === page.id)
                    void pageAction(action).then(
                        (said) => said && text('publishing-canvas-error', said),
                    );
            });
            li.append(button);
            list.append(li);
        }
        const threads = $('thread-list');
        threads.replaceChildren();
        if (object && 'story' in object) {
            const ordered: PublishingState['frames'] = [];
            let at = graph.stories[object.story].firstFrame;
            while (at !== null && ordered.length < graph.frames.length) {
                const f = graph.frames[at];
                if (f.generated) break;
                ordered.push(f);
                at = f.next;
            }
            for (const [index, frame] of ordered.entries()) {
                const li = document.createElement('li');
                li.textContent = `Page ${frame.page + 1}${frame.id === object.id ? ' · selected' : ''} `;
                for (const [label, delta] of [
                    ['↑', -1],
                    ['↓', 1],
                ] as const) {
                    const button = document.createElement('button');
                    button.textContent = label;
                    button.setAttribute(
                        'aria-label',
                        `Move thread frame ${index + 1} ${delta < 0 ? 'earlier' : 'later'}`,
                    );
                    button.disabled = index + delta < 0 || index + delta >= ordered.length;
                    button.addEventListener('click', () => {
                        if (captured !== sourceKey()) return;
                        const order = ordered.map((f) => f.id);
                        [order[index], order[index + delta]] = [order[index + delta], order[index]];
                        void workspaceChange({
                            kind: 'frame-thread',
                            story: graph!.stories[object.story].id,
                            order,
                        });
                    });
                    li.append(button);
                }
                threads.append(li);
            }
        }
    }
    /** Enters a frame's text from its handle (Enter, a double click) on the source `captured`. A
     * read or a publication on its way to the page is waited for, not lost to; a source changed
     * since the handle stood is said. */
    async function editFrame(frame: CanvasObject, captured: string) {
        if (!('story' in frame)) return;
        try {
            for (let turns = 0; !idle() || !ports.upToDate() || pendingInput(); ) {
                if (++turns > 64 || pendingInput()) throw busy();
                await ports.settled();
            }
            if (sourceKey() !== captured) throw changed();
            await graphOf(captured);
        } catch (error) {
            text('publishing-canvas-error', shown(error));
            return;
        }
        const story = graph?.stories[frame.story]?.id;
        if (story === undefined) return;
        const preview = ports.frame.contentWindow?.litrynPreview;
        if (!preview) return;
        frameMode = false;
        tool = 'select';
        canvas.sync(null);
        const refused = textStates().find((s) => s.id === frame.id)?.state === 'refused';
        if (refused || !preview.focusStory(preview.publication, story, frame.id)) {
            if (refused) textRefused(frame);
            else text('publishing-canvas-error', say('publishing.frame-no-text-place'));
        }
        sync();
    }
    /** Waits, on the session's own transitions, until the graph is this source's: a change asked
     * while that read is on its way is not refused for it. A source change meanwhile refuses. */
    async function graphOf(captured: string) {
        for (let turns = 0; key !== captured || readingGraph; ) {
            if (++turns > 64) throw busy();
            if (readingGraph) await readingGraph;
            else if (!idle()) await ports.settled();
            else await read();
            if (sourceKey() !== captured) throw changed();
        }
    }
    async function workspaceChange(change: PublishingChange, context?: CanvasContext) {
        const current = ports.current,
            captured = sourceKey();
        try {
            // changePublishing waits out a background query behind its source barrier; a
            // control's change waits for the graph of the source it was asked on.
            if (
                !current ||
                ports.disconnected ||
                ports.sourceComposition ||
                ports.pending.length ||
                pendingInput() ||
                (context && canvasKey() !== context.key)
            )
                throw busy();
            if (!context) await graphOf(captured);
            if (key !== captured || graph?.outcome !== 0 || ports.pending.length || pendingInput())
                throw busy();
            text('publishing-action-error', '');
            text('publishing-canvas-error', '');
            await ports.changePublishing(change, current.document, current.revision);
            return true;
        } catch (error) {
            if (current?.document === ports.current?.document)
                text('publishing-canvas-error', shown(error));
            return false;
        } finally {
            sync();
            void read();
        }
    }
    function setTool(next: CanvasTool) {
        if (pendingInput()) {
            text('publishing-canvas-error', busy().message);
            return;
        }
        tool = next;
        frameMode = true;
        refreshPublishing();
    }
    function beginThread(object: CanvasObject) {
        if (!('story' in object)) return;
        threadAfter = object.id;
        setTool('frame');
    }
    async function createObject(page: number, bounds: number[], context: CanvasContext) {
        const creationInteraction = interaction;
        const activeTool = context.tool,
            original = context.graph;
        const file = placing,
            after = threadAfter;
        const q = bounds.map((n) => inches(`${n}/64`));
        const pageId = original.pages[page]?.id;
        if (!pageId) return;
        try {
            let change: PublishingChange;
            if (activeTool === 'frame') {
                const previous = original.frames.find((f) => f.id === after);
                change = {
                    kind: 'frame-auto',
                    pageId,
                    story: previous ? original.stories[previous.story].id : '',
                    after: previous?.id ?? '',
                    values: {
                        x: q[0],
                        y: q[1],
                        width: q[2],
                        height: q[3],
                        inset: inches('0'),
                        gutter: inches('0'),
                    },
                    columns: 1,
                };
            } else if (activeTool === 'image') {
                if (!file || !file.size) throw refusal('publishing.choose-image-file');
                const bytes = new Uint8Array(await file.arrayBuffer());
                const digest = [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
                    .map((n) => n.toString(16).padStart(2, '0'))
                    .join('');
                // A background read in flight is no change: workspaceChange waits it out.
                if (canvasKey() !== context.key || tool !== activeTool || placing !== file)
                    throw refusal('publishing.place-cancelled');
                change = {
                    kind: 'image-edit',
                    operation: 'create',
                    imageId: '',
                    pageId,
                    digest,
                    png: base64Encode(bytes),
                    // A drag gives the width and the height follows; a click, its natural size.
                    lengths: [
                        { ...q[0], negative: false },
                        { ...q[1], negative: false },
                        bounds[2] ? { ...q[2], negative: false } : null,
                        null,
                    ],
                };
            } else if (
                activeTool === 'rectangle' ||
                activeTool === 'ellipse' ||
                activeTool === 'line'
            ) {
                // Unpainted, so each draws its default 1pt black line (LANGUAGE §5).
                change = {
                    kind: 'graphic-edit',
                    operation: 'create',
                    graphicId: '',
                    pageId,
                    shape: activeTool,
                    lengths: [
                        ...q.map((v) => ({ ...v, negative: false })),
                        { ...inches(activeTool === 'line' ? '1/72' : '0'), negative: false },
                    ],
                    rgb: [0, 0, 0],
                };
            } else return;
            if (await workspaceChange(change, context)) {
                threadAfter = '';
                placing = null;
                if (
                    activeTool === 'frame' &&
                    !after &&
                    creationInteraction === interaction &&
                    ports.current?.document === context.document
                )
                    focusRequest = {
                        document: context.document,
                        revision: ports.current.revision,
                        interaction: creationInteraction,
                        prior: new Set(original.stories.map((s) => s.id)),
                    };
                // Fresh publication still owns the subsequent native hit/caret. A draw
                // never manufactures a text target from its rectangle or source name.
                frameMode = activeTool !== 'frame';
                tool = 'select';
                refreshPublishing();
            }
        } catch (error) {
            if (context.document === ports.current?.document)
                text('publishing-canvas-error', shown(error));
        }
    }
    async function objectAction(action: 'duplicate' | 'delete' | 'front' | 'back') {
        const object = selected();
        if (!object || !graph) return;
        let change: PublishingChange;
        if (action === 'delete')
            change = { kind: 'page-tree', action: 'delete', ids: [objectKey(object)] };
        else if (action === 'duplicate') {
            if ('story' in object) {
                const displaced = objectChange(object, graph, 16, 16, false);
                if (displaced.kind !== 'frame-geometry') return;
                const values = Object.fromEntries(
                    frameFields.map((f, i) => [f, displaced.values[f] ?? object.lengths[i]]),
                ) as Record<FrameField, ExactInches>;
                change = {
                    kind: 'frame-auto',
                    pageId: graph.pages[object.page].id,
                    story: graph.stories[object.story].id,
                    after: object.id,
                    values,
                    columns: object.columns,
                };
            } else if ('digest' in object) {
                // A copy of the image itself, a quarter inch on: a group fitting or clipping it
                // stays with the original.
                if (ownlyTransformed(graph, object.node)) {
                    text('publishing-canvas-error', say('publishing.duplicate-transformed'));
                    return;
                }
                const offset = (q: SignedInches) => inchesOf(add(rational(q), grid(16)));
                change = {
                    kind: 'image-edit',
                    operation: 'create',
                    imageId: '',
                    pageId: graph.pages[object.page].id,
                    digest: object.digest,
                    lengths: [
                        offset(object.lengths[0]!),
                        offset(object.lengths[1]!),
                        object.lengths[2],
                        object.lengths[3],
                    ],
                };
            } else if ('shape' in object) {
                // A drawn shape's own bytes, a quarter inch on, every option kept (its stroke,
                // corners, paint by name, effects): the tree's copy writes the move as a
                // translate would.
                const quarter = { numerator: '1', denominator: '4', negative: false };
                change = {
                    kind: 'page-tree',
                    action: 'copy',
                    ids: [objectKey(object)],
                    dx: quarter,
                    dy: quarter,
                };
            } else {
                const moved = objectChange(object, graph, 16, 16, false);
                if (moved.kind === 'page-tree') {
                    text('publishing-canvas-error', say('publishing.duplicate-tree'));
                    return;
                } else if (moved.kind === 'graphic-edit')
                    change = { ...moved, operation: 'create', graphicId: '' };
                else return;
            }
        } else {
            change = { kind: 'page-tree', action, ids: [objectKey(object)] };
        }
        if (await workspaceChange(change)) {
            // Front and back renumber the tree: an object with no id is not followed.
            if (action === 'delete' || (action !== 'duplicate' && selectedObject.startsWith('#')))
                selectedObject = '';
            workspace();
        }
    }
    for (const name of ['frame', 'rectangle', 'ellipse', 'line'] as const)
        $('tool-' + name).addEventListener('click', () => {
            threadAfter = '';
            setTool(name);
        });
    $('tool-image').addEventListener('click', () => {
        if (!pendingInput()) inputFile.click();
    });
    $('tool-crop').addEventListener('click', () => {
        if (selected() && !('digest' in selected()!)) selectedObject = '';
        threadAfter = '';
        setTool('crop');
    });
    $('publishing-image-fit-once').addEventListener('click', () => {
        const imageId = imageChoice.value;
        if (imageId) void workspaceChange({ kind: 'image-edit', operation: 'fit-once', imageId });
    });
    // The group's fit and content-align: one edit of the group holding the image, or of a new one
    // whose box is the rectangle the image fills now.
    $('publishing-image-fit-apply').addEventListener('click', () => {
        const imageId = imageChoice.value;
        const fit = imageFit.value as GroupFit | 'none';
        if (!imageId) return;
        const change: PublishingChange = {
            kind: 'image-edit',
            operation: 'fit',
            imageId,
            fit,
            ...(fit === 'none' ? {} : { contentAlign: imageAlign.value as ContentAlign }),
        };
        followWrap(change);
        void workspaceChange(change).then((done) => {
            if (!done) follow = null;
        });
    });
    // Show in Source beyond text: the frame that refused a caret, or the subject's declaration.
    function revealSubject() {
        const object = ports.store.get().selection.subject.kind === 'object' && selected();
        const at = revealNode ?? (object ? object.node : null);
        const node = at === null ? null : graph?.nodes[at];
        revealNode = null;
        if (!node) return false;
        ports.showSource(true, 'source');
        ports.view.dispatch({
            selection: {
                anchor: node.reveal.start,
                head: node.reveal.start + node.reveal.length,
            },
            effects: EditorView.scrollIntoView(node.reveal.start, { y: 'center', x: 'start' }),
        });
        ports.view.focus();
        return true;
    }
    const inputFile = $<HTMLInputElement>('place-image-file');
    inputFile.addEventListener('change', () => {
        const chosen = inputFile.files?.[0] ?? null;
        inputFile.value = '';
        if (!chosen) return;
        // A WebP, GIF, BMP or AVIF is offered as a PNG copy first (the engine reads none).
        void convertOnPlace(chosen)
            .then((file) => {
                placing = file;
                if (placing) setTool('image');
            })
            .catch((error) => text('publishing-canvas-error', shown(error)));
    });
    $('thread-draw').addEventListener('click', () => {
        const object = selected();
        if (object) beginThread(object);
    });
    for (const action of ['duplicate', 'delete', 'front', 'back'] as const)
        $('object-' + action).addEventListener('click', () => void objectAction(action));
    $('frame-columns-apply').addEventListener('click', () => {
        const o = selected();
        if (o && 'story' in o)
            void workspaceChange({
                kind: 'frame-properties',
                frame: o.id,
                columns: Number(input('columns').value),
                columnBalance: input('column-balance').checked,
            });
    });
    // A designed page, after the last declaration, on the selected page's paper: '' or why not.
    /** What the canvas said when a page verb changed nothing, else `key`'s message. */
    const refusedWith = (key: 'publishing.page-not-added' | 'publishing.page-not-deleted') =>
        $('publishing-canvas-error').textContent || say(key);
    async function addPage() {
        if (!selectedPage) return say('editor.no-document');
        const add = () => workspaceChange({ kind: 'page-create', pageId: selectedPage });
        const read = () => graphOf(sourceKey());
        const added = await showAdded(() => ports.frame, add, read);
        return added ? '' : refusedWith('publishing.page-not-added');
    }
    for (const id of ['page-add', 'pages-add'])
        $(id).addEventListener('click', () => void addPage());
    /** Deletes the selected designed page with all it holds, one Undo step; '' or why not. */
    async function deletePage() {
        const page = graph?.pages.find((p) => p.id === selectedPage);
        if (!graph || !page) return say('editor.still-updating');
        // A paginate's page is its text's; the blank before a spread is none of the source's.
        if (page.flow !== null || page.opening === 'blank')
            return say('publishing.page-delete-made');
        return (await workspaceChange({
            kind: 'page-tree',
            action: 'page-delete',
            ids: [],
            target: page.id,
        }))
            ? ''
            : refusedWith('publishing.page-not-deleted');
    }
    /** A Page menu verb on the selected page; '' or why not. */
    function pageAction(action: PageAction): Promise<string> {
        if (action === 'add') return addPage();
        if (action === 'delete') return deletePage();
        if (action === 'earlier' || action === 'later')
            return graph
                ? movePage(pageUnit(graph, selectedPage), action)
                : Promise.resolve(say('editor.still-updating'));
        if (action === 'decorations') openDecorations();
        else {
            ports.events.emit('show-panel', 'pages');
            $('pages-master').focus();
        }
        return Promise.resolve('');
    }
    /** Master pages (LANGUAGE §4, the GUI's): any other designed page, copied once. */
    function masterValues() {
        const master = $<HTMLSelectElement>('pages-master');
        const chosen = master.value;
        master.replaceChildren();
        if (graph?.outcome === 0)
            for (const [index, page] of graph.pages.entries())
                if (page.flow === null && page.id !== selectedPage)
                    addOption(master, page.id, pageLabel(graph, index));
        master.value = chosen;
        if (master.selectedIndex < 0 && master.options.length) master.selectedIndex = 0;
        $<HTMLButtonElement>('pages-master-apply').disabled =
            !master.value ||
            !graph?.pages.some((page) => page.id === selectedPage && page.flow === null);
    }
    $('pages-master-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const master = $<HTMLSelectElement>('pages-master').value;
        if (!master || !selectedPage) return;
        void (async () => {
            if (
                await workspaceChange({
                    kind: 'page-tree',
                    action: 'page-copy',
                    ids: [master],
                    target: selectedPage,
                })
            )
                workspace();
        })();
    });
    // The Page menu: the page the selection is about, as the Pages panel's own controls act.
    ports.events.on('page-action', ({ action, done }) => void pageAction(action).then(done));
    $('decorations-open').addEventListener('click', () => openDecorations());
    function openDecorations() {
        selectedObject = '';
        frameMode = true;
        tool = 'select';
        if (graph) pageOrder.value = pageUnit(graph, selectedPage);
        if (graph) decorationOwner.value = decorationOwnerOf(graph, selectedPage);
        decorationValues();
        panel.hidden = false;
        panel.dataset.open = 'true';
        workspace();
    }
    {
        // Export is written in the kit's dialog markup and keeps Tab inside it as kit dialogs do.
        const dialog = $<HTMLDialogElement>('export-dialog');
        trapFocus(dialog);
        // File › Export… (Ctrl+P) asks for its dialog through the events.
        ports.events.on('open-dialog', (wanted) => {
            if (wanted !== 'export') return;
            if (pendingInput()) {
                text('publishing-canvas-error', busy().message);
                return;
            }
            if (!dialog.open) dialog.showModal();
            refreshPublishing();
        });
        $('export-close').addEventListener('click', () => dialog.close());
    }
    // The selected object's own `style:` (LANGUAGE §6), written in its call as one Source
    // change and one Undo step; Edit Style shows that style.
    $('object-style-apply').addEventListener('click', () => {
        text('publishing-action-error', '');
        try {
            const object = selected();
            const value = $<HTMLSelectElement>('object-style').value;
            if (!graph || !object || object.node === null)
                throw refusal('publishing.choose-object');
            if (ports.busy || ports.pending.length) throw busy();
            if (key !== sourceKey() || (value && !graph.styles.some((s) => s.id === value)))
                throw changed();
            const reveal = graph.nodes[object.node].reveal;
            const changes = objectStyleChanges(
                ports.view.state.doc.toString(),
                reveal.start,
                value,
            );
            if (changes.length) ports.view.dispatch({ changes, userEvent: 'input.style' });
        } catch (error) {
            text('publishing-action-error', shown(error));
        }
    });
    $('object-mask-apply').addEventListener('click', () => {
        // The mask tool (LANGUAGE §10): one page tree action, one Undo step.
        const object = selected();
        const artwork = $<HTMLSelectElement>('object-mask').value;
        if (!object || !graph) return;
        text('publishing-action-error', '');
        void (async () => {
            const done = await workspaceChange(
                artwork
                    ? { kind: 'page-tree', action: 'mask', ids: [objectKey(object)], name: artwork }
                    : { kind: 'page-tree', action: 'mask', ids: [objectKey(object)], value: null },
            );
            // A new group renumbers the tree: an object with no id is not followed.
            if (done && selectedObject.startsWith('#')) selectedObject = '';
            workspace();
        })();
    });
    $('object-style-edit').addEventListener('click', () => {
        const value = $<HTMLSelectElement>('object-style').value;
        void ports.commands.run('style.edit', value);
    });

    function show(story: string | null) {
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        const report = (message: string) => {
            sync();
            if (captured?.document === documentId && action === attempt)
                text('publishing-action-error', message);
        };
        void (async () => {
            try {
                if (!captured || pendingInput()) throw busy();
                if (
                    key !== sourceKey() ||
                    graph?.outcome !== 0 ||
                    (story !== null && !graph.stories.some((item) => item.id === story))
                )
                    throw changed();
                await ports.selectStory(story, captured.document, captured.revision);
            } catch (error) {
                report(shown(error));
            } finally {
                sync();
            }
        })();
    }
    $('publishing-story-form').addEventListener('submit', (event) => {
        event.preventDefault();
        show(choice.value);
    });
    $('publishing-canvas').addEventListener('click', () => show(null));
    return { refreshPublishing, revealSubject };
}

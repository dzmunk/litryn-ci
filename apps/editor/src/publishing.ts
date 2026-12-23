import type { ExportDialog } from './root/export_dialog';
import { convertOnPlace, imageData, replacementPlan } from './image_copies';
import { pageList } from './ui/pages/page_list';
import { pageThumbnails } from './ui/pages/page_thumbnails';
import { EditorView } from '@codemirror/view';
import type { createLayersPanel } from './layers_panel';
import { mountOutline } from './outline_mount';
import { showAdded } from './ui/canvas/show_object';
import { historyFollower } from './ui/canvas/history_follow';
import { listenToPageObjects } from './commands/page_objects';
import { drawnFrame, objectByKey, followObject, type CanvasObject } from './edits/object_change';
import { objectPreviews } from './ui/canvas/object_previews';
import { inTextOutline } from './ui/canvas/in_text_outline';
import { createCanvasOverlay, type CanvasContext, type CanvasTool } from './ui/canvas/overlay';
import { $, attribute, hide } from './dom';
import { whenShown } from './ui/kit/dom';
import { storyComposerControl } from './ui/properties/story_composer';
import { sharedPanel } from './ui/properties/shared_values';
import { clearDrafts, formFields } from './ui/kit/form_draft';
import type { EditorPorts } from './editor_ports';
import { objectSubject } from './core/selection';
import { currentTextObjects } from './core/text_objects_reading';
import type { PublishingState, PublishingChange } from './protocol';
import { onChange } from './state/store';
import { inTextCommands } from './edits/in_text_commands';
import { chosenInText } from './ui/canvas/in_text_outline';
import { drawnLineMove, pageLineBox, writtenSpan } from './edits/drawn_line';
import type { DrawnRequest } from './ui/canvas/drawn_shape';
import { lineTurner, objectMenuPort } from './ui/canvas/menu_ports';
import { textMenuPress } from './ui/canvas/text_menu_press';
import { flowStatus, lastFrame, showCapacity, storyCapacity } from './ui/pages/story_capacity';
import type { PageAction } from './state/events';
import {
    frameTextStates,
    signedInches,
    inches,
    objectKey,
    ordinalKey,
    ordinalShape,
    ownersKept,
    treeShape,
} from './edits/geometry';
import { storyName } from './protocol';
import { pageUnit, pageUnits } from './edits/pages';
import { decorationsOf } from './edits/decorations';
import { refusal, say, shown } from './messages/say';
import { keepOptions, writeDisabled } from './ui/kit/steady';
import { loadPart } from './state/code_parts';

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
) {
    // The Layers part loads when first shown, or when the Object menu first acts: until then no
    // object is hidden or locked, and there is nothing to draw.
    let layers: ReturnType<typeof createLayersPanel> | null = null;
    let loadingLayers: Promise<void> | null = null;
    ports.events.on('object-change', (change) => (change ? followWrap(change) : (follow = null)));
    ports.events.on('image-replace', (asked) => void replaceImage(asked));
    const layersPart = () => loadPart(() => import('./layers_panel'));
    const loadLayers = () =>
        (loadingLayers ??= layersPart().then(({ createLayersPanel }) => {
            layers = createLayersPanel({
                graph: () => graph,
                page: () => selectedPage,
                selectedObject: () => (selectedRows ? '' : selectedObject),
                remove: () => {
                    const subject = ports.store.get().selection.subject;
                    if (subject.kind === 'object' && subject.rows)
                        void ports.commands.run('object.delete');
                },
                selectObject(id, rows) {
                    selectedRows = rows?.length ? rows : null;
                    selectedObject = id && !layers?.blocked(id) ? id : '';
                    const subject = selectedRows ? layerSubject() : null;
                    ports.showObject(subject, true);
                    syncCanvas();
                    if (subject?.key || subject?.decoration !== undefined) {
                        openProperties();
                        ports.events.emit('show-dock', 'properties');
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
                length: signedInches,
                source: (start, length) => ports.view.state.doc.sliceString(start, start + length),
            });
            if (!selectedRows && frameMode) layers.chooseCanvas(selectedObject);
            layers.render();
            part.inert = false;
        }));
    // Inert until then, so no control in it takes a click with nothing to handle it.
    const part = $('layers');
    whenShown(part, () => void loadLayers());
    const outlinePanel = mountOutline(ports);
    const panel = $('publishing-panel'),
        choice = $<HTMLSelectElement>('publishing-story'),
        submit = $<HTMLButtonElement>('publishing-select');
    // Properties shown, and open where a narrow window makes it a drawer.
    const openProperties = () =>
        Object.assign(panel, { hidden: false }).setAttribute('data-open', 'true');
    let documentId: string | null = null,
        key = '',
        readPublication = '',
        attempt = 0,
        reading = false;
    // The graph read in flight, which a proof waits for.
    // What selects a shape just drawn (ui/canvas/drawn_shape.ts), loaded with the first one.
    const drawnShapes = () => loadPart(() => import('./ui/canvas/drawn_shape'));
    let readingGraph: Promise<void> | null = null;
    let graph: PublishingState | null = null;
    let frameMode = false;
    // Chosen with the Text tool, which stays (EDITOR_APP "One tool for text and objects").
    let reached = false;
    let tool: CanvasTool = 'select';
    let selectedObject = '';
    let selectedRows: readonly string[] | null = null;
    const followRestored = historyFollower({
        events: ports.events,
        commands: ports.commands,
        frame: () => ports.frame,
        current: () => ports.current,
        graph: () => graph,
        read: (document, revision) => key === `${document}:${revision}`,
        reading: () => reading,
        textObjects: () => currentTextObjects(ports.store.get(), ports.current),
        held: () => selectedObject,
        select: (object) => selectOnCanvas(object, false),
    });
    function layerSubject() {
        return selectedRows && layers
            ? layers.subject(selectedRows, selectedObject, readPublication)
            : null;
    }
    // A group inserted around a leaf moves it from `#N` to `#N+1` (followWrap).
    let follow: ReturnType<typeof followObject> = null;
    let selectedShape = '';
    let selectedOrdinals = '';
    const pagesKept = ownersKept();
    let revealNode: number | null = null;
    let selectedPage = '';
    // The unit the editor's own page move just placed, and the source it moved it from.
    let movedUnit: { index: number; from: string } | null = null;
    // The source the Pages list shows: a press on a row of another is refused.
    let listed = '';
    let displayedSelection: ReturnType<
        NonNullable<Window['litrynPreview']>['selectionState']
    > | null = null;
    let threadAfter = '';
    let placing: File | null = null;
    let interaction = 0;
    // The object a draw on a page adds, selected once the publication of its revision is read.
    let drawnRequest: DrawnRequest | null = null;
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
    let output: ExportDialog | undefined;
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
    let followedStory = '';
    let gesturing = () => false;
    const composer = storyComposerControl($<HTMLFormElement>('publishing-composer-form'), choice, {
        source: sourceKey,
        ready: () =>
            !!ports.current && !gesturing() && idle() && !pendingInput() && key === sourceKey(),
        async read(story) {
            const current = ports.current!;
            const r = await ports.queryTypography({ story }, current.document, current.revision);
            return r.status ? null : (r.composition?.composer ?? null);
        },
        async change(story, value) {
            const captured = ports.current,
                action = ++attempt;
            text('publishing-action-error', '');
            try {
                if (!captured || pendingInput()) throw busy();
                if (key !== sourceKey() || !graph?.stories.some((item) => item.id === story))
                    throw changed();
                const outcome = await ports.commands.run('story.set-composer', {
                    value,
                    document: captured.document,
                    selected: { story, revision: captured.revision },
                });
                if (
                    outcome.kind === 'refused' &&
                    captured.document === documentId &&
                    action === attempt
                )
                    text('publishing-action-error', outcome.reason);
            } catch (error) {
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', shown(error));
            } finally {
                void read();
            }
        },
        refresh: sync,
    });
    // Every document is a publication: its tools open by default once per
    // document. Applied on change only, so View toggles remain the person's choice.
    let shownFor = '';
    let storyShown = false;
    // Whether the canvas tools take a press: steady as storyShown is.
    let drawable = false;
    let toolShown = '';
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
    const thumbnails = pageThumbnails(() => ports.frame);
    const pages = pageList($('page-list'), thumbnails, {
        choose(page, index) {
            if (listed !== sourceKey() || pendingInput()) {
                text('publishing-canvas-error', busy().message);
                return;
            }
            selectedPage = page.id;
            movedUnit = null;
            selectedRows = null;
            selectedObject = '';
            // The page is the subject: no object, no text selection.
            ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
            displayedSelection = null;
            ports.showPage(page.id, true);
            ports.frame.contentDocument
                ?.querySelectorAll('svg.page')
                [index]?.scrollIntoView({ block: 'start' });
            // Properties shows the chosen page; page actions (order, parent) act on it.
            openProperties();
            sync();
        },
        // The Page menu's verbs on the row's page: choosing it first.
        act(page, _index, action, button) {
            button.click();
            if (selectedPage === page.id)
                void pageAction(action).then(
                    (said) => said && text('publishing-canvas-error', said),
                );
        },
    });
    function sync() {
        workflowPanels();
        if (frameMode) reached = false;
        if (documentId !== (ports.current?.document ?? null)) {
            documentId = ports.current?.document ?? null;
            key = '';
            storyShown = false;
            drawable = false;
            graph = null;
            shared.report('');
            displayedSelection = null;
            frameMode = false;
            tool = 'select';
            selectedRows = null;
            selectedObject = selectedPage = threadAfter = listed = '';
            pages.clear();
            layers?.reset();
            placing = null;
            attempt++;
            choice.replaceChildren();
            text('publishing-action-error', '');
            text('publishing-query-error', '');
            text('publishing-canvas-error', '');
            output?.reset();
        }
        // The controls follow the graph of the current source: a read of it (a publication's, the
        // selection's typography once typing rests) leaves them as they are, so a click then is
        // not lost. What they ask waits the read out (workspaceChange, the source barrier).
        const available = key === sourceKey() && graph?.outcome === 0;
        const hasStory = available && !!graph?.stories.length;
        // Steady while a key lands and the graph is read again (an action meanwhile is refused).
        if (idle() && key === sourceKey()) {
            storyShown = hasStory;
            drawable = available;
        }
        writeDisabled(choice, !storyShown);
        composer.show(storyShown);
        text('publishing-flow', flowStatus(ports.current?.flow, graph));
        writeDisabled(submit, !storyShown || !ports.current?.authorized);
        writeDisabled(
            $<HTMLButtonElement>('publishing-canvas'),
            !drawable || !ports.current?.authorized,
        );
        const full =
            ports.current?.compositionView === 'Publication' && !ports.current?.selectedStory;
        output?.sync();
        $('publishing-tools').hidden = !full;
        // A tool pressed while typed input lands is refused and says why (setTool): disabled at
        // each key, the tools would be drawn again, and flicker, as the person types.
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            writeDisabled($<HTMLButtonElement>('tool-' + name), !drawable || !full);
        for (const [id, on] of [
            ['publishing-frame-tool', frameMode && tool === 'select'],
            ['publishing-text-tool', !frameMode],
        ] as const)
            if ($(id).getAttribute('aria-pressed') !== String(on))
                $(id).setAttribute('aria-pressed', String(on));
        const shownTool = frameMode ? tool : 'text';
        if (shownTool !== toolShown) ports.events.emit('tool-shown', (toolShown = shownTool));
        syncTextRefusals();
        syncCanvas();
        capacity();
        workspace();
        // The object is the subject only while the select tool holds it.
        const layer = layerSubject();
        if (selectedRows && !layer) {
            selectedRows = null;
            selectedObject = '';
        }
        ports.showObject(
            layer ??
                (frameMode || reached
                    ? objectSubject(graph, selectedObject, readPublication)
                    : null),
        );
    }
    const outline = inTextOutline();
    const textMenuOn = textMenuPress(
        () => ports.frame,
        (x, y, back) => void ports.commands.run('text.context-menu', { x, y, back }),
    );
    function syncCanvas() {
        textMenuOn(ports.frame.contentDocument);
        outline(ports.frame.contentDocument, ports.store.get());
        canvas.sync(canvasContext(), !!graph && key !== '' && !!ports.current?.authorized, {
            tool,
            guidesOnly: !frameMode,
        });
    }
    const capacityLists = {
        stories: $('publishing-story-status'),
        pick: (story: string) => {
            if (!idle() || pendingInput()) return text('publishing-action-error', busy().message);
            choice.value = story;
            if (graph?.outcome === 0) sync();
            void composer.request();
            choice.focus();
        },
        show: (story: string) => void (graph && pickObject(lastFrame(graph, story))),
    };
    function capacity() {
        // While a key lands the reports stand until the graph is read again; a page not yet
        // composed at it says so, as stale results never claim capacity.
        if (graph && key !== sourceKey() && capacityKey) return;
        const currentGraph = graph?.outcome === 0 && key === sourceKey() ? graph : null;
        const native =
            currentGraph && ports.upToDate()
                ? ports.frame.contentWindow?.litrynPreview?.publishing?.()
                : null;
        const reports = storyCapacity(currentGraph, native);
        const signature = JSON.stringify(reports);
        if (signature === capacityKey) return;
        capacityKey = signature;
        showCapacity(capacityLists, reports, !!currentGraph, text);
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
    onChange(
        ports.store,
        (s) => s.selection.subject,
        () => outline(ports.frame.contentDocument, ports.store.get()),
    );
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
                movedUnit = null;
            }
            // An object with no id is `#N` of one revision: once the tree changes shape, N may
            // name another object, so that selection is dropped.
            const shape = treeShape(graph);
            const moved = graph && follow?.(graph, captured);
            if (follow && captured !== follow.fromKey) follow = null;
            if (shape !== selectedShape) {
                if (moved && selectedObject === moved.from) {
                    selectedObject = moved.to;
                    // Retire old ordinals before selecting the child in its new group.
                    layers?.render();
                    layers?.chooseCanvas(moved.to);
                    if (selectedRows) selectedRows = [moved.to];
                } else if (selectedObject.startsWith('#')) selectedObject = '';
            }
            selectedShape = shape;
            // An id-less frame, page or paginate is `@frameN`, `@pageN` or `@paginateN` (its text
            // `@@frameN`, `@@paginateN`) of one revision likewise: once an id-less one is written
            // before it, N names another, so a held choice of one is dropped, and a story view of
            // such a text returns to the publication.
            const numbered = ordinalShape(graph),
                pagesHeld = pagesKept(graph);
            if (numbered !== selectedOrdinals) {
                if (ordinalKey(selectedObject)) selectedObject = '';
                if (ordinalKey(selectedPage) && !pagesHeld) selectedPage = '';
                if (ordinalKey(choice.value)) choice.value = '';
                leaveStory = ordinalKey(ports.current?.selectedStory ?? '');
            }
            selectedOrdinals = numbered;
            if (result.status || !graph) throw refusal('editor.not-current');
            keepOptions(
                choice,
                graph.outcome === 0
                    ? graph.stories.map((story) => [
                          story.id,
                          `${storyName(story.id)}${story.firstFrame === null ? ' · unplaced' : ''}`,
                      ])
                    : [],
                ports.current?.selectedStory ?? choice.value,
            );
            if (graph.outcome === 0) {
                text('publishing-query-error', '');
                if (graph?.outcome === 0) sync();
                await composer.request();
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
        const root = readPublication === publicationKey() && ports.frame.contentDocument;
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
            selected: frameMode || reached ? selectedObject : '',
            chosen: frameMode ? (selectedRows ?? []) : [],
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
    // The Select tool with `object` chosen, the caret dropped.
    function pickObject(object: CanvasObject | undefined) {
        if (pendingInput()) return (text('publishing-canvas-error', busy().message), false);
        if (!object) return false;
        frameMode = true;
        tool = 'select';
        ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
        selectOnCanvas(object);
        refreshPublishing();
        return true;
    }
    function selectOnCanvas(frame: CanvasObject, open = true) {
        if (!graph) return;
        selectedRows = null;
        selectedObject = objectKey(frame);
        ports.showObject(objectSubject(graph, selectedObject, readPublication), true);
        selectedPage = graph.pages[frame.page].id;
        layers?.chooseCanvas(selectedObject);
        if (open) {
            // Closed and hidden at once (its toggle event, which hides it too, comes a task later).
            Object.assign($('publication-advanced'), { open: false, hidden: true });
            openProperties();
        }
        if ('shape' in frame || 'digest' in frame) {
            workspace();
            return;
        }
        const story = graph.stories[frame.story];
        if (choice.value !== story.id) {
            choice.value = story.id;
            if (graph?.outcome === 0) sync();
        }
        workspace();
    }
    const lineTurn = lineTurner(ports.commands, (reason) =>
        text('publishing-canvas-error', reason),
    );
    const canvas = createCanvasOverlay({
        context: canvasContext,
        held: canvasKey,
        layerBlocked: (id) => layers?.blocked(id) ?? false,
        select: (frame) => {
            if ((reached = !frameMode))
                ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
            selectOnCanvas(frame);
        },
        toggleChosen: (object) => void loadLayers().then(() => layers?.toggle(objectKey(object))),
        // The Text tool's press on a shape or picture, or Escape in a frame's text: the Select
        // tool with it chosen, the caret dropped (EDITOR_APP "One tool for text and objects").
        pick: pickObject,
        edit: (frame, context) => void editFrame(frame, `${context.document}:${context.revision}`),
        create: (page, bounds, context, handed, settled) =>
            void createObject(page, bounds, context, handed)
                .then(
                    (made) => settled?.(made === true),
                    () => settled?.(false),
                )
                .finally(handed),
        readInText: (painted, wanted) =>
            void ports.commands.run('object.read-in-text', wanted ? undefined : painted),
        deleteInText: (key) => void ports.commands.run('object.delete', key),
        menu: objectMenuPort(() => ports.frame, ports.events),
        lineInGroup: lineTurn,
        ...objectPreviews(ports.events),
        chosenInText: chosenInText(ports.store),
        selectInText: (key) => {
            openProperties();
            return ports.commands.run('object.select-in-text', key);
        },
        leaveInText: (after) => {
            // The press goes to the text, as a click beside a drawn shape does in a word processor:
            // the Text tool, and the caret the press placed told again once the object is chosen
            // no more (it was kept beside the object while it stood chosen).
            const left = reached && !frameMode;
            if (left) [reached, selectedObject] = [false, ''];
            if (!after && ports.store.get().selection.subject.kind !== 'in-text')
                return left ? refreshPublishing() : undefined;
            frameMode = false;
            tool = 'select';
            void ports.commands.run('object.leave-in-text', after).then(() => refreshPublishing());
        },
        action: (action, object) => {
            selectedObject = objectKey(object);
            if (action === 'thread') beginThread(object);
            else void ports.commands.run('object.delete');
        },
        report: (message, captured) => {
            if (captured.document === ports.current?.document)
                text('publishing-canvas-error', message);
        },
        refusedText: (frame) => textRefused(frame),
        relationship(bound, intention, captured) {
            pendingRelationship = {
                bound,
                intention,
                document: captured.document,
                revision: captured.revision,
                key: captured.key,
            };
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
    ports.holdCompletion(() => gesturing() || fieldInUse(document.activeElement), canvas.holding);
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
            reached = false;
            tool = 'select';
            threadAfter = '';
            refreshPublishing();
        });
    }
    function refreshPublishing() {
        sync();
        queueMicrotask(() => void read());
    }
    // File › Document Settings clears selection so Properties shows the document.
    ports.events.on('show-document', () => {
        selectedRows = null;
        selectedObject = '';
        frameMode = false;
        tool = 'select';
        ports.frame.contentWindow?.litrynPreview?.clearSelection?.();
        displayedSelection = null;
        ports.showPage(selectedPage, true);
        openProperties();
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
    // Advanced publication stands while open: the Properties menu opens it, its summary closes it.
    const advanced = $<HTMLDetailsElement>('publication-advanced');
    advanced.addEventListener('toggle', () => {
        advanced.hidden = !advanced.open;
        sync();
    });
    ports.events.on('show-advanced', () => {
        advanced.open = !(advanced.hidden = false);
        advanced.scrollIntoView({ block: 'nearest' });
    });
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
        sync();
        void composer.request();
    });
    function followWrap(change: PublishingChange) {
        const live = ports.current;
        follow = live && graph && key === sourceKey() ? followObject(graph, change, live) : null;
    }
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
    function selected() {
        return graph && selectedObject ? objectByKey(graph, selectedObject) : undefined;
    }
    // Shared values and the fields reading them: the graph's explanation, and the two separate
    // decisions it offers. Only checked native commands change anything.
    const relationships = $('relationships');
    const shared = sharedPanel(relationships, (apply) => void relationshipResolve(apply));
    let pendingRelationship: {
        revision: string;
        key: string;
        bound: PublishingState['bindings'];
        intention: PublishingChange;
        document: string;
    } | null = null;
    async function relationshipChange(change: PublishingChange, expected: string) {
        const state = ports.current;
        if (!state) return;
        shared.report('');
        try {
            if (expected !== sourceKey()) throw changed();
            await ports.changePublishing(change, state.document, state.revision);
        } catch (error) {
            if (ports.current?.document === state.document) shared.report(shown(error));
            throw error;
        }
    }
    async function relationshipResolve(apply: boolean) {
        const pending = pendingRelationship;
        pendingRelationship = null;
        relationshipsRender();
        if (!pending || !apply || ports.current?.document !== pending.document) return;
        try {
            if (pending.key !== canvasKey()) {
                shared.report(say('publishing.select-again'));
                return;
            }
            await relationshipChange(
                {
                    kind: 'value-fix',
                    starts: pending.bound.map((b) => b.start),
                },
                `${pending.document}:${pending.revision}`,
            );
            await relationshipChange(
                pending.intention,
                `${pending.document}:${BigInt(pending.revision) + 1n}`,
            );
        } catch {
            // Reported at the control; the relationship stays or the fixed value stands, each
            // an exact, undoable source state.
        } finally {
            sync();
            void read();
        }
    }
    // Shared values show while the graph has any, or one is being made.
    function relationshipsHidden() {
        return !graph || (!graph.values.length && !graph.bindings.length && !pendingRelationship);
    }
    function relationshipsRender() {
        const object = selected();
        if (pendingRelationship && pendingRelationship.key !== `${sourceKey()}:${publicationKey()}`)
            pendingRelationship = null;
        hide(relationships, relationshipsHidden());
        const captured = key;
        shared.show(documentId ?? '', graph, object ? objectKey(object) : '', (change) => {
            void relationshipChange(change, captured)
                .catch(() => undefined)
                .finally(() => void read());
        });
        shared.ask(pendingRelationship?.bound, graph);
    }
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
                    ports.activePane = 'document';
                    choice.value = added[0].id;
                    if (graph?.outcome === 0) sync();
                }
            }
        }
        if (drawnRequest && ports.upToDate() && key === sourceKey() && graph?.outcome === 0) {
            const { document, revision, interaction: at, page, tool: drawn } = drawnRequest;
            drawnRequest = null;
            const read = graph;
            void drawnShapes().then(({ drawnLast }) => {
                const made = graph === read && frameMode && drawnLast(read, page, drawn);
                const current = ports.current?.document === document && at === interaction;
                if (made && current && ports.current?.revision === revision) selectOnCanvas(made);
            });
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
                if (graph?.outcome === 0) sync();
            }
        }
        void composer.request();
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
        attribute(panel, 'data-advanced', String(advanced));
        for (const section of panel.querySelectorAll<HTMLElement>('[data-context]'))
            hide(section, !advanced && !section.dataset.context!.split(' ').includes(scope));
        composer.show(storyShown);
        hide(relationships, relationshipsHidden());
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            attribute($('tool-' + name), 'aria-pressed', String(frameMode && tool === name));
        if (!available || !graph) return;
        if (!graph.pages.some((p) => p.id === selectedPage))
            selectedPage = graph.pages[0]?.id ?? '';
        ports.showPage(selectedPage);
        // The list shows the pages: a row is built again only where what it shows changed.
        listed = key;
        pages.show(graph, selectedPage, decorationsOf);
        thumbnails.painted();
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
        canvas.sync(null, false, { tool, guidesOnly: true });
        const refused = textStates().find((s) => s.id === frame.id)?.state === 'refused';
        if (refused || !preview.focusStory(preview.publication, story, frame.id)) {
            if (refused) textRefused(frame);
            else text('publishing-canvas-error', say('publishing.frame-no-text-place'));
        } else ports.activePane = 'document';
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
    /** Bind the picker before reading the file, and check the same selection after it. */
    async function replaceImage(asked: { key: string; document: string; file: File }) {
        try {
            const subject = ports.store.get().selection.subject;
            const captured = canvasKey();
            if (!captured) throw busy();
            const current = () =>
                ports.current?.document === asked.document &&
                ports.store.get().selection.subject === subject &&
                canvasKey() === captured;
            if (subject.kind !== 'object' || subject.key !== asked.key || !current())
                throw refusal('publishing.select-again');
            const plan = await replacementPlan(asked.file, asked.key);
            if (!plan) return;
            if (!current() || graph?.outcome !== 0) throw refusal('publishing.select-again');
            await workspaceChange(plan(graph));
        } catch (error) {
            text('publishing-canvas-error', shown(error));
        }
    }
    async function workspaceChange(
        change: PublishingChange,
        context?: CanvasContext,
        handed?: () => void,
    ) {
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
            // Handed once asked, not once done: the change waits on the source barrier behind a
            // completion, which waits for the canvas to let it go.
            const changed = ports.changePublishing(change, current.document, current.revision);
            handed?.();
            await changed;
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
    /** A line drawn in text across, up or left was written as the box it takes (the engine writes
     * a line in text running down and right only): it is turned to the run drawn, held in a group
     * sized to it (object.line-in-group), a second Undo step until the engine writes it at once.
     * The new line is the one in the text the drawing inserted. */
    async function turnDrawnLine(before: string, bounds: number[]) {
        // Its objects are read on the publication the drawing made, once the page shows it.
        for (let waited = 0; !ports.upToDate() || ports.pending.length; waited += 50) {
            if (waited > 10000)
                return text('publishing-canvas-error', say('editor.still-updating'));
            await new Promise((resolve) => setTimeout(resolve, 50));
        }
        await ports.commands.run('object.read-in-text');
        const { start, end } = writtenSpan(before, ports.view.state.doc.toString());
        const made = currentTextObjects(ports.store.get(), ports.current)?.find(
            (o) => o.command === 'line' && o.source[0] >= start && o.source[1] <= end,
        );
        const live = ports.current;
        if (!made || !live) return;
        await lineTurn(`${made.story} ${made.figure}`, drawnLineMove(bounds), live);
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
    // `handed` is called once the session has the change: until then a completion's publication,
    // which would refuse it, waits.
    async function createObject(
        page: number,
        bounds: number[],
        context: CanvasContext,
        handed: () => void,
    ) {
        const creationInteraction = interaction;
        const activeTool = context.tool,
            original = context.graph;
        const file = placing,
            after = threadAfter;
        // A line drawn other than down and right comes with its run (draw_tool.ts lineProposal).
        const run = activeTool === 'line' && bounds.length === 6 ? bounds.slice(4) : null;
        const inText = original.pages[page]?.flow != null;
        const box = run && !inText ? pageLineBox(bounds) : bounds.slice(0, 4);
        const q = box.map((n) => inches(`${Math.abs(n)}/64`));
        const signs = box.map((n) => n < 0);
        const pageId = original.pages[page]?.id;
        if (!pageId) return text('publishing-canvas-error', say('editor.changed-meanwhile'));
        try {
            let change: PublishingChange;
            if (activeTool === 'frame') {
                change = drawnFrame(original, pageId, q, after);
            } else if (activeTool === 'image') {
                const data = await imageData(file);
                // A background read in flight is no change: workspaceChange waits it out.
                if (canvasKey() !== context.key || tool !== activeTool || placing !== file)
                    throw refusal('publishing.place-cancelled');
                change = {
                    kind: 'image-edit',
                    operation: 'create',
                    imageId: '',
                    pageId,
                    ...data,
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
                        ...q.map((v, i) => ({ ...v, negative: signs[i]! })),
                        { ...inches(activeTool === 'line' ? '1/72' : '0'), negative: false },
                    ],
                    rgb: [0, 0, 0],
                };
            } else return;
            const drawnFrom = run && inText ? ports.view.state.doc.toString() : '';
            if (await workspaceChange(change, context, handed)) {
                if (run && inText) await turnDrawnLine(drawnFrom, bounds);
                threadAfter = '';
                placing = null;
                if (activeTool !== 'frame' && !inText)
                    drawnRequest = {
                        document: context.document,
                        revision: ports.current?.revision ?? '',
                        interaction: creationInteraction,
                        page: pageId,
                        tool: activeTool,
                    };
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
                // A shape drawn into text is selected, as a word processor selects what was just
                // drawn, so Properties offers its wrap and paint at once.
                if (inText && activeTool !== 'frame' && activeTool !== 'image')
                    void drawnShapes().then(({ selectDrawn }) =>
                        selectDrawn(
                            () => ports.frame,
                            [page, box],
                            () =>
                                ports.current?.document === context.document &&
                                frameMode &&
                                tool === 'select',
                            (key) => {
                                openProperties();
                                return ports.commands.run('object.select-in-text', key);
                            },
                        ),
                    );
                return true;
            }
        } catch (error) {
            if (context.document === ports.current?.document)
                text('publishing-canvas-error', shown(error));
        }
        return false;
    }
    listenToPageObjects(ports.events, {
        subject: () => ports.store.get().selection.subject,
        graph: () => (key === sourceKey() && readPublication === publicationKey() ? graph : null),
        publication: publicationKey,
        page: () => selectedPage,
        object: (id) => (id === selectedObject && !layers?.blocked(id) ? selected() : undefined),
        change: workspaceChange,
        clear() {
            selectedObject = '';
            selectedRows = null;
            ports.showObject(null);
            workspace();
        },
        remove: (rows) => layers?.remove(rows),
        layers: async () => {
            await loadLayers();
            return layers!;
        },
    });
    for (const name of ['frame', 'rectangle', 'ellipse', 'line'] as const)
        $('tool-' + name).addEventListener('click', () => {
            threadAfter = '';
            setTool(name);
        });
    $('tool-image').addEventListener('click', () => {
        if (pendingInput()) text('publishing-canvas-error', busy().message);
        else inputFile.click();
    });
    $('tool-crop').addEventListener('click', () => {
        if (!pendingInput() && selected() && !('digest' in selected()!)) selectedObject = '';
        threadAfter = '';
        setTool('crop');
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
    $('pages-add').addEventListener('click', () => void addPage());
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
        openDecorations();
        return Promise.resolve('');
    }
    // The Page menu: the page the selection is about, as the Pages panel's own controls act.
    ports.events.on('page-action', ({ action, done }) => void pageAction(action).then(done));
    $('decorations-open').addEventListener('click', () => openDecorations());
    function openDecorations() {
        selectedRows = null;
        selectedObject = '';
        frameMode = true;
        tool = 'select';
        ports.showPage(selectedPage, true);
        openProperties();
        workspace();
        ports.events.emit('show-decorations');
    }

    // A cold Export can finish loading after the user has resumed work elsewhere.
    async function openExport() {
        const captured = sourceKey(),
            action = interaction;
        try {
            if (pendingInput()) throw busy();
            if (!output) {
                const { ExportDialog } = await loadPart(() => import('./root/export_dialog'));
                if (action !== interaction || captured !== sourceKey()) return;
                if (pendingInput()) throw busy();
                output ??= new ExportDialog($<HTMLDialogElement>('export-dialog'), ports, {
                    sourceKey,
                    publicationKey,
                    pendingInput,
                    busy,
                    idle,
                    read,
                    state: () => ({ key, graph, readPublication, readingGraph }),
                    story(id) {
                        choice.value = id;
                        if (graph?.outcome === 0) sync();
                        void composer.request();
                        choice.focus();
                    },
                    decorations(id) {
                        selectedPage = id;
                        openDecorations();
                    },
                });
            }
            output.open();
            refreshPublishing();
        } catch (error) {
            if (action === interaction && captured === sourceKey())
                text('publishing-canvas-error', shown(error));
        }
    }
    ports.events.on('open-dialog', (wanted) => {
        if (wanted === 'export') void openExport();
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
    return { refreshPublishing, revealSubject, presses: canvas.presses };
}

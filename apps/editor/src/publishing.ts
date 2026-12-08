import { convertOnPlace } from './image_repair';
import { EditorView } from '@codemirror/view';
import { createLayersPanel } from './layers_panel';
import { createOutlinePanel } from './outline_panel';
import { createParagraphControls } from './paragraph_controls';
import {
    createPublishingCanvas,
    objectChange,
    type CanvasContext,
    type CanvasObject,
    type CanvasTool,
} from './publishing_canvas';
import { $ } from './dom';
import { colorOf, paintOf } from './paint_values';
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
import type {
    PublishingState,
    PublishingChange,
    ExactInches,
    FrameField,
    TextStyleField,
    ProofRequest,
    FlowField,
    CompositionField,
    ContentAlign,
    GroupFit,
    SignedInches,
    BoxCorner,
    BoxEdge,
    BoxField,
    BoxPaint,
    BoxValues,
} from './protocol';
import { elementStyleChanges, objectStyleChanges } from './heading_source';
import { styleLabel, unnamedStyle } from './styles';
import {
    add,
    frameTextStates,
    grid,
    inchesOf,
    ownlyTransformed,
    objectKey,
    rational,
    treeShape,
} from './composition_geometry';
import { FLOW_FIELDS, PAPER_SIZES, storyName } from './protocol';
import { isRangePart, RANGE_PARTS, rangeEntry, rangeHelp } from './typography_units';

const textFields: TextStyleField[] = [
    'font-family',
    'font-size',
    'language',
    'font-weight',
    'italic',
    'underline',
    'overline',
    'color',
    'caps',
    'figures',
    'figure-spacing',
    'ligatures',
    'discretionary-ligatures',
    'kerning',
    'fractions',
    'ordinals',
    'swash',
    'stylistic-sets',
    'tracking',
    'math-font',
    'strike',
    'overprint',
    'text-stroke',
];
const isTextField = (value: string): value is TextStyleField =>
    textFields.some((field) => field === value);
const frameFields: FrameField[] = ['x', 'y', 'width', 'height', 'inset', 'gutter'];
// Parse UI quantities exactly. Native schema/planning still owns geometry.
function inches(text: string, scale = 1n, unit = 'inches'): ExactInches {
    const spelling = text.trim();
    if (!/^[0-9]{1,20}(?:\.[0-9]{1,12}|\/[0-9]{1,20})?$/.test(spelling))
        throw Error(`Use nonnegative ${unit}, such as 1.5 or 3/2.`);
    const [whole, fraction] = spelling.split('.');
    const parts = spelling.split('/');
    let numerator = BigInt(fraction === undefined ? parts[0] : whole + fraction);
    let denominator =
        (fraction === undefined ? BigInt(parts[1] ?? '1') : 10n ** BigInt(fraction.length)) * scale;
    if (!denominator) throw Error('A length denominator must be positive.');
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
        throw Error('Exact length exceeds the native range.');
    return { numerator: String(numerator), denominator: String(denominator) };
}
// Read-only panel evidence. Source, operation admission and publication adoption
// stay with the session owner. Queries never acknowledge an explicit action.
/** A page producer's name for display: its id, or for one written without an id (LANGUAGE_12 §3,
 * `@paginateN`, `@pageN`) Paginate N, or the page's number in page order. */
export function producerName(graph: PublishingState, id: string) {
    const flow = /^@paginate([1-9][0-9]{0,5})$/.exec(id);
    if (flow) return `Paginate ${flow[1]}`;
    if (/^@page[1-9][0-9]{0,5}$/.test(id)) {
        const index = graph.pages.findIndex((page) => page.id === id);
        return index < 0 ? 'Page' : `Page ${index + 1}`;
    }
    return id;
}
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

/** A box's paint choices (LANGUAGE_12 §5): none, the built-in colours, the document's colours and,
 * for a fill or a whole stroke, its gradients; a paint written otherwise than by a name shows as
 * written. */
function paintChoices(
    select: HTMLSelectElement,
    graph: PublishingState | null,
    paint: BoxPaint | undefined,
    gradients: boolean,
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
    for (const v of graph?.values ?? [])
        if (colorOf(v.spelled) || (gradients && paintOf(v.spelled))) option(v.id);
    select.value =
        !paint || paint.kind === 'none'
            ? 'none'
            : paint.kind === 'written'
              ? ''
              : (paint.name ?? graph?.values[paint.value ?? -1]?.id ?? '');
}

export function createPublishing(
    ports: Pick<
        EditorPorts,
        | 'upToDate'
        | 'current'
        | 'busy'
        | 'querying'
        | 'pending'
        | 'disconnected'
        | 'sourceComposition'
        | 'continuation'
        | 'frame'
        | 'queryPublishing'
        | 'queryOutline'
        | 'querySourceAt'
        | 'queryExplanation'
        | 'selectionKey'
        | 'mode'
        | 'activePane'
        | 'view'
        | 'queryProof'
        | 'bytes'
        | 'download'
        | 'selectStory'
        | 'changePublishing'
        | 'supplyLibrary'
        | 'queryTypography'
        | 'problemName'
    >,
): Pick<EditorPorts, 'refreshPublishing'> {
    const paragraphControls = createParagraphControls(ports);
    const layers = createLayersPanel({
        graph: () => graph,
        page: () => selectedPage,
        selectedObject: () => selectedObject,
        selectObject(id) {
            selectedObject = id;
            if (graph?.images.some((image) => objectKey(image) === id)) {
                imageChoice.value = id;
                imageValues();
            }
        },
        change: (change) => workspaceChange(change),
        reveal(start, length) {
            ports.mode('split');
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
    });
    const outlinePanel = createOutlinePanel(ports);
    const panel = $('publishing-panel'),
        toggle = $('publishing-toggle'),
        choice = $<HTMLSelectElement>('publishing-story'),
        submit = $<HTMLButtonElement>('publishing-select'),
        composer = $<HTMLSelectElement>('publishing-composer'),
        style = $<HTMLSelectElement>('publishing-style'),
        declaration = $<HTMLSelectElement>('publishing-declaration'),
        declarationField = $<HTMLSelectElement>('publishing-declaration-field'),
        applyStyle = $<HTMLButtonElement>('publishing-style-apply'),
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
        afterChoice = $<HTMLSelectElement>('publishing-after'),
        flowChoice = $<HTMLSelectElement>('publishing-flow-choice'),
        flowField = $<HTMLSelectElement>('publishing-flow-field');
    let documentId: string | null = null,
        key = '',
        readPublication = '',
        attempt = 0,
        reading = false;
    let graph: PublishingState | null = null;
    let frameMode = false;
    let tool: CanvasTool = 'select';
    let selectedObject = '';
    // An id-less image a wrapping crop or fit moves from `#N` to `#N+1` (followWrap).
    let follow: { from: string; to: string; digest: string } | null = null,
        imageFollow = '';
    let selectedShape = '';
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
    const text = (id: string, value: string) => {
        if ($(id).textContent !== value) $(id).textContent = value;
        // The modal Styles dialog shows the same action outcome it would otherwise hide.
        if (id === 'publishing-action-error') text('styles-action-error', value);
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
    const idle = () =>
        !ports.busy &&
        !ports.querying &&
        !ports.pending.length &&
        !ports.disconnected &&
        !ports.sourceComposition;
    // Every document is a publication: its tools open by default once per
    // document. Applied on change only, so View toggles remain the person's choice.
    let shownFor = '';
    function workflowPanels() {
        const key = ports.current?.document ?? '';
        if (!ports.current || key === shownFor) return;
        shownFor = key;
        // Narrow layouts keep these as closed drawers so the canvas stays clear.
        panel.hidden = false;
        panel.dataset.open = 'false';
        toggle.setAttribute('aria-expanded', 'true');
        const pages = $('pages-panel');
        pages.hidden = false;
        pages.dataset.open = 'false';
    }
    function sync() {
        workflowPanels();
        if (documentId !== (ports.current?.document ?? null)) {
            documentId = ports.current?.document ?? null;
            key = '';
            graph = null;
            displayedSelection = null;
            frameMode = false;
            tool = 'select';
            selectedObject = selectedPage = threadAfter = workspaceKey = '';
            layers.reset();
            placing = null;
            attempt++;
            choice.replaceChildren();
            declaration.replaceChildren();
            pageOrder.replaceChildren();
            decorationOwner.replaceChildren();
            decorationArtwork.replaceChildren();
            imageChoice.replaceChildren();
            imagePage.replaceChildren();
            input('image-file').value = '';
            graphicChoice.replaceChildren();
            graphicPage.replaceChildren();
            flowChoice.replaceChildren();
            flowField.value = 'width';
            declarationField.value = 'leading';
            $<HTMLInputElement>('publishing-declaration-length').value = '18';
            $<HTMLSelectElement>('publishing-declaration-composer').value = 'paragraph';
            $<HTMLSelectElement>('publishing-declaration-break').value = 'none';
            $<HTMLSelectElement>('publishing-declaration-alignment').value = 'start';
            $<HTMLInputElement>('publishing-declaration-text').value = '';
            $<HTMLInputElement>('publishing-declaration-boolean').checked = false;
            $<HTMLInputElement>('publishing-declaration-number').value = '0';
            text('publishing-action-error', '');
            text('publishing-query-error', '');
            text('publishing-canvas-error', '');
            proofAttempt++;
            proofKey = '';
            text('publishing-proof-error', '');
            text('publishing-proof-result', '');
            $('publishing-preflight-stories').replaceChildren();
        }
        const available = idle() && key === sourceKey() && graph?.outcome === 0;
        const hasStory = available && !!graph?.stories.length;
        choice.disabled = composer.disabled = style.disabled = applyStyle.disabled = !hasStory;
        for (const id of ['publishing-style-selection', 'publishing-style-paragraph'])
            $<HTMLButtonElement>(id).disabled = !hasStory || !ports.upToDate();
        $<HTMLButtonElement>('publishing-style-element').disabled = !available;
        $<HTMLFieldSetElement>('publishing-declaration-controls').disabled =
            !available || !graph?.styles.length;
        $<HTMLFieldSetElement>('publishing-page-controls').disabled = !available;
        const units = graph?.outcome === 0 ? pageUnits(graph) : [];
        const pageIndex = units.findIndex((unit) => unit.id === pageOrder.value);
        $<HTMLButtonElement>('publishing-page-earlier').disabled = !available || pageIndex <= 0;
        $<HTMLButtonElement>('publishing-page-later').disabled =
            !available || pageIndex < 0 || pageIndex + 1 >= units.length;
        $<HTMLFieldSetElement>('publishing-flow-controls').disabled =
            !available || !graph?.flows.length;
        text('publishing-flow', flowText());
        declarationStatus();
        styleBoxValues();
        submit.disabled = !hasStory || !ports.current?.authorized;
        $<HTMLButtonElement>('publishing-canvas').disabled =
            !available || !ports.current?.authorized;
        $<HTMLFieldSetElement>('publishing-image-controls').disabled = !available;
        $<HTMLButtonElement>('publishing-image-apply').disabled = $<HTMLButtonElement>(
            'publishing-image-delete',
        ).disabled = !available || !imageChoice.value;
        $<HTMLFieldSetElement>('publishing-graphic-controls').disabled = !available;
        $<HTMLButtonElement>('publishing-graphic-apply').disabled = $<HTMLButtonElement>(
            'publishing-graphic-delete',
        ).disabled = !available || !graphicChoice.value;
        $<HTMLFieldSetElement>('publishing-decorations-controls').disabled = !available;
        const decorations = decorationsOf(graph, decorationOwner.value);
        $<HTMLButtonElement>('publishing-decorations-add').disabled =
            !available || !decorations || !decorationArtwork.value;
        $<HTMLButtonElement>('publishing-decorations-remove').disabled =
            !available || !decorations?.length;
        $<HTMLButtonElement>('publishing-decorations-detach').disabled =
            !available ||
            !decorations?.includes(decorationArtwork.value) ||
            !graph?.pages.some((page) => page.id === decorationOwner.value && page.flow === null);
        $<HTMLButtonElement>('publishing-decorations-head').disabled = $<HTMLButtonElement>(
            'publishing-decorations-count',
        ).disabled = !available || !decorationFrame.value;
        $<HTMLFieldSetElement>('publishing-frame-controls').disabled = !hasStory;
        const hasFrame =
            available && !!graph?.frames.some((frame) => frame.id === frameChoice.value);
        $<HTMLButtonElement>('publishing-frame-apply').disabled = !hasFrame;
        $<HTMLButtonElement>('publishing-frame-delete').disabled = !hasFrame;
        $<HTMLButtonElement>('publishing-fit').disabled = !hasFrame;
        $<HTMLButtonElement>('publishing-extend').disabled = !hasFrame;
        const full =
            ports.current?.compositionView === 'Publication' && !ports.current?.selectedStory;
        const proofCurrent = `${sourceKey()}:${ports.current?.artifact?.publication ?? ''}`;
        if (proofKey && proofKey !== proofCurrent) {
            proofKey = '';
            text('publishing-proof-result', 'Publication changed; run preflight again.');
            $('publishing-preflight-stories').replaceChildren();
        }
        $<HTMLFieldSetElement>('publishing-proof-controls').disabled =
            !available || !full || !ports.current?.authorized || !ports.upToDate() || proofBusy;
        $('publishing-tools').hidden = !full;
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            $<HTMLButtonElement>('tool-' + name).disabled =
                !available || !full || !ports.upToDate() || pendingInput();
        $('publishing-frame-tool').setAttribute(
            'aria-pressed',
            String(frameMode && tool === 'select'),
        );
        $('publishing-text-tool').setAttribute('aria-pressed', String(!frameMode));
        syncTextRefusals();
        canvas.sync(canvasContext(), !!graph && key !== '' && !!ports.current?.authorized, {
            tool,
            guidesOnly: !frameMode,
        });
        capacity();
        workspace();
    }
    const declarable: readonly CompositionField[] = [
        'align',
        'hyphenate',
        'word-spacing.min',
        'word-spacing.desired',
        'word-spacing.max',
        'letter-spacing.min',
        'letter-spacing.desired',
        'letter-spacing.max',
        'glyph-scaling.min',
        'glyph-scaling.max',
        'protrusion',
    ];
    const compositionField = (field: string): CompositionField | null => {
        const name = field.startsWith('composition-') ? field.slice(12) : '';
        return declarable.find((f) => f === name) ?? null;
    };
    const compositionToggle = (field: CompositionField | null) =>
        field === 'hyphenate' || field === 'protrusion';
    function declarationStatus() {
        const field = [
            'leading',
            'space-before',
            'space-after',
            'composer',
            'break-before',
            'keep-with-next',
            'orphans',
            'widows',
            'start-indent',
            'tab-size',
            'tab-stops',
            'drop-cap',
            'drop-cap-letters',
            'drop-cap-style',
            'first-indent',
            'end-indent',
            'split',
            'split-gutter',
            'span',
            'first-line-style',
            'baseline-grid-align',
        ].indexOf(declarationField.value);
        // Indents (LANGUAGE_12 §4) and a split's gutter are lengths, the first-line indent signed.
        const indent = field === 8 || field === 14 || field === 15 || field === 17;
        const style =
            key === sourceKey()
                ? graph?.styles.find((item) => item.id === declaration.value)
                : null;
        const paragraph = style?.paragraph;
        $('publishing-declaration-length-label').hidden =
            (field >= 3 && !indent) || (field < 0 && declarationField.value !== 'font-size');
        // OpenType properties and tracking are typed as their spelling, `small`, `[1, 3]`, `0.05em`.
        // A span is typed as `all` or its columns.
        $('publishing-declaration-text-label').hidden = ![
            'font-family',
            'language',
            'color',
            'span',
            ...textFields.slice(textFields.indexOf('caps')),
        ].includes(declarationField.value);
        const composition = compositionField(declarationField.value);
        $('publishing-declaration-boolean-label').hidden =
            ![
                'font-weight',
                'italic',
                'underline',
                'overline',
                'keep-with-next',
                'baseline-grid-align',
            ].includes(declarationField.value) && !compositionToggle(composition);
        $('publishing-declaration-number-label').hidden =
            (field < 6 || indent || field === 18 || field === 19 || field === 20) &&
            (!composition || composition === 'align' || compositionToggle(composition));
        $('publishing-declaration-alignment-label').hidden = composition !== 'align';
        $('publishing-declaration-composition-help').hidden = !composition;
        $('publishing-declaration-composer-label').hidden = field !== 3;
        $('publishing-declaration-break-label').hidden = field !== 4;
        // A side break needs pages with sides (LANGUAGE_12 §4 rule 7): only with a binding.
        const sided = !!graph?.pages.some((page) => page.side !== null);
        for (const option of Array.from(
            $<HTMLSelectElement>('publishing-declaration-break').options ?? [],
        ))
            if (option.value === 'left' || option.value === 'right') option.disabled = !sided;
        // A first line's style (LANGUAGE_12 §4): one of the declared styles.
        $('publishing-declaration-first-line-label').hidden = field !== 19;
        const value = paragraph?.lengths[field];
        text(
            'publishing-declaration-current',
            field < 0 && style
                ? 'Set this local property, or restore inheritance.'
                : !paragraph
                  ? 'Current declaration unavailable.'
                  : !(paragraph.specified & (1 << field))
                    ? 'Current value is inherited.'
                    : field === 11
                      ? 'Declared drop cap: its lines are written in Source (drop-cap:).'
                      : field === 16
                        ? 'Declared split: its lanes are written in Source (split:).'
                        : field === 18
                          ? 'Declared span: its columns are written in Source (span:).'
                          : field === 19
                            ? 'Declared first line style: its name is written in Source (first-line-style:).'
                            : field === 20
                              ? 'Declared baseline grid alignment: it is written in Source (baseline-grid-align:).'
                              : indent
                                ? `Declared ${declarationField.value}: its length is written in Source.`
                                : field >= 6
                                  ? `Declared ${declarationField.value}: ${field === 6 ? paragraph.orphans : paragraph.widows} lines (0 or 1 is unrestricted).`
                                  : field === 5
                                    ? `Declared keep with next: ${paragraph.keepWithNext ? 'yes' : 'no'}.`
                                    : field === 4
                                      ? `Declared break before: ${paragraph.breakBefore}.`
                                      : field === 3
                                        ? `Declared composer: ${paragraph.composer}.`
                                        : value
                                          ? `Declared length: ${BigInt(value.numerator) * 72n}/${value.denominator} points.`
                                          : 'Current declaration unavailable.',
        );
    }
    declaration.addEventListener('change', declarationStatus);
    declarationField.addEventListener('change', declarationStatus);
    // The chosen style's paragraph box (LANGUAGE_12 §6): each control writes one of its options,
    // one Undo step. What it already sets shows as written in Source; a library's style is edited
    // in its own source.
    const styleBoxPaints = [
        ['publishing-style-box-fill', 'fill', undefined, 'fill'],
        ['publishing-style-box-stroke', 'stroke', undefined, 'stroke'],
        ['publishing-style-box-rule-top', 'edge-paint', 'top', 'stroke'],
        ['publishing-style-box-rule-bottom', 'edge-paint', 'bottom', 'stroke'],
    ] as const;
    const styleBoxLengths = [
        ['style-box-stroke-width', 'stroke-width', undefined],
        ['style-box-rule-top-width', 'edge-width', 'top'],
        ['style-box-rule-bottom-width', 'edge-width', 'bottom'],
        ['style-box-corner', 'corner', undefined],
        ['style-box-inset', 'inset', undefined],
        ['style-box-width-length', 'box-width', undefined],
    ] as const;
    const styleBoxWidth = $<HTMLSelectElement>('publishing-style-box-width');
    const styleBoxInput = (key: string) => $<HTMLInputElement>(`publishing-${key}`);
    function styleBoxValues() {
        const style =
            key === sourceKey()
                ? graph?.styles.find((item) => item.id === declaration.value)
                : null;
        const sets: readonly string[] = style?.box ?? [];
        for (const [id, , , property] of styleBoxPaints)
            paintChoices(
                $<HTMLSelectElement>(id),
                graph,
                sets.includes(property) ? { kind: 'written' } : undefined,
                property === 'fill',
            );
        const editable = !!style && !style.id.includes('.');
        for (const [id] of styleBoxPaints) $<HTMLSelectElement>(id).disabled = !editable;
        for (const [id] of styleBoxLengths) styleBoxInput(id).disabled = !editable;
        styleBoxWidth.disabled = !editable;
        writeField(styleBoxWidth, style?.id ?? '', '');
        text(
            'publishing-style-box-current',
            !style
                ? ''
                : !editable
                  ? "A library's style is edited in its own source."
                  : sets.length
                    ? `This style's box sets ${sets.join(', ')}.`
                    : 'This style draws no box.',
        );
    }
    declaration.addEventListener('change', styleBoxValues);
    for (const [id, field, edge] of styleBoxPaints) {
        const control = $<HTMLSelectElement>(id);
        control.addEventListener('change', () => {
            if (control.value) boxEdit(declaration.value, field, control.value, edge, true);
        });
    }
    for (const [id, field, edge] of styleBoxLengths) {
        const control = styleBoxInput(id);
        control.addEventListener('keydown', (event) => {
            if ((event as KeyboardEvent).key !== 'Enter') return;
            event.preventDefault();
            control.dispatchEvent(new Event('change'));
        });
        control.addEventListener('change', () =>
            boxEdit(
                declaration.value,
                field,
                control.value.trim(),
                edge,
                true,
                field === 'corner' ? cornerOf('style') : undefined,
            ),
        );
    }
    styleBoxWidth.addEventListener('change', () => {
        if (!styleBoxWidth.value) return;
        boxEdit(
            declaration.value,
            'box-width',
            styleBoxWidth.value === 'length'
                ? styleBoxInput('style-box-width-length').value.trim()
                : styleBoxWidth.value,
            undefined,
            true,
        );
    });
    function capacity() {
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
        const signature = JSON.stringify([sourceKey(), idle(), reports]);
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
                : `${reports.filter((r) => r.overset === true).length} overset · ${reports.filter((r) => r.unplaced).length} unplaced` +
                      (reports.some((r) => r.overset === null)
                          ? ' · composition incomplete or unavailable'
                          : ' · current native composition'),
        );
        const captured = sourceKey();
        for (const report of reports) {
            const li = document.createElement('li');
            const label = document.createElement('span');
            label.textContent = `${report.id}: ${report.unplaced ? 'unplaced; story retained' : report.overset === true ? 'overset; add or enlarge threaded frames' : report.overset === false ? 'fits current frames' : 'composition unavailable'}. `;
            if (report.readonly) {
                label.textContent = `${report.id}: ${report.overset === true ? 'overset; enlarge its text in the artwork' : report.overset === false ? 'fits current frame' : 'composition unavailable'} · read-only repeated text.`;
                li.append(label);
                list.append(li);
                continue;
            }
            const select = document.createElement('button');
            select.type = 'button';
            select.textContent = `Select ${report.id} controls`;
            select.disabled = !idle();
            select.addEventListener('click', () => {
                if (captured !== sourceKey() || !idle() || pendingInput()) {
                    text(
                        'publishing-action-error',
                        'Source changed or input is pending; refresh before selecting story controls.',
                    );
                    return;
                }
                choice.value = report.id;
                frameChoices();
                composer.value =
                    graph?.stories.find((story) => story.id === report.id)?.composer ?? 'paragraph';
                choice.focus();
            });
            li.append(label, select);
            list.append(li);
        }
    }
    const input = (key: string) => $<HTMLInputElement>(`publishing-${key}`);
    // The edge each inspector's edge controls show and change, chosen by its Edge control.
    const chosenEdge: Record<'frame' | 'graphic', BoxEdge> = { frame: 'top', graphic: 'top' };
    // Which corner each Corner field shows and writes (protocol 126): all four, or one.
    const CORNERS: readonly BoxCorner[] = ['top-left', 'top-right', 'bottom-right', 'bottom-left'];
    const chosenCorner: Record<'frame' | 'graphic' | 'style', BoxCorner | 'all'> = {
        frame: 'all',
        graphic: 'all',
        style: 'all',
    };
    const shownCorner: Record<'frame' | 'graphic', [string, BoxValues | undefined]> = {
        frame: ['', undefined],
        graphic: ['', undefined],
    };
    const cornerOf = (panel: 'frame' | 'graphic' | 'style') => {
        const which = chosenCorner[panel];
        return which === 'all' ? undefined : which;
    };
    const shownBox: Record<'frame' | 'graphic', Parameters<typeof edgeValues>> = {
        frame: ['frame', false, undefined, { painted: false, width: null, named: false }],
        graphic: ['graphic', false, undefined, { painted: false, width: null, named: false }],
    };
    // A PDF/X-4 reason or warning in the export dialog: its name, and Show in source where it
    // has a place (LIVE_PUBLISHING "PDF/X-4").
    const pdfxRow = (
        reason: { code: number; from: number | null; to: number | null },
        detail: string,
    ) => {
        const row = document.createElement('li');
        row.dataset.code = String(reason.code);
        row.textContent = `${ports.problemName({ code: reason.code, from: reason.from ?? 0, to: reason.to ?? 0 })}${detail}. `;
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
                    text(
                        'publishing-proof-error',
                        'Source changed since this export; export again.',
                    );
                    return;
                }
                ports.mode('split');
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
    async function proof(request: ProofRequest) {
        const current = ports.current,
            captured = sourceKey(),
            activeGraph = graph;
        if (proofBusy) return;
        const mine = ++proofAttempt;
        text('publishing-proof-error', '');
        const publication = current?.artifact?.publication;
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
                throw Error(
                    'Wait for current source and publication, and finish pending input first.',
                );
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
                throw Error('Publication or input changed; no output downloaded.');
            proofKey = `${captured}:${publication}`;
            const list = $('publishing-preflight-stories');
            if (request.kind === 'preflight') {
                const report = result.preflight!;
                if (
                    report.pages !== activeGraph.pages.length ||
                    report.flags.length !==
                        activeGraph.stories.length + activeGraph.instances.length
                )
                    throw Error('Preflight does not match current source declarations.');
                list.replaceChildren();
                text(
                    'publishing-proof-result',
                    report.pages
                        ? `${report.pages} pages · ${report.blocked} blocking stories · current native preflight.`
                        : `No pages: this document places nothing, so PDF and SVG have nothing to hold · ${report.blocked} blocking stories.`,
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
                            text(
                                'publishing-proof-error',
                                'Preflight is no longer current; refresh before navigating.',
                            );
                            return;
                        }
                        if (story) {
                            choice.value = story.id;
                            frameChoices();
                            composer.value = story.composer;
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
            } else if (request.kind === 'pdfx' && result.pdfxRefusal?.length) {
                // What PDF/X-4 cannot take, each reason with its place (LIVE_PUBLISHING "PDF/X-4").
                list.replaceChildren();
                text(
                    'publishing-proof-result',
                    `PDF/X-4 refused: ${result.pdfxRefusal.length} ${result.pdfxRefusal.length === 1 ? 'reason' : 'reasons'}; no output downloaded.`,
                );
                for (const reason of result.pdfxRefusal) list.append(pdfxRow(reason, ''));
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
                ports.download(
                    bytes,
                    request.kind === 'svg'
                        ? `${stem}-${request.page + 1}.svg`
                        : request.kind === 'pdfx'
                          ? `${stem}-x4.pdf`
                          : `${stem}.pdf`,
                );
                list.replaceChildren();
                // What PDF/X-4 wrote with a warning, which never refuses: each with its place.
                const warned = (request.kind === 'pdfx' && result.pdfxWarnings) || [];
                for (const warning of warned)
                    list.append(pdfxRow(warning, ` (ICC version ${warning.version})`));
                text(
                    'publishing-proof-result',
                    `${request.kind === 'pdfx' ? 'PDF/X-4' : `${request.kind.toUpperCase()} proof`} download requested for revision ${current.revision}, publication ${publication}${warned.length ? ` with ${warned.length} ${warned.length === 1 ? 'warning' : 'warnings'}` : ''}. Durable storage is not confirmed.`,
                );
            }
        } catch (error) {
            if (mine === proofAttempt && captured === sourceKey())
                text('publishing-proof-error', String(error));
        } finally {
            proofBusy = false;
            sync();
        }
    }
    // The document's identity (LANGUAGE_12 §7), shown from the graph and written into \document.
    const identityFields = ['title', 'author', 'description', 'keywords'] as const;
    const identityInput = (field: (typeof identityFields)[number]) =>
        document.getElementById(`document-${field}`) as HTMLInputElement;
    // The baseline grid (LANGUAGE_12 §4) in exact points, `12` or `12.5`; empty without one.
    const gridPoints = (value: ExactInches | undefined) => {
        if (!value || value.numerator === '0') return '';
        const n = BigInt(value.numerator) * 72n,
            d = BigInt(value.denominator);
        if (n % d === 0n) return String(n / d);
        for (let places = 1n, scale = 10n; places <= 6n; ++places, scale *= 10n)
            if ((n * scale) % d === 0n) {
                const whole = (n * scale) / d;
                return `${whole / scale}.${String(whole % scale).padStart(Number(places), '0')}`;
            }
        return `${n}/${d}`;
    };
    const gridFields = [
        ['baseline-grid', 'increment'],
        ['baseline-grid-start', 'start'],
    ] as const;
    // A form's Apply ends its drafts: the next render writes what the publication then holds.
    document.addEventListener(
        'submit',
        (event) => {
            if (event.target instanceof HTMLFormElement) clearDrafts(formFields(event.target));
        },
        true,
    );
    function gridValues() {
        for (const [field, part] of gridFields)
            writeField(
                $<HTMLInputElement>(field),
                'document',
                gridPoints(graph?.baselineGrid?.[part]),
            );
    }
    // View → Baseline grid lines: screen-only, redrawn with every publication while checked.
    const gridLines = $<HTMLInputElement>('view-baseline-grid');
    gridLines.addEventListener('change', () => sync());
    $('baseline-grid-form').addEventListener('submit', (event) => {
        event.preventDefault();
        text('baseline-grid-error', '');
        const changes = gridFields
            .map(([field, part]) => [field, $<HTMLInputElement>(field).value.trim(), part] as const)
            .filter(([, value, part]) => value !== gridPoints(graph?.baselineGrid?.[part]));
        void (async () => {
            for (const [field, value] of changes) {
                if (!/^\d+(?:\.\d{1,6})?$/.test(value))
                    throw Error('Enter points, to six decimals.');
                const live = ports.current!;
                await ports.changePublishing(
                    { kind: 'document-identity', field, value },
                    live.document,
                    live.revision,
                );
            }
        })().catch(() =>
            text(
                'baseline-grid-error',
                'Baseline grid refused: the grid is a positive number of points and its start zero or more, to six decimals. Source is unchanged.',
            ),
        );
    });
    function identityValues() {
        gridValues();
        const identity = graph?.identity;
        for (const field of identityFields)
            writeField(identityInput(field), 'document', identity?.[field] ?? '');
        text('document-cmyk-profile', identity?.cmykProfile || 'Device CMYK');
    }
    // The CMYK profile (LANGUAGE_12 §5): its file is supplied as the project's `profiles/NAME`,
    // then \document(cmyk-profile:) names it, one Undo step; the PDF embeds it.
    const profileFile = $<HTMLInputElement>('document-cmyk-profile-file');
    $('document-cmyk-profile-choose').addEventListener('click', () => profileFile.click());
    profileFile.addEventListener('change', () => {
        const file = profileFile.files?.[0];
        profileFile.value = '';
        const live = ports.current;
        if (!file || !live) return;
        const name = file.name.replace(/[^A-Za-z0-9._-]/g, '-');
        const path = `profiles/${name}`;
        text('document-identity-error', '');
        void (async () => {
            if (!/\.(?:icc|icm)$/i.test(name)) throw Error('A CMYK profile ends in .icc or .icm.');
            const bytes = new Uint8Array(await file.arrayBuffer());
            let binary = '';
            for (const byte of bytes) binary += String.fromCharCode(byte);
            await ports.supplyLibrary(path, btoa(binary));
            const current = ports.current!;
            await ports.changePublishing(
                { kind: 'document-identity', field: 'cmyk-profile', value: path },
                current.document,
                current.revision,
            );
            text('document-cmyk-profile', path);
        })().catch((error) =>
            text(
                'document-identity-error',
                `Colour profile refused: ${String(error)}. A CMYK profile is an ICC file of colour space CMYK. Source is unchanged.`,
            ),
        );
    });
    $('document-identity-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const identity = graph?.identity;
        const changes = identityFields
            .map((field) => [field, identityInput(field).value] as const)
            .filter(([field, value]) => value !== (identity?.[field] ?? ''));
        text('document-identity-error', '');
        void (async () => {
            // One field per Undo step; each write is its own checked source edit.
            for (const [field, value] of changes) {
                const live = ports.current!;
                await ports.changePublishing(
                    { kind: 'document-identity', field, value },
                    live.document,
                    live.revision,
                );
            }
        })().catch((error: Error) =>
            text(
                'document-identity-error',
                // A book's settings in another file (LANGUAGE_12 §7): say so rather than blame the value.
                /In a book/.test(error.message)
                    ? error.message
                    : 'Document identity refused: a value is at most 256 characters of text without control characters. Source is unchanged.',
            ),
        );
    });
    $('export-open').addEventListener('click', () => identityValues());
    // Page numbering (LANGUAGE_12 §7) of the chosen page's producer: its own \page, or the
    // paginate a generated page comes from.
    const numberingStyle = $<HTMLSelectElement>('page-numbering-style'),
        numberingFormat = $<HTMLInputElement>('page-numbering-format'),
        numberingStart = $<HTMLInputElement>('page-numbering-start');
    function numberingOwner() {
        const page = graph?.pages.find((p) => p.id === selectedPage);
        if (!page) return null;
        return { page, owner: page.flow === null ? page.id : graph!.flows[page.flow].id };
    }
    function numberingValues() {
        const chosen = numberingOwner();
        ($('page-numbering-controls') as HTMLFieldSetElement).disabled = !chosen;
        text('page-numbering-owner', chosen ? `of ${producerName(graph!, chosen.owner)}` : '');
        const written = chosen?.page.numbering ?? null;
        const format = written?.includes('{') ?? false;
        const owner = chosen?.owner ?? '';
        writeField(numberingStyle, owner, format ? 'format' : (written ?? ''));
        writeField(numberingFormat, owner, format ? written! : '');
        $('page-numbering-format-label').hidden = numberingStyle.value !== 'format';
        writeField(numberingStart, owner, chosen?.page.start ? String(chosen.page.start) : '');
    }
    numberingStyle.addEventListener('change', () => {
        $('page-numbering-format-label').hidden = numberingStyle.value !== 'format';
    });
    $('page-numbering-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const chosen = numberingOwner();
        if (!chosen) return;
        const style =
            numberingStyle.value === 'format' ? numberingFormat.value : numberingStyle.value;
        const changes: ['numbering' | 'start', string][] = [];
        if (style && style !== (chosen.page.numbering ?? '')) changes.push(['numbering', style]);
        const start = numberingStart.value.trim();
        if (start && start !== String(chosen.page.start ?? '')) changes.push(['start', start]);
        text('page-numbering-error', '');
        void (async () => {
            // One setting per Undo step; each write is its own checked source edit.
            for (const [field, value] of changes) {
                const live = ports.current!;
                await ports.changePublishing(
                    { kind: 'page-numbering', owner: chosen.owner, field, value },
                    live.document,
                    live.revision,
                );
            }
        })().catch((error: Error) =>
            text(
                'page-numbering-error',
                // Another file's paginate or page in a book (LANGUAGE_12 §7): say so.
                /In a book/.test(error.message)
                    ? error.message
                    : 'Page numbering refused: a format has text only before {n} (or {n:i}, {n:I}, {n:a}, {n:A}, {n:*}), and Start at is a whole number from 1. Source is unchanged.',
            ),
        );
    });
    $('publishing-preflight').addEventListener('click', () => void proof({ kind: 'preflight' }));
    $('publishing-proof-pdf').addEventListener('click', () => void proof({ kind: 'pdf' }));
    // PDF/X-4 for a press, dated now (LIVE_PUBLISHING "PDF/X-4"): a tool setting, not source.
    $('publishing-proof-pdfx').addEventListener(
        'click',
        () => void proof({ kind: 'pdfx', time: Math.floor(Date.now() / 1000) }),
    );
    $('publishing-proof-svg').addEventListener('click', () => {
        void proof({ kind: 'svg', page: Number(input('proof-page').value) - 1 });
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
            return flow.unplaced
                ? `${flow.unplaced} unplaced ${flow.unplaced === 1 ? 'story' : 'stories'}: the text is kept but has no page. Add a paginate or a frame; export is blocked until then.`
                : '';
        const failed =
            flow.failed === null ? '' : ` on paginate ${graph?.flows[flow.failed]?.id ?? ''}`;
        if (flow.outcome === 'search')
            return `Continuation stopped${failed}: composing the story exceeded the paragraph search allowance (a very long paragraph, or regions of differing measure). Split long paragraphs or use equal measures. Source and Save remain available; no text is dropped.`;
        return flow.outcome === 'unplaceable'
            ? `Continuation stopped${failed}: a line does not fit the text area of its pages. The rest of the story is overset; no text is dropped.`
            : `Continuation stopped${failed} at the most pages a page number can count. The rest of the story is overset; no text is dropped.`;
    }
    function flowValues() {
        const flow = graph?.flows.find((item) => item.id === flowChoice.value);
        const field = FLOW_FIELDS.indexOf(flowField.value as FlowField);
        const paper = flowField.value === 'paper',
            slug = flowField.value === 'slug',
            size = flowField.value === 'size';
        $('publishing-flow-length-label').hidden = paper || size || (field >= 7 && field <= 8);
        $('publishing-flow-size-label').hidden = !size;
        $('publishing-flow-columns-label').hidden = field !== 7;
        $('publishing-flow-balance-label').hidden = field !== 8;
        $('publishing-flow-paper-label').hidden = !paper;
        writeField(input('flow-paper'), 'paper', graph?.paper?.name ?? '');
        if (!flow || !graph) {
            text(
                'publishing-flow-current',
                'No flows. Choose “Continue on generated pages” to add one.',
            );
            return;
        }
        if (field >= 0 && field < 7)
            writeField(input('flow-length'), `${flow.id}:${field}`, exactText(flow.lengths[field]));
        if (field >= 9 && field <= 12)
            writeField(
                input('flow-length'),
                `${flow.id}:${field}`,
                exactText(flow.bleed[field - 9]!),
            );
        const page = flow.firstPage === null ? undefined : graph.pages[flow.firstPage];
        if (slug) writeField(input('flow-length'), 'slug', page ? exactText(page.slug[0]!) : '0');
        writeField(input('flow-columns'), flow.id, String(flow.columns));
        writeChecked(input('flow-balance'), flow.id, flow.columnBalance);
        // The named paper whose exact size the pages have, else none (LANGUAGE_12 §7).
        writeField(
            $<HTMLSelectElement>('publishing-flow-size'),
            flow.id,
            String(paperIndex(flow.lengths[0]!, flow.lengths[1]!)),
        );
        const [width, height, top, right, bottom, left, gutter] = flow.lengths.map(exactText);
        text(
            'publishing-flow-current',
            `${width} × ${height} in; margins ${top}, ${right}, ${bottom}, ${left} in; ` +
                `${flow.columns} column${flow.columns === 1 ? '' : 's'}${flow.columnBalance ? ' balanced on the last page' : ''}, gutter ${gutter} in. ` +
                `${flow.occurrences} generated page${flow.occurrences === 1 ? '' : 's'}, continues ${graph.stories[flow.story].id}. ` +
                `Bleed ${flow.bleed.map(exactText).join(', ')} in` +
                (page ? `; slug ${page.slug.map(exactText).join(', ')} in` : '') +
                `; paper ${graph.paper ? graph.paper.name || '#' + graph.paper.rgb.toString(16).padStart(6, '0') : 'white'}.`,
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
            ? `Fits its text, growing ${frame.grow} from Y: derived each time it composes`
            : '';
        writeField(input('columns'), owner, String(frame?.columns ?? 1));
        writeChecked(input('column-balance'), owner, frame?.columnBalance ?? false);
        if (frame && graph) pageChoice.value = graph.pages[frame.page].id;
        afterChoice.value = frame?.id ?? '';
        frameBoxValues(frame && frame.node !== null ? graph?.nodes[frame.node]?.box : undefined);
        frameShapeValues(frame);
    }
    // A frame's shape (LANGUAGE_12 §5): a rectangle by its box, an ellipse of its box, or a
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
            // Text on a path (T1): one line along a declared outline.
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
    // A path frame's side (T1): top, or bottom reading the path backwards; one Undo step.
    const pathSide = $<HTMLSelectElement>('publishing-frame-path-side');
    pathSide.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-side', pathSide.value),
    );
    // Which line of its text stands on the path (T2b): baseline (the default), center, ascender
    // or descender; one Undo step.
    const pathAlign = $<HTMLSelectElement>('publishing-frame-path-align');
    pathAlign.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-align', pathAlign.value),
    );
    // How each letter stands at its place (T2c): rainbow (the default), skew, ribbon, stair or
    // gravity; one Undo step.
    const pathEffect = $<HTMLSelectElement>('publishing-frame-path-effect');
    pathEffect.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'path-effect', pathEffect.value),
    );
    // Where the frame's composed text stands in its box (LANGUAGE_12 §5): top (the default),
    // center, bottom or justify; one Undo step.
    const verticalAlign = $<HTMLSelectElement>('publishing-frame-vertical-align');
    verticalAlign.addEventListener('change', () =>
        boxEdit(frameChoice.value, 'vertical-align', verticalAlign.value),
    );
    // Where each column's first baseline stands (LANGUAGE_12 §5): ascent (the default), the cap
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
    // A frame's own paint and corners (LANGUAGE_12 §5): each control writes one option of the
    // chosen frame, one Undo step. A stroke written as a line's name is edited at its \let.
    function frameBoxValues(box: BoxValues | undefined) {
        const fill = $<HTMLSelectElement>('publishing-frame-fill'),
            stroke = $<HTMLSelectElement>('publishing-frame-stroke'),
            width = input('frame-stroke-width');
        paintChoices(fill, graph, box?.fill, true);
        paintChoices(stroke, graph, box?.stroke, true);
        // A column rule (LANGUAGE_12 §5): a colour's name writes `column-rule: name` in place of
        // the line written there, None removes it; it shows no current value.
        const rule = $<HTMLSelectElement>('publishing-frame-column-rule');
        paintChoices(rule, graph, undefined, false, 'Choose…');
        rule.value = '';
        rule.disabled = !box;
        // A stroke by edge is edited edge by edge.
        const edged = box?.strokeForm === 'edges';
        stroke.disabled = box?.strokeForm === 'named' || edged;
        writeField(width, frameChoice.value, box?.strokeWidth ? pointsText(box.strokeWidth) : '1');
        width.disabled = !box || box.stroke.kind === 'none' || box.strokeForm === 'named' || edged;
        cornerValues('frame', frameChoice.value, box);
        // What it takes from its object style (LANGUAGE_12 §6): a change here is the frame's own.
        const styled = box
            ? (['fill', 'stroke', 'corner'] as const).filter((k) => box.styled[k])
            : [];
        text(
            'publishing-frame-styled',
            styled.length
                ? `From its style: ${styled.join(', ')}. A change here is written on this frame, the style's value with that change.`
                : '',
        );
        edgeValues('frame', true, box, {
            painted: box ? box.stroke.kind !== 'none' : false,
            paint: box?.stroke,
            width: box?.strokeWidth ?? null,
            named: box?.strokeForm === 'named',
        });
    }
    // A box's stroke by edge (LANGUAGE_12 §12): the chosen edge's paint and width, from its edge
    // record, or the box's one line when it is stroked whole (changing an edge then writes the
    // line out as its four edges). A line's name is edited at its \let; on a rounded box each
    // edge's line runs along its corners' arcs.
    // A box's Corner field (LANGUAGE_12 §5): with All, its one radius, or empty when written per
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
        paintChoices(paint, graph, shown.paint, false);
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
        const named = declaration.value;
        declaration.replaceChildren();
        style.replaceChildren();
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
        add(style, '', 'Document defaults');
        const objectStyle = $<HTMLSelectElement>('object-style');
        const objectNamed = objectStyle.value;
        objectStyle.replaceChildren();
        add(objectStyle, '', 'None');
        for (const named of graph?.outcome === 0 ? graph.styles : [])
            if (!unnamedStyle(named.id)) add(objectStyle, named.id);
        objectStyle.value = objectNamed;
        if (objectStyle.selectedIndex < 0) objectStyle.value = '';
        // The mask tool's artworks (LANGUAGE_12 §9); None takes a mask away.
        const mask = $<HTMLSelectElement>('object-mask');
        const masked = mask.value;
        mask.replaceChildren();
        add(mask, '', 'None');
        for (const owner of graph?.outcome === 0 ? graph.owners : [])
            if (owner.kind === 'artwork') add(mask, owner.id);
        mask.value = masked;
        if (mask.selectedIndex < 0) mask.value = '';
        if (!graph || graph.outcome !== 0) return;
        const story = graph.stories.findIndex((story) => story.id === choice.value);
        const firstLine = $<HTMLSelectElement>('publishing-declaration-first-line');
        const firstLineNamed = firstLine.value;
        firstLine.replaceChildren();
        for (const named of graph.styles) {
            // A `for:` style with no name cannot be named by a story; it is edited by its selector.
            if (!unnamedStyle(named.id)) add(style, named.id);
            if (!unnamedStyle(named.id)) add(firstLine, named.id);
            add(declaration, named.id, styleLabel(named));
        }
        if (graph.styles.some((item) => item.id === firstLineNamed))
            firstLine.value = firstLineNamed;
        if (graph.styles.some((item) => item.id === named)) declaration.value = named;
        const selectedStyle = graph.stories[story]?.style;
        style.value = selectedStyle == null ? '' : graph.styles[selectedStyle].id;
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
        const rememberedFlow = flowChoice.value;
        flowChoice.replaceChildren();
        for (const flow of graph.flows) add(flowChoice, flow.id, producerName(graph, flow.id));
        if (graph.flows.some((flow) => flow.id === rememberedFlow))
            flowChoice.value = rememberedFlow;
        flowValues();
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
    async function read() {
        sync();
        if (
            reading ||
            !ports.current ||
            !idle() ||
            (key === sourceKey() && readPublication === publicationKey())
        )
            return;
        const captured = sourceKey(),
            capturedPublication = publicationKey();
        reading = true;
        choice.disabled = submit.disabled = true;
        try {
            const result = await ports.queryPublishing();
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
            if (result.status || !graph)
                throw Error('Native publication query refused. Repair source or refresh.');
            identityValues();
            const remembered = choice.value;
            choice.replaceChildren();
            if (graph.outcome === 0) {
                for (const story of graph.stories) {
                    const option = document.createElement('option');
                    option.value = story.id;
                    option.textContent = `${storyName(story.id)} · ${story.composer}${story.firstFrame === null ? ' · unplaced' : ''}`;
                    choice.append(option);
                }
                const selected = ports.current?.selectedStory ?? remembered;
                if (graph.stories.some((story) => story.id === selected)) choice.value = selected;
                composer.value =
                    graph.stories.find((story) => story.id === choice.value)?.composer ??
                    'paragraph';
                text(
                    'publishing-summary',
                    `${graph.pages.length} pages (${graph.pages.filter((page) => page.flow !== null).length} generated) · ${graph.stories.length} stories · ${graph.frames.length} frames · ${graph.instances.length} repeated texts · ${graph.graphics.length} graphics · ${graph.images.length} images`,
                );
                text('publishing-query-error', '');
                frameChoices();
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
                text('publishing-summary', 'Publication declarations are refused.');
                text(
                    'publishing-query-error',
                    `Native graph refusal (${reason}) at source byte ${graph.origin.start}. Repair source or Undo.`,
                );
            }
        } catch (error) {
            if (captured !== sourceKey() || ports.pending.length) return;
            key = captured;
            readPublication = capturedPublication;
            graph = null;
            text('publishing-query-error', String(error));
        } finally {
            reading = false;
            sync();
            // A status refresh while this query was pending could not start another
            // read. Hand it back to the current document or publication; never replay
            // an action.
            if (captured !== sourceKey() || capturedPublication !== publicationKey())
                queueMicrotask(() => void read());
        }
    }
    function canvasContext(): CanvasContext | null {
        const state = ports.current;
        if (
            !state ||
            key !== sourceKey() ||
            graph?.outcome !== 0 ||
            !idle() ||
            pendingInput() ||
            !ports.upToDate() ||
            state.selectedStory ||
            state.compositionView !== 'Publication' ||
            !ports.frame.contentDocument
        )
            return null;
        return {
            key: `${sourceKey()}:${state.artifact?.publication}`,
            document: state.document,
            revision: state.revision,
            graph,
            root: ports.frame.contentDocument,
            tool,
            guidesOnly: !frameMode,
            gridLines: gridLines.checked,
            cropTarget: tool === 'crop' ? selectedObject : '',
            selected: selectedObject,
        };
    }
    /* Each frame's reach for visual text: plain, mapped by a translation, or refused with a reason. */
    function textStates() {
        return graph && graph.outcome === 0 ? frameTextStates(graph) : [];
    }
    function revealOffer(node: number | null) {
        const reveal = $<HTMLButtonElement>('publishing-canvas-reveal');
        reveal.hidden = node === null;
        revealNode = node;
    }
    function textRefused(frame?: PublishingState['frames'][number]) {
        const state = textStates().find((s) => s.id === frame?.id);
        text(
            'publishing-canvas-error',
            state?.reason ||
                'This frame cannot take a caret here. Its text stays editable in Source: use Reveal source.',
        );
        revealOffer(frame ? frame.node : null);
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
    const canvas = createPublishingCanvas({
        context: canvasContext,
        layerBlocked: (id) => layers.blocked(id),
        select(frame) {
            if (!graph) return;
            $<HTMLDetailsElement>('publication-advanced').open = false;
            selectedObject = objectKey(frame);
            selectedPage = graph.pages[frame.page].id;
            panel.hidden = false;
            panel.dataset.open = 'true';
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
        },
        edit(frame) {
            if (!graph || !('story' in frame) || !ports.upToDate() || pendingInput()) return;
            const preview = ports.frame.contentWindow?.litrynPreview;
            if (!preview) return;
            frameMode = false;
            tool = 'select';
            canvas.sync(null);
            const refused = textStates().find((s) => s.id === frame.id)?.state === 'refused';
            if (
                refused ||
                !preview.focusStory(preview.publication, graph.stories[frame.story].id, frame.id)
            ) {
                if (refused) textRefused(frame);
                else
                    text(
                        'publishing-canvas-error',
                        'This frame has no admitted native text position.',
                    );
            }
            sync();
        },
        create: (page, bounds, context) => {
            void createObject(page, bounds, context);
        },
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
                if (canvasContext()?.key !== captured.key)
                    throw Error('Publication changed; select the frame again.');
                followWrap(intention);
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                follow = null;
                if (ports.current?.document === captured.document && action === attempt)
                    text('publishing-canvas-error', String(error));
            } finally {
                sync();
                void read();
            }
        },
    });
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
                    text(
                        'publishing-canvas-error',
                        'Finish composition or pending visual input before changing tools.',
                    );
                }
            },
            true,
        );
        $(id).addEventListener('click', () => {
            if (pendingInput()) {
                text(
                    'publishing-canvas-error',
                    'Finish composition or pending visual input before changing tools.',
                );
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
    function close() {
        panel.hidden = true;
        toggle.setAttribute('aria-expanded', 'false');
        panel.dataset.open = 'false';
        toggle.focus();
    }
    toggle.addEventListener('click', () => {
        panel.hidden = !panel.hidden;
        toggle.setAttribute('aria-expanded', String(!panel.hidden));
        panel.dataset.open = String(!panel.hidden);
        refreshPublishing();
    });
    $('publishing-close').addEventListener('click', close);
    $('publication-advanced').addEventListener('toggle', () => sync());
    panel.addEventListener('keydown', (event) => {
        if (event.key === 'Escape') {
            event.preventDefault();
            close();
        }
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
                text(
                    'publishing-action-error',
                    'Finish composition or pending visual input before using publication controls.',
                );
            }
        },
        true,
    );
    choice.addEventListener('change', () => {
        frameChoices();
        composer.value =
            graph?.stories.find((story) => story.id === choice.value)?.composer ?? 'paragraph';
    });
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing the composer.',
                    );
                if (
                    key !== sourceKey() ||
                    !graph?.stories.some((item) => item.id === story) ||
                    (value !== 'paragraph' && value !== 'line')
                )
                    throw Error('Publication changed; refresh before changing the composer.');
                await ports.changePublishing(
                    { kind: 'story-composer', story, composer: value },
                    captured.document,
                    captured.revision,
                );
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    $('publishing-declaration-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            style = declaration.value,
            field = declarationField.value,
            inherit = (event as SubmitEvent).submitter?.id === 'publishing-declaration-inherit',
            length = $<HTMLInputElement>('publishing-declaration-length').value,
            suppliedText = $<HTMLInputElement>('publishing-declaration-text').value,
            boolean = $<HTMLInputElement>('publishing-declaration-boolean').checked,
            numeric = $<HTMLInputElement>('publishing-declaration-number').value,
            composer = $<HTMLSelectElement>('publishing-declaration-composer').value,
            alignment = $<HTMLSelectElement>('publishing-declaration-alignment').value,
            breakBefore = $<HTMLSelectElement>('publishing-declaration-break').value,
            firstLineName = $<HTMLSelectElement>('publishing-declaration-first-line').value,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing the declaration.',
                    );
                if (key !== sourceKey() || !graph?.styles.some((item) => item.id === style))
                    throw Error('Publication changed; refresh before changing the declaration.');
                let change: PublishingChange;
                const composition = compositionField(field);
                if (composition) {
                    change = { kind: 'style-composition', style, field: composition, inherit };
                    if (!inherit) {
                        const part = isRangePart(composition) ? composition : null;
                        const value =
                            composition === 'align'
                                ? alignment === 'start'
                                    ? 0
                                    : alignment === 'justify'
                                      ? 1
                                      : alignment === 'center'
                                        ? 2
                                        : alignment === 'end'
                                          ? 3
                                          : null
                                : compositionToggle(composition)
                                  ? Number(boolean)
                                  : part
                                    ? rangeEntry(numeric, part)
                                    : null;
                        if (value === null)
                            throw Error(
                                part
                                    ? `Enter a percentage from ${rangeHelp(part)}${RANGE_PARTS[part].decimals ? `, to at most ${RANGE_PARTS[part].decimals} decimals` : ', whole'}.`
                                    : 'Choose a value.',
                            );
                        change.value = value;
                    }
                } else if (isTextField(field)) {
                    change = { kind: 'style-property', style, field, inherit };
                    if (!inherit) {
                        if (field === 'font-size') {
                            change.value = inches(length, 72n, 'points');
                            if (change.value.numerator === '0')
                                throw Error('Font size must be positive.');
                        } else if (field === 'color') {
                            // A color travels as 0xRRGGBB over one; source spells the record. A
                            // colour's or a gradient's name travels as its spelling.
                            const hex = /^#?([0-9a-f]{6})$/i.exec(suppliedText.trim());
                            if (hex)
                                change.value = {
                                    numerator: String(parseInt(hex[1]!, 16)),
                                    denominator: '1',
                                };
                            else if (/^[a-z][a-z0-9-]*$/i.test(suppliedText.trim()))
                                change.text = suppliedText.trim();
                            else
                                throw Error(
                                    'Enter a color as #rrggbb, or a colour’s or gradient’s name.',
                                );
                        } else if (
                            field === 'font-weight' ||
                            field === 'italic' ||
                            field === 'underline' ||
                            field === 'overline'
                        )
                            change.boolean = boolean;
                        else change.text = suppliedText;
                    }
                } else {
                    if (
                        field !== 'leading' &&
                        field !== 'space-before' &&
                        field !== 'space-after' &&
                        field !== 'composer' &&
                        field !== 'break-before' &&
                        field !== 'keep-with-next' &&
                        field !== 'orphans' &&
                        field !== 'widows' &&
                        field !== 'drop-cap' &&
                        field !== 'start-indent' &&
                        field !== 'first-indent' &&
                        field !== 'end-indent' &&
                        field !== 'split' &&
                        field !== 'split-gutter' &&
                        field !== 'span' &&
                        field !== 'first-line-style' &&
                        field !== 'baseline-grid-align'
                    )
                        throw Error('Choose a style property.');
                    change = { kind: 'style-paragraph', style, field, inherit };
                    if (!inherit) {
                        if (field === 'keep-with-next') {
                            change.keepWithNext = boolean;
                        } else if (field === 'baseline-grid-align') {
                            // On the document's baseline grid (LANGUAGE_12 §4), or not.
                            change.count = boolean ? 1 : 0;
                        } else if (field === 'orphans' || field === 'widows') {
                            if (!/^[0-8]$/.test(numeric))
                                throw Error('Enter a whole line count from 0 to 8.');
                            change.count = Number(numeric);
                        } else if (field === 'drop-cap') {
                            // A drop cap (LANGUAGE_12 §4): its first letter that many lines deep.
                            if (!/^(?:[1-9]|10)$/.test(numeric))
                                throw Error('Enter a drop cap of 1 to 10 lines.');
                            change.count = Number(numeric);
                        } else if (field === 'span') {
                            // A span (LANGUAGE_12 §4): `all` its frame's columns, or 2 to 16.
                            const span = suppliedText.trim();
                            if (span !== 'all' && !/^(?:[2-9]|1[0-6])$/.test(span))
                                throw Error('Enter all, or a span of 2 to 16 columns.');
                            change.count = span === 'all' ? 0 : Number(span);
                        } else if (field === 'split') {
                            // Lanes (LANGUAGE_12 §4): the paragraph side by side in its column.
                            if (!/^(?:[2-9]|1[0-6])$/.test(numeric))
                                throw Error('Enter a split of 2 to 16 lanes.');
                            change.count = Number(numeric);
                        } else if (field === 'first-line-style') {
                            // A first line's style (LANGUAGE_12 §4) names a declared style.
                            if (!firstLineName) throw Error('Choose the first line style.');
                            change.name = firstLineName;
                        } else if (field === 'break-before') {
                            if (
                                breakBefore !== 'none' &&
                                breakBefore !== 'column' &&
                                breakBefore !== 'frame' &&
                                breakBefore !== 'page' &&
                                breakBefore !== 'left' &&
                                breakBefore !== 'right'
                            )
                                throw Error('Choose a break.');
                            change.breakBefore = breakBefore;
                        } else if (field === 'composer') {
                            if (composer !== 'line' && composer !== 'paragraph')
                                throw Error('Choose a composer.');
                            change.composer = composer;
                        } else if (field === 'first-indent' && length.trim().startsWith('-')) {
                            // A hanging first line (LANGUAGE_12 §4): back toward the start edge.
                            change.value = inches(length.trim().slice(1), 72n, 'points');
                            if (change.value.numerator === '0')
                                throw Error('A hanging indent is more than zero points.');
                            change.negative = true;
                        } else {
                            change.value = inches(length, 72n, 'points');
                            if (field === 'leading' && change.value.numerator === '0')
                                throw Error('Leading must be positive.');
                        }
                    }
                }
                await ports.changePublishing(change, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    $('publishing-style-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const button = (event as SubmitEvent).submitter?.id;
        if (button === 'publishing-style-element') {
            // A heading's, list's or item's own `style:`, written in source at the caret like the
            // H buttons: one change, one Undo step.
            text('publishing-action-error', '');
            try {
                if (
                    ports.activePane !== 'source' ||
                    ports.busy ||
                    ports.pending.length ||
                    !ports.current
                )
                    throw Error(
                        'Put the source caret in a heading, list or item header and finish pending work before choosing its style.',
                    );
                if (style.value && !graph?.styles.some((item) => item.id === style.value))
                    throw Error('Publication changed; refresh before changing the element style.');
                const selection = ports.view.state.selection.main;
                const changes = elementStyleChanges(
                    ports.view.state.doc.toString(),
                    selection.from,
                    selection.to,
                    style.value,
                );
                if (changes.length) ports.view.dispatch({ changes, userEvent: 'input.heading' });
            } catch (error) {
                text('publishing-action-error', String(error));
            }
            return;
        }
        const paragraph = button === 'publishing-style-paragraph';
        const visual = paragraph || button === 'publishing-style-selection';
        const captured = ports.current,
            story = choice.value,
            value = style.value,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing the text style.',
                    );
                if (
                    key !== sourceKey() ||
                    !graph?.stories.some((item) => item.id === story) ||
                    (value !== '' && !graph.styles.some((item) => item.id === value))
                )
                    throw Error('Publication changed; refresh before changing the text style.');
                const preview = ports.frame.contentWindow?.litrynPreview;
                const target =
                    visual && ports.upToDate()
                        ? preview?.commandSelection(preview.publication)
                        : null;
                if (visual && (!value || !target || (!paragraph && target[8] === target[9])))
                    throw Error(
                        'Choose a named style and select current native text before applying it.',
                    );
                await ports.changePublishing(
                    visual
                        ? {
                              kind: paragraph ? 'paragraph-style' : 'text-style',
                              target: [...target!],
                              style: value,
                          }
                        : { kind: 'story-style', story, style: value },
                    captured.document,
                    captured.revision,
                );
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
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
    // A shape's stroke (LANGUAGE_12 §5): each control writes one part into its `stroke:`, one
    // Undo step; a part the shape does not take, a stroke that paints nothing, and a line's name
    // (edited at its \let) leave the controls off.
    const strokeParts = ['width', 'dash', 'cap', 'join', 'align', 'start', 'end'] as const;
    // What each control shows with no stroke written: the line record's own defaults.
    const strokeDefaults: Record<(typeof strokeParts)[number], string> = {
        width: '1',
        dash: 'solid',
        cap: 'butt',
        join: 'miter',
        align: 'center',
        start: 'none',
        end: 'none',
    };
    const strokeControl = (part: (typeof strokeParts)[number]) =>
        $(`publishing-graphic-line-${part}`) as HTMLInputElement | HTMLSelectElement;
    // Print colour (LANGUAGE_12 §5): the shape's fill, or a line's stroke, written as CMYK, and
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
        // Text wrap (LANGUAGE_12 §5): a rectangle or ellipse on a page wraps the text beside it.
        writeField(wrapChoice, owner, g?.wrap ?? 'none');
        // Its gap as written: points, none, or by edge (shown in Source only).
        const gap = g?.wrapGap ?? '';
        writeField(wrapGap, owner, gap === 'edges' ? '' : gap);
        wrapGap.placeholder = gap === 'edges' ? 'by edge' : '0';
        // Any drawn shape on a page wraps, in groups too (W2), what shows of it under a clip;
        // one drawn from an artwork is refused when written.
        wrapChoice.disabled = wrapGap.disabled = !g;
        // Its side: both sets the text on both sides of it (STATUS "Text wrap").
        writeField(wrapSide, owner, g?.wrapSide ?? 'largest');
        wrapSide.disabled =
            wrapChoice.disabled || !g || (g.wrap !== 'bounds' && g.wrap !== 'outline');
        // Around its outline (W3): a line has none to follow.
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
        refused: string,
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
            .catch(() => text('publishing-action-error', refused));
    }
    $('publishing-graphic-cmyk').addEventListener('click', () => {
        const shares = inkInputs.map((control) => control.value.trim());
        if (shares.some((v) => !/^\d{1,3}(?:\.\d{1,2})?$/.test(v) || Number(v) > 100)) {
            text(
                'publishing-action-error',
                'Enter each of C, M, Y and K as a percentage from 0 to 100, to at most two decimals.',
            );
            return;
        }
        // As source writes a number: no trailing zero after the point.
        const spelled = shares.map((v) => String(Number(v)));
        printEdit(
            'cmyk',
            spelled.join(' '),
            'CMYK refused: this shape is drawn from an artwork, or its stroke is a line written as a name. Source is unchanged.',
        );
    });
    overprintChoice.addEventListener('change', () =>
        printEdit(
            'overprint',
            overprintChoice.value,
            'Overprint refused: a line overprints its stroke only, and a shape drawn from an artwork is changed there. Source is unchanged.',
        ),
    );
    wrapChoice.addEventListener('change', () =>
        printEdit(
            'wrap',
            wrapChoice.value,
            'Wrap refused: a shape on a page wraps text, in a group too, but not one drawn from an artwork yet. Source is unchanged.',
        ),
    );
    wrapSide.addEventListener('change', () =>
        printEdit(
            'wrap-side',
            wrapSide.value,
            'Wrap side refused: set a wrap around its box first; towards and away from the spine need a binding. Source is unchanged.',
        ),
    );
    wrapGap.addEventListener('change', () => {
        const gap = wrapGap.value.trim();
        if (!/^\d{1,4}(?:\.\d{1,2})?$/.test(gap)) {
            text('publishing-action-error', 'Enter the wrap gap in points, such as 6 or 4.5.');
            return;
        }
        printEdit(
            'wrap-gap',
            String(Number(gap)),
            'Wrap gap refused: set a wrap first; the gap is a length in points. Source is unchanged.',
        );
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
            true,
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
                part === 'align'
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
                .catch(() =>
                    text(
                        'publishing-action-error',
                        'Stroke refused: write a width in points (up to four decimals), or choose a part this shape and its outline can draw. A stroke written as a line name is edited at its \\let. Source is unchanged.',
                    ),
                );
        });
    }
    // One option of a box (LANGUAGE_12 §5): a frame by its id, a rectangle by its #N.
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
                    field === 'column-rule'
                        ? 'Column rule refused: choose a colour by its name, or None where a rule is written. Source is unchanged.'
                        : field === 'first-baseline'
                          ? 'First baseline refused: a frame on a path has no column top, a length is written in points (up to four decimals), a value reading a shared value is changed there, and a comment in what changes stays. Source is unchanged.'
                          : field === 'vertical-align'
                            ? 'Vertical align refused: a frame on a path has no box to align in, a value reading a shared value is changed there, and a comment in what changes stays. Source is unchanged.'
                            : field === 'path-side' ||
                                field === 'path-align' ||
                                field === 'path-effect'
                              ? 'Path option refused: only a frame on a path takes a side, an alignment or an effect, and a comment in what changes stays. Source is unchanged.'
                              : field === 'shape'
                                ? 'Shape refused: a frame in a page’s tree or its groups takes a shape, written in place of its width and height; one with area: keeps its box, and a comment in what changes (the path options a frame leaving its path loses among it) stays. Source is unchanged.'
                                : field === 'inset' || field === 'box-width'
                                  ? 'Box refused: write an inset in points (0 removes it), and a box width as Column, Text or a positive length in points; a value reading a shared value is changed there. Source is unchanged.'
                                  : field === 'fill' || field === 'stroke'
                                    ? 'Paint refused: a stroke written as a line name is edited at its \\let, and a stroke by edge is changed edge by edge. Source is unchanged.'
                                    : field === 'stroke-width'
                                      ? 'Stroke width refused: give the frame a stroke first, and write a width in points (up to four decimals). Source is unchanged.'
                                      : field === 'edge-paint' || field === 'edge-width'
                                        ? 'Edge refused: an edge needs a paint before a width, and a line written as a name is edited at its \\let. Source is unchanged.'
                                        : 'Corner refused: write a radius in points (up to four decimals), or 0 for square corners, and a corner reading a shared value is changed there. Source is unchanged.',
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
    for (const panel of ['frame', 'graphic', 'style'] as const) {
        const which = $<HTMLSelectElement>(
            `publishing-${panel === 'style' ? 'style-box' : panel}-corner-which`,
        );
        which.addEventListener('change', () => {
            const chosen = which.value === 'all' ? 'all' : CORNERS.find((c) => c === which.value);
            if (!chosen) return;
            chosenCorner[panel] = chosen;
            if (panel !== 'style') cornerValues(panel, ...shownCorner[panel]);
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
        ['r', 'g', 'b'].forEach((field, i) => {
            writeField(input('graphic-' + field), owner, String(g?.rgb[i] ?? 0));
        });
        swatches(g ? objectKey(g) : null);
        strokeValues(g ?? null);
        printValues(g ?? null);
        // A rectangle's corners (LANGUAGE_12 §5): one radius for all four, or one corner's.
        const box = g ? graph?.nodes[g.node]?.box : undefined;
        const corner = input('graphic-corner');
        corner.disabled = !g || g.shape !== 'rectangle';
        $<HTMLSelectElement>('publishing-graphic-corner-which').disabled = corner.disabled;
        cornerValues('graphic', owner, box);
        // A rectangle's stroke by edge (LANGUAGE_12 §12).
        const rectangle = !!g && g.shape === 'rectangle';
        edgeValues('graphic', rectangle, rectangle ? box : undefined, {
            painted: rectangle && !!g.stroke?.painted && g.stroke.form !== 'none',
            width: g?.stroke?.width ?? null,
            named: g?.stroke?.form === 'named',
        });
        sync();
    }
    // The document's colour values and the built-in ones (LANGUAGE_12 §5): one press writes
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
        ];
        $('publishing-graphic-swatches').replaceChildren(
            ...all.map(({ id, paint }) => {
                const button = document.createElement('button');
                button.type = 'button';
                button.className = 'swatch';
                button.dataset.swatch = id;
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
                            text(
                                'publishing-action-error',
                                'Colour refused: this shape is drawn from an artwork, or its paint is written as a value. Source is unchanged.',
                            ),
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing graphics.',
                    );
                if (key !== sourceKey() || graph?.outcome !== 0)
                    throw Error('Publication changed; refresh before changing graphics.');
                const button = (event as SubmitEvent).submitter?.id;
                const operation =
                    button === 'publishing-graphic-create'
                        ? 'create'
                        : button === 'publishing-graphic-apply'
                          ? 'update'
                          : button === 'publishing-graphic-delete'
                            ? 'delete'
                            : null;
                if (!operation) throw Error('Choose a graphic action.');
                // A drawn shape has no id: a new one is created with none, an existing one is its
                // `#N`.
                const graphicId = operation === 'create' ? '' : graphicChoice.value;
                const existing = graph.graphics.find((g) => objectKey(g) === graphicId);
                if (operation !== 'create' && !existing) throw Error('Choose a current graphic.');
                let intention: PublishingChange;
                if (operation === 'delete')
                    intention = { kind: 'page-tree', action: 'delete', ids: [graphicId] };
                else {
                    const shape = graphicShape.value;
                    if (shape !== 'rectangle' && shape !== 'ellipse' && shape !== 'line')
                        throw Error('Choose rectangle, ellipse or line.');
                    if (operation === 'update' && existing?.shape !== shape)
                        throw Error(
                            'An existing graphic keeps its shape; create a new graphic to change it.',
                        );
                    if (!graph.pages.some((p) => p.id === graphicPage.value))
                        throw Error('Choose a current page.');
                    const lengths = ['x', 'y', 'width', 'height', 'stroke'].map((field, i) => {
                        if (i === 4 && shape !== 'line')
                            return { numerator: '0', denominator: '1', negative: false };
                        const spelling = input('graphic-' + field).value.trim(),
                            negative = spelling.startsWith('-');
                        if (negative && !(shape === 'line' && (i === 2 || i === 3)))
                            throw Error('Only line deltas may be negative.');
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
                            throw Error(`Use an integer ${field} from 0 to ${max}.`);
                        return value;
                    };
                    intention = {
                        kind: 'graphic-edit',
                        operation,
                        graphicId,
                        pageId: graphicPage.value,
                        shape,
                        lengths,
                        rgb: ['r', 'g', 'b'].map((f) => integer(f, 255)),
                    };
                }
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing images.',
                    );
                if (key !== sourceKey() || graph?.outcome !== 0)
                    throw Error('Publication changed; refresh before changing images.');
                const button = (event as SubmitEvent).submitter?.id;
                const operation =
                    button === 'publishing-image-create'
                        ? 'create'
                        : button === 'publishing-image-apply'
                          ? 'update'
                          : button === 'publishing-image-delete'
                            ? 'delete'
                            : null;
                if (!operation) throw Error('Choose an image action.');
                // An image has no id: a new one is asked for with none, an existing one by `#N`.
                const imageId = operation === 'create' ? '' : imageChoice.value;
                const existing = graph.images.find((image) => objectKey(image) === imageId);
                if (operation !== 'create' && !existing) throw Error('Choose a current image.');
                let intention: PublishingChange;
                const file = input('image-file').files?.[0];
                if (operation === 'delete')
                    intention = { kind: 'page-tree', action: 'delete', ids: [imageId] };
                else {
                    const pageId = imagePage.value;
                    if (!graph.pages.some((page) => page.id === pageId))
                        throw Error('Choose a current page.');
                    const lengths = ['x', 'y', 'width', 'height'].map((field, i) => {
                        const spelling = input('image-' + field).value.trim();
                        if (i >= 2 && spelling === '') return null;
                        const negative = spelling.startsWith('-');
                        if (negative && i >= 2) throw Error('A size must be positive.');
                        const exact = inches(negative ? spelling.slice(1) : spelling);
                        if (i >= 2 && exact.numerator === '0')
                            throw Error('A size must be positive.');
                        return { ...exact, negative: negative && exact.numerator !== '0' };
                    });
                    if (lengths[2] && lengths[3])
                        throw Error(
                            'An image takes width or height, not both: the other follows its proportions. To fill a box, set Fit, or write \\group(width:, height:, fit:){…}.',
                        );
                    let digest = input('image-digest').value,
                        png: string | undefined;
                    // Capture all controls and this immutable File before either await.
                    // Native admission still verifies exact bytes, profile, dimensions and geometry.
                    if (file) {
                        if (!file.size) throw Error('Choose a PNG, JPEG, TIFF, PDF or SVG.');
                        const bytes = new Uint8Array(await file.arrayBuffer());
                        if (bytes.length !== file.size)
                            throw Error('Image size changed while reading.');
                        digest = [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
                            .map((n) => n.toString(16).padStart(2, '0'))
                            .join('');
                        let binary = '';
                        for (const byte of bytes) binary += String.fromCharCode(byte);
                        png = btoa(binary);
                    } else if (!/^[0-9a-f]{64}$/.test(digest))
                        throw Error(
                            'Choose a PNG, JPEG, TIFF, PDF or SVG, or select an existing image to duplicate.',
                        );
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
                if (captured.document !== documentId || action !== attempt)
                    throw Error('Image action superseded; submit again in the current document.');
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
                    text('publishing-action-error', String(error));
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
                if (owner.kind === 'artwork') addOption(decorationArtwork, owner.id);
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
                ? 'No page or flow.'
                : from
                  ? `Paints the decorations of paginate ${from}, having none of its own. Adding one here gives this page its own list instead.`
                  : !current
                    ? 'Decorations by page (first:, rest:): edit them in Source.'
                    : current.length
                      ? `Paints ${current.join(', ')} before its content.`
                      : 'No decorations.',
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing decorations.',
                    );
                const operation = (event as SubmitEvent).submitter?.id;
                if (
                    operation === 'publishing-decorations-head' ||
                    operation === 'publishing-decorations-count'
                ) {
                    // A field at the end of the artwork frame's text (LANGUAGE_12 §8).
                    if (key !== sourceKey() || graph?.outcome !== 0 || !decorationFrame.value)
                        throw Error('Publication changed; refresh before inserting a field.');
                    const head = operation === 'publishing-decorations-head';
                    const which = $<HTMLSelectElement>('publishing-decorations-which').value as
                        | ''
                        | 'first'
                        | 'last';
                    const show = $<HTMLSelectElement>('publishing-decorations-show').value as
                        | 'label'
                        | 'number'
                        | 'title';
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
                if (key !== sourceKey() || graph?.outcome !== 0 || !owner)
                    throw Error('Publication changed; refresh before changing decorations.');
                if (operation === 'publishing-decorations-detach') {
                    // A copy of the artwork on this page, where it painted (LANGUAGE_12 §7).
                    if (!graph.pages.some((page) => page.id === owner && page.flow === null))
                        throw Error(
                            'Detach works on a designed page: a generated page has no source of its own.',
                        );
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
                if (!current)
                    throw Error('Decorations by page are edited in Source; nothing changed.');
                let decorations: string[];
                if (operation === 'publishing-decorations-add') {
                    if (
                        !graph.owners.some(
                            (o) => o.kind === 'artwork' && o.id === decorationArtwork.value,
                        )
                    )
                        throw Error('Select a current artwork.');
                    decorations = [...current, decorationArtwork.value];
                } else if (operation === 'publishing-decorations-remove') {
                    if (!current.length) throw Error('This page or flow has no decorations.');
                    decorations = current.slice(0, -1);
                } else throw Error('Choose a decorations action.');
                await ports.changePublishing(
                    { kind: 'owner-decorations', owner, decorations },
                    captured.document,
                    captured.revision,
                );
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    flowChoice.addEventListener('change', flowValues);
    flowField.addEventListener('change', flowValues);
    $('publishing-flow-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before editing a flow.',
                    );
                if (
                    key !== sourceKey() ||
                    graph?.outcome !== 0 ||
                    !graph.flows.some((flow) => flow.id === flowChoice.value)
                )
                    throw Error('Publication changed; refresh before editing the flow.');
                if (flowField.value === 'paper' || flowField.value === 'slug') {
                    // The document's paper colour or slug, written into \document; empty
                    // removes it.
                    const slug = flowField.value === 'slug';
                    const value = (slug ? input('flow-length') : input('flow-paper')).value.trim();
                    if (slug && value && !/^[0-9]{1,12}(?:\.[0-9]{1,6})?$/.test(value))
                        throw Error('Use decimal inches, such as 0.5, or empty for none.');
                    if (!slug && value && !/^[A-Za-z][A-Za-z0-9.-]{0,62}$/.test(value))
                        throw Error('Name a declared colour or a built-in one, such as white.');
                    await ports.changePublishing(
                        { kind: 'document-identity', field: slug ? 'slug' : 'paper', value },
                        captured.document,
                        captured.revision,
                    );
                    return;
                }
                const field = flowField.value as FlowField;
                if (!FLOW_FIELDS.includes(field)) throw Error('Choose a flow property.');
                let change: PublishingChange;
                if (field === 'size') {
                    const paper = Number($<HTMLSelectElement>('publishing-flow-size').value);
                    if (!Number.isInteger(paper) || paper < 0 || paper >= PAPER_SIZES.length + 1)
                        throw Error('Choose a named paper.');
                    change = { kind: 'flow-set', flow: flowChoice.value, field, columns: paper };
                } else if (field === 'columns') {
                    const columns = Number(input('flow-columns').value);
                    if (!Number.isInteger(columns) || columns < 1 || columns > 16)
                        throw Error('Use 1 to 16 columns.');
                    change = {
                        kind: 'flow-set',
                        flow: flowChoice.value,
                        field,
                        columns,
                    };
                } else if (field === 'column-balance')
                    change = {
                        kind: 'flow-set',
                        flow: flowChoice.value,
                        field,
                        balance: input('flow-balance').checked,
                    };
                else
                    change = {
                        kind: 'flow-set',
                        flow: flowChoice.value,
                        field,
                        value: inches(input('flow-length').value),
                    };
                await ports.changePublishing(change, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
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
    $('publishing-page-form').addEventListener('submit', (event) => {
        event.preventDefault();
        sync();
        const captured = ports.current,
            action = ++attempt;
        text('publishing-action-error', '');
        void (async () => {
            try {
                if (!captured || pendingInput())
                    throw Error('Finish composition or pending visual input before moving pages.');
                if (key !== sourceKey() || graph?.outcome !== 0)
                    throw Error('Publication changed; refresh before moving pages.');
                const direction = (event as SubmitEvent).submitter?.getAttribute('value');
                if (direction !== 'earlier' && direction !== 'later')
                    throw Error('Choose a page move.');
                if (graph.flows.some((flow) => !flow.occurrences))
                    throw Error(
                        'A flow without generated pages has no position here; move its declaration in Source.',
                    );
                const order = pageUnits(graph).map((unit) => unit.id);
                const at = order.indexOf(pageOrder.value),
                    next = at + (direction === 'earlier' ? -1 : 1);
                if (at < 0 || next < 0 || next >= order.length)
                    throw Error('Page has no neighbor there.');
                [order[at], order[next]] = [order[next], order[at]];
                const from = sourceKey();
                await ports.changePublishing(
                    { kind: 'page-order', order },
                    captured.document,
                    captured.revision,
                );
                movedUnit = { index: next, from };
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
            }
        })();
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
                            ? action === 'fit'
                                ? 'Already the height that just fits. Source unchanged.'
                                : 'This thread has no overset. Source unchanged.'
                            : action === 'fit'
                              ? 'Wrote a fixed height on the last frame of this thread. Undo restores it.'
                              : `Added ${fit?.added} page${fit?.added === 1 ? '' : 's'} and linked frames. Undo removes them.`,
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing frames.',
                    );
                if (key !== sourceKey() || graph?.outcome !== 0)
                    throw Error('Publication changed; refresh before changing frames.');
                const operation =
                    (event as SubmitEvent).submitter?.getAttribute('value') ?? 'geometry';
                const frame = frameChoice.value,
                    story = choice.value;
                const validId = (id: string) =>
                    /^(?=.{1,63}$)[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/.test(id);
                if (!validId(story)) throw Error('Select a current story.');
                if (operation !== 'thread' && operation !== 'create' && !validId(frame))
                    throw Error('Select a current frame.');
                let intention: PublishingChange;
                if (operation === 'thread') {
                    const spelling = input('order').value.trim();
                    const order = spelling ? spelling.split(',').map((id) => id.trim()) : [];
                    if (order.some((id) => !validId(id)))
                        throw Error('Use comma-separated frame IDs.');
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
                            columns > 16
                        )
                            throw Error('Use a valid new ID, page and columns (1–16).');
                        intention = {
                            kind: 'frame-create',
                            frame: input('new-id').value,
                            pageId: pageChoice.value,
                            story,
                            after: afterChoice.value,
                            values,
                            columns: Number(input('columns').value),
                        };
                    } else if (operation === 'geometry')
                        intention = { kind: 'frame-geometry', frame, values };
                    else throw Error('Unknown frame operation.');
                }
                await ports.changePublishing(intention, captured.document, captured.revision);
            } catch (error) {
                sync();
                if (captured?.document === documentId && action === attempt)
                    text('publishing-action-error', String(error));
            } finally {
                sync();
                void read();
            }
        })();
    });
    let objectStyleOf = '';
    function selected() {
        return (
            graph &&
            [...graph.frames, ...graph.images, ...graph.graphics].find(
                (o) => selectedObject !== '' && objectKey(o) === selectedObject,
            )
        );
    }
    const decimal = (q: ExactInches) => Number(q.numerator) / Number(q.denominator);
    // Exact display: integral inches need no "/1"; nothing is rounded.
    // A named paper's index, 1 to 8 in PAPER_SIZES' order, whose exact width and height (reduced
    // inches, as the graph sends them) these are; 0 for none.
    function paperIndex(width: ExactInches, height: ExactInches) {
        const papers = [
            ['1485/127', '2100/127'],
            ['1050/127', '1485/127'],
            ['740/127', '1050/127'],
            ['525/127', '740/127'],
            ['880/127', '1250/127'],
            ['17/2', '11'],
            ['17/2', '14'],
            ['11', '17'],
        ];
        const at = papers.findIndex(([w, h]) => exactText(width) === w && exactText(height) === h);
        return at + 1;
    }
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
                text('relationship-error', String(error));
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
    // The families this document can select: what it declares, else the host's bundled one.
    function fontFamiliesRender() {
        const families = graph?.fonts.length
            ? [...new Set(graph.fonts.map((font) => font.family))]
            : ['Tinos'];
        $('font-families').replaceChildren(
            ...families.map((family) => {
                const option = document.createElement('option');
                option.value = family;
                return option;
            }),
        );
    }
    function relationshipsRender() {
        fontFamiliesRender();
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
                const label = document.createElement('label');
                label.textContent = `${v.id} = ${v.spelled} · ${v.readers} ${v.readers === 1 ? 'reader' : 'readers'}`;
                // A colour value shows its colour (LANGUAGE_12 §5).
                const paint = paintOf(v.spelled);
                if (paint) {
                    const chip = document.createElement('span');
                    chip.className = 'swatch-chip';
                    chip.setAttribute('aria-hidden', 'true');
                    chip.style.background = paint;
                    label.prepend(chip);
                }
                row.append(label);
                if (!v.expression) {
                    // A library's, or too long to edit in a line.
                    const owner = document.createElement('span');
                    owner.textContent = v.length ? 'Edit in Source' : 'Edit in its library';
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
                `This would replace ${pending.bound
                    .map((b) => `${b.field}, which reads ${nameOf(b.value)} (${b.spelled})`)
                    .join(
                        ' and ',
                    )}. Nothing moved. Change the shared value below for every reader, or use fixed values for this object.`,
            );
    }
    $('relationship-fix').addEventListener('click', () => void relationshipResolve(true));
    $('relationship-keep').addEventListener('click', () => void relationshipResolve(false));
    function workspace() {
        relationshipsRender();
        paragraphControls.sync(graph, frameMode);
        outlinePanel.sync();
        layers.render();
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
                    text(
                        'publishing-canvas-help',
                        'New frame ready for native typing. Escape cancels an active drawing gesture.',
                    );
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
        if (
            nativeSelection?.story &&
            graph?.stories.some((s) => s.id === nativeSelection.story) &&
            choice.value !== nativeSelection.story
        ) {
            choice.value = nativeSelection.story;
            frameChoices();
            composer.value = graph.stories.find((s) => s.id === nativeSelection.story)!.composer;
        }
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
        text(
            'properties-title',
            {
                page: 'Page properties',
                text: 'Text properties',
                frame: 'Text frame',
                image: 'Image',
                graphic: 'Shape',
            }[scope],
        );
        text(
            'text-scope',
            nativeSelection?.nativeSelection?.collapsed
                ? 'Caret: paragraph settings apply to this paragraph. Select text for character formatting.'
                : 'Selected native text. Apply a character style or the supported whole-paragraph style.',
        );
        for (const name of ['frame', 'image', 'rectangle', 'ellipse', 'line', 'crop'])
            $('tool-' + name).setAttribute('aria-pressed', String(frameMode && tool === name));
        if (!available || !graph) return;
        if (!graph.pages.some((p) => p.id === selectedPage))
            selectedPage = graph.pages[0]?.id ?? '';
        const signature = `${key}:${readPublication}:${selectedPage}:${selectedObject}:${frameMode}`;
        if (workspaceKey === signature) return;
        workspaceKey = signature;
        const captured = sourceKey();
        const list = $('page-list');
        list.replaceChildren();
        numberingValues();
        masterValues();
        for (const [index, page] of graph.pages.entries()) {
            const li = document.createElement('li'),
                button = document.createElement('button'),
                miniature = document.createElement('span');
            miniature.className = 'page-miniature';
            miniature.setAttribute('aria-hidden', 'true');
            miniature.style.height = `${Math.min(90, (52 * decimal(page.height)) / decimal(page.width))}px`;
            for (const o of [...graph.frames, ...graph.images, ...graph.graphics].filter(
                (o) => o.page === index,
            )) {
                const mark = document.createElement('i');
                const [x, y, w, h] = o.lengths.map((q, i, all) =>
                    decimal(q ?? all[i === 2 ? 3 : 2] ?? { numerator: '1', denominator: '1' }),
                );
                Object.assign(mark.style, {
                    left: `${(100 * x) / decimal(page.width)}%`,
                    top: `${(100 * y) / decimal(page.height)}%`,
                    width: `${(100 * Math.abs(w)) / decimal(page.width)}%`,
                    height: `${(100 * Math.abs(h)) / decimal(page.height)}%`,
                });
                miniature.append(mark);
            }
            // With a binding a page has a side (LANGUAGE_12 §7).
            // Its label when it is not its place (LANGUAGE_12 §7): ii, A-1, or no number.
            const label = page.label === String(index + 1) ? '' : ` · ${page.label || 'no number'}`;
            button.append(
                miniature,
                document.createTextNode(
                    `Page ${index + 1}${label}${page.side ? ` · ${page.side}` : ''}`,
                ),
            );
            const flow = page.flow === null ? null : graph.flows[page.flow];
            if (flow) {
                // Generated pages are derived from their flow and stay read-only.
                const mark = document.createElement('small');
                mark.className = 'page-generated';
                mark.textContent = `${producerName(graph, flow.id)} · ${page.occurrence}`;
                button.append(mark);
                button.dataset.generated = 'true';
                button.title = `Generated from ${/^@/.test(flow.id) ? producerName(graph, flow.id) : `paginate ${flow.id}`}; read-only. Use Edit pages.`;
            }
            // What a break made of it (LANGUAGE_12 §7): a blank page carries nothing and is never
            // source; an opened page takes the first: decorations.
            if (page.opening) {
                const mark = document.createElement('small');
                mark.className = 'page-generated';
                mark.textContent = page.opening === 'blank' ? 'blank' : 'opens';
                button.append(mark);
            }
            if (page.spread) {
                const mark = document.createElement('small');
                mark.className = 'page-generated';
                mark.textContent = page.spread === 'first' ? 'spread' : 'beside';
                button.append(mark);
            }
            if (page.opening === 'blank') {
                button.dataset.generated = 'true';
                button.title =
                    page.flow === null
                        ? 'A blank page so that the spread after it starts on a left page; read-only.'
                        : 'A blank page a side break (break-before: left or right) inserted; read-only.';
            }
            button.setAttribute(
                'aria-label',
                `Page ${index + 1}${label ? `, numbered ${page.label || 'nothing'}` : ''}${page.side ? `, ${page.side} page` : ''}${flow ? `, generated page ${page.occurrence} of ${producerName(graph, flow.id)}, read-only` : ''}${page.opening === 'blank' ? ', blank page, read-only' : page.opening === 'opened' ? ', opened by a page break' : ''}${page.spread === 'first' ? ', first page of a spread' : page.spread ? ', in a spread' : ''}${(() => {
                    const decorations = decorationsOf(graph, flow ? flow.id : page.id);
                    return decorations?.length ? ', decorations ' + decorations.join(', ') : '';
                })()}`,
            );
            if (page.id === selectedPage) button.setAttribute('aria-current', 'page');
            // The blank page before a root spread is no source: it has no actions.
            if (page.opening === 'blank' && page.flow === null) button.disabled = true;
            button.addEventListener('click', () => {
                if (captured !== sourceKey() || pendingInput()) {
                    text(
                        'publishing-canvas-error',
                        'Finish pending input before navigating pages.',
                    );
                    return;
                }
                selectedPage = page.id;
                movedUnit = null;
                selectedObject = '';
                pageOrder.value = pageUnit(graph!, page.id);
                decorationOwner.value = decorationOwnerOf(graph!, page.id);
                decorationValues();
                numberingValues();
                ports.frame.contentDocument
                    ?.querySelectorAll('svg.page')
                    [index]?.scrollIntoView({ block: 'start' });
                // Page actions (order, parent) depend on the chosen page.
                sync();
            });
            li.append(button);
            if (flow) {
                const edit = document.createElement('button');
                edit.textContent = 'Edit pages';
                edit.className = 'page-flow-edit';
                edit.setAttribute('aria-label', `Edit pages of ${producerName(graph, flow.id)}`);
                edit.addEventListener('click', () => {
                    if (captured !== sourceKey() || pendingInput()) {
                        text(
                            'publishing-canvas-error',
                            'Finish pending input before editing the flow.',
                        );
                        return;
                    }
                    selectedPage = page.id;
                    movedUnit = null;
                    selectedObject = '';
                    flowChoice.value = flow.id;
                    flowValues();
                    panel.hidden = false;
                    panel.dataset.open = 'true';
                    toggle.setAttribute('aria-expanded', 'true');
                    sync();
                    flowChoice.focus();
                });
                li.append(edit);
            }
            list.append(li);
        }
        const styles = $('style-list');
        styles.replaceChildren();
        for (const named of graph.styles) {
            const button = document.createElement('button');
            button.textContent = styleLabel(named);
            button.dataset.style = named.id;
            button.title =
                named.base === null
                    ? 'Inherits document defaults'
                    : `Inherits ${graph.styles[named.base].id}`;
            button.addEventListener('click', () => {
                if (captured !== sourceKey()) return;
                style.value = declaration.value = named.id;
                declarationStatus();
            });
            styles.append(button);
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
    async function workspaceChange(change: PublishingChange, context?: CanvasContext) {
        const current = ports.current,
            captured = sourceKey();
        try {
            // changePublishing waits out a background query behind its source barrier.
            if (
                !current ||
                ports.disconnected ||
                ports.sourceComposition ||
                ports.pending.length ||
                pendingInput() ||
                key !== captured ||
                graph?.outcome !== 0 ||
                (context && canvasContext()?.key !== context.key)
            )
                throw Error('Finish pending input and wait for current pages before this action.');
            text('publishing-action-error', '');
            text('publishing-canvas-error', '');
            await ports.changePublishing(change, current.document, current.revision);
            return true;
        } catch (error) {
            if (current?.document === ports.current?.document)
                text('publishing-canvas-error', String(error));
            return false;
        } finally {
            sync();
            void read();
        }
    }
    function setTool(next: CanvasTool) {
        if (pendingInput()) {
            text('publishing-canvas-error', 'Finish pending input before changing tools.');
            return;
        }
        tool = next;
        frameMode = true;
        refreshPublishing();
        text(
            'publishing-canvas-help',
            next === 'crop'
                ? 'Drag inside the window to move the image behind it. Drag an edge to change the window. Drag a corner to scale both. Escape cancels.'
                : next === 'select'
                  ? 'Drag to move. Corner to resize. Arrows adjust; Delete removes; Ctrl/Cmd+D duplicates.'
                  : `Drag on a designed page to ${next === 'frame' ? (threadAfter ? 'continue this story' : 'create an editable text frame') : next === 'image' ? 'place the selected PNG, JPEG, TIFF, PDF (its first page) or SVG: click for its natural size, or drag its width' : next === 'ellipse' ? 'draw an ellipse' : 'draw a ' + next}. Pages a paginate generates hold only its text and decorations: add a page, or write \\page(...){...} in the text. Escape cancels.`,
        );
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
                if (!file || !file.size) throw Error('Select a PNG, JPEG, TIFF, PDF or SVG.');
                const bytes = new Uint8Array(await file.arrayBuffer());
                const digest = [...new Uint8Array(await crypto.subtle.digest('SHA-256', bytes))]
                    .map((n) => n.toString(16).padStart(2, '0'))
                    .join('');
                if (canvasContext()?.key !== context.key || tool !== activeTool || placing !== file)
                    throw Error('Image placement cancelled: document or tool changed.');
                let binary = '';
                for (const b of bytes) binary += String.fromCharCode(b);
                change = {
                    kind: 'image-edit',
                    operation: 'create',
                    imageId: '',
                    pageId,
                    digest,
                    png: btoa(binary),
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
                // `\rectangle` and `\ellipse` filled, a `\line` stroked 1pt (LANGUAGE_12 §5).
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
                    rgb: [49, 92, 199],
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
                text(
                    'publishing-canvas-help',
                    activeTool === 'frame'
                        ? 'Frame created. Click its native text start to type; shared Undo restores both story and frame.'
                        : 'Object placed. Select it to move, crop or arrange.',
                );
                refreshPublishing();
            }
        } catch (error) {
            if (context.document === ports.current?.document)
                text('publishing-canvas-error', String(error));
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
                    text(
                        'publishing-canvas-error',
                        'This image turns or scales on its own, so a copy cannot be offset here. Duplicate it in Source.',
                    );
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
                    text(
                        'publishing-canvas-error',
                        'This object moves as a page tree member, so a copy cannot be offset here. Duplicate it in Source.',
                    );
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
    $('publishing-canvas-reveal').addEventListener('click', () => {
        const node = revealNode === null ? null : graph?.nodes[revealNode];
        if (node) {
            ports.mode('split');
            ports.view.dispatch({
                selection: {
                    anchor: node.reveal.start,
                    head: node.reveal.start + node.reveal.length,
                },
                effects: EditorView.scrollIntoView(node.reveal.start, { y: 'center', x: 'start' }),
            });
            ports.activePane = 'source';
            ports.view.focus();
        }
        revealOffer(null);
    });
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
            .catch((error) => text('publishing-canvas-error', String(error)));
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
    for (const id of ['page-add', 'pages-add'])
        $(id).addEventListener('click', () => {
            if (!selectedPage) return;
            // A designed page, after the last declaration, on the selected page's paper.
            void workspaceChange({ kind: 'page-create', pageId: selectedPage });
        });
    /** Master pages (LANGUAGE_12 §4, the GUI's): any other designed page, copied once. */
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
    $('decorations-open').addEventListener('click', () => {
        selectedObject = '';
        frameMode = true;
        tool = 'select';
        if (graph) pageOrder.value = pageUnit(graph, selectedPage);
        if (graph) decorationOwner.value = decorationOwnerOf(graph, selectedPage);
        decorationValues();
        panel.hidden = false;
        panel.dataset.open = 'true';
        workspace();
    });
    $('pages-toggle').addEventListener('click', () => {
        const p = $('pages-panel');
        p.hidden = false;
        p.dataset.open = String(p.dataset.open !== 'true');
    });
    $('pages-close').addEventListener('click', () => {
        const p = $('pages-panel');
        p.hidden = true;
        p.dataset.open = 'false';
    });
    for (const name of ['styles', 'export'] as const) {
        const dialog = $<HTMLDialogElement>(name + '-dialog');
        $(name + '-open').addEventListener('click', () => {
            if (pendingInput()) {
                text(
                    'publishing-canvas-error',
                    'Finish pending input before opening ' + name + '.',
                );
                return;
            }
            dialog.showModal();
            refreshPublishing();
        });
        $(name + '-close').addEventListener('click', () => dialog.close());
    }
    $('text-styles-open').addEventListener('click', () => $('styles-open').click());
    // The selected object's own `style:` (LANGUAGE_12 §6), written in its call as one Source
    // change and one Undo step; Edit style opens that style's declaration.
    $('object-style-apply').addEventListener('click', () => {
        text('publishing-action-error', '');
        try {
            const object = selected();
            const value = $<HTMLSelectElement>('object-style').value;
            if (!graph || !object || object.node === null || ports.busy || ports.pending.length)
                throw Error('Select an object and finish pending work before choosing its style.');
            if (key !== sourceKey() || (value && !graph.styles.some((s) => s.id === value)))
                throw Error('Publication changed; refresh before changing the object style.');
            const reveal = graph.nodes[object.node].reveal;
            const changes = objectStyleChanges(
                ports.view.state.doc.toString(),
                reveal.start,
                value,
            );
            if (changes.length) ports.view.dispatch({ changes, userEvent: 'input.style' });
        } catch (error) {
            text('publishing-action-error', String(error));
        }
    });
    $('object-mask-apply').addEventListener('click', () => {
        // The mask tool (LANGUAGE_12 §9): one page tree action, one Undo step.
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
        $('styles-open').click();
        if (!value) return;
        $<HTMLDetailsElement>('style-edit').open = true;
        declaration.value = value;
        declaration.dispatchEvent(new Event('change'));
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
                if (!captured || pendingInput())
                    throw Error(
                        'Finish composition or pending visual input before changing stories.',
                    );
                if (
                    key !== sourceKey() ||
                    graph?.outcome !== 0 ||
                    (story !== null && !graph.stories.some((item) => item.id === story))
                )
                    throw Error('Publication changed; refresh before selecting a story.');
                await ports.selectStory(story, captured.document, captured.revision);
            } catch (error) {
                report(String(error));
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
    return { refreshPublishing };
}

import { EditorView } from '@codemirror/view';
import { $ } from './dom';
import { writeField } from './form_draft';
import { listMarkerChanges, listNumberingChanges } from './heading_source';
import { targetReferenceChanges } from './vocabulary_source';
import { storyName } from './protocol';
import type { EditorPorts } from './editor_ports';

// Read-only navigation over the native semantic index. Ranges are revision-bound
// reveal positions: they grant no edit authority and nothing here inverts generated
// text. Every change goes through a checked native planner.
export type OutlineEntry = {
    kind: 'heading' | 'figure' | 'table';
    level: number;
    number: string;
    title: string;
    label: string;
    story: string;
    reading: boolean;
    numbered: boolean;
    generated: boolean;
    source: [number, number];
    reveal: [number, number];
    file?: string;
    width?: string;
    height?: string;
    alt?: string;
    anchor?: string;
    align?: string;
    span?: string;
};
export type OutlineReference = {
    kind: 'ref' | 'link';
    label: string;
    url: boolean;
    source: [number, number];
    target: [number, number];
};
type Outline = { available: boolean; entries: OutlineEntry[]; references: OutlineReference[] };
type Ports = Pick<
    EditorPorts,
    | 'current'
    | 'upToDate'
    | 'pending'
    | 'view'
    | 'mode'
    | 'activePane'
    | 'querying'
    | 'continuation'
    | 'busy'
    | 'queryOutline'
    | 'querySourceAt'
    | 'queryExplanation'
    | 'frame'
    | 'selectionKey'
    | 'changePublishing'
    | 'sourceComposition'
>;
const within = (range: [number, number], at: number) => range[0] <= at && at <= range[1];
export function createOutlinePanel(ports: Ports) {
    // A list's own numbering (LANGUAGE_12 §8), written in the header at the source caret: one
    // Source change, one Undo step; "As its styles say" removes it.
    const listChoice = $<HTMLSelectElement>('list-numbering'),
        listFormat = $<HTMLInputElement>('list-numbering-format');
    listChoice.addEventListener('change', () => {
        $('list-numbering-format-label').hidden = listChoice.value !== 'format';
    });
    // A bulleted list's own marker and marker gap (LANGUAGE_12 §6), likewise; empty removes it.
    for (const [button, input, key] of [
        ['list-marker-apply', 'list-marker', 'marker'],
        ['list-marker-gap-apply', 'list-marker-gap', 'marker-gap'],
    ] as const)
        $(button).addEventListener('click', () => {
            $('list-numbering-error').textContent = '';
            try {
                if (!ports.current || ports.activePane !== 'source')
                    throw Error('Put the source caret in a list header to set its options.');
                const selection = ports.view.state.selection.main;
                const changes = listMarkerChanges(
                    ports.view.state.doc.toString(),
                    selection.from,
                    selection.to,
                    key,
                    $<HTMLInputElement>(input).value,
                );
                if (changes.length) ports.view.dispatch({ changes, userEvent: 'input.list' });
            } catch (error) {
                $('list-numbering-error').textContent = String(error);
            }
        });
    $('list-numbering-form').addEventListener('submit', (event) => {
        event.preventDefault();
        $('list-numbering-error').textContent = '';
        try {
            if (!ports.current || ports.activePane !== 'source')
                throw Error('Put the source caret in a list header to choose its numbering.');
            const selection = ports.view.state.selection.main;
            const value = listChoice.value === 'format' ? listFormat.value : listChoice.value;
            const changes = listNumberingChanges(
                ports.view.state.doc.toString(),
                selection.from,
                selection.to,
                value,
            );
            if (changes.length) ports.view.dispatch({ changes, userEvent: 'input.numbering' });
        } catch (error) {
            $('list-numbering-error').textContent = String(error);
        }
    });
    const list = $('outline-list'),
        note = $('outline-note'),
        subject = $('semantic-subject'),
        placement = $('semantic-placement'),
        goto = $<HTMLButtonElement>('semantic-goto'),
        form = $<HTMLFormElement>('semantic-label-form'),
        input = $<HTMLInputElement>('semantic-label'),
        figureForm = $<HTMLFormElement>('semantic-figure-form'),
        figureWidth = $<HTMLInputElement>('figure-width'),
        figureHeight = $<HTMLInputElement>('figure-height'),
        figureAlt = $<HTMLInputElement>('figure-alt'),
        figureAnchor = $<HTMLSelectElement>('figure-anchor'),
        figureAlign = $<HTMLSelectElement>('figure-align'),
        figureSpan = $<HTMLSelectElement>('figure-span'),
        numberingForm = $<HTMLFormElement>('semantic-numbering-form'),
        numberingChoice = $<HTMLSelectElement>('semantic-numbering'),
        numberingFormat = $<HTMLInputElement>('semantic-numbering-format'),
        why = $<HTMLButtonElement>('semantic-why'),
        whyResult = $('semantic-why-result'),
        error = $('semantic-error');
    let outline: Outline = { available: false, entries: [], references: [] };
    let key = '',
        reading = false,
        refused = '',
        selectedKey = '',
        selectedFigure = -1,
        // The headings of one level, or the figures, whose `for:` style numbering is written.
        numberingTarget: { element: 'heading' | 'figure'; level: number } | null = null,
        nativeKey = '',
        nativeAt: number | null = null,
        locating = false;
    const currentKey = () =>
        ports.current ? ports.current.document + ':' + ports.current.revision : '';
    function reveal(entry: OutlineEntry, kind: 'target' | 'select' = 'select') {
        if (!ports.current || !ports.upToDate()) {
            error.textContent = 'Wait for current source before navigating.';
            return;
        }
        error.textContent = kind === 'target' ? '' : error.textContent;
        ports.mode('split');
        ports.view.dispatch({
            selection: { anchor: entry.reveal[0], head: entry.reveal[1] },
            effects: EditorView.scrollIntoView(entry.reveal[0], { y: 'center', x: 'start' }),
        });
        ports.activePane = 'source';
        ports.view.focus();
        describe();
    }
    function referTo(entry: OutlineEntry) {
        if (!ports.current || !ports.upToDate() || ports.pending.length) {
            error.textContent = 'Wait for current source before inserting a reference.';
            return;
        }
        const state = ports.view.state,
            caret = state.selection.main;
        try {
            if (!caret.empty) throw Error('Put the source caret where the reference belongs.');
            const taken = new Set(outline.entries.map((e) => e.label).filter(Boolean));
            const changes = targetReferenceChanges(
                state.doc.toString(),
                caret.head,
                entry.source,
                entry.label,
                entry.title || entry.kind,
                taken,
            );
            error.textContent = '';
            ports.view.dispatch({ changes, userEvent: 'input.vocabulary' });
            ports.activePane = 'source';
            ports.view.focus();
        } catch (failure) {
            error.textContent = `Reference refused: ${(failure as Error).message} Source is unchanged.`;
        }
    }
    function entryLabel(e: OutlineEntry) {
        // Its label as its numbering writes it: "1.2", "Figure 3", "Plate IV".
        const number = e.number;
        return [
            number,
            e.title ||
                (e.kind === 'figure'
                    ? e.alt || 'Figure'
                    : e.kind === 'table'
                      ? 'Table'
                      : 'Untitled'),
        ]
            .filter(Boolean)
            .join(' ');
    }
    function render() {
        list.replaceChildren();
        for (const e of outline.entries) {
            const li = document.createElement('li'),
                button = document.createElement('button');
            li.dataset.kind = e.kind;
            li.style.paddingInlineStart = `${(Math.max(1, e.level) - 1) * 8}px`;
            button.textContent = entryLabel(e);
            button.title = `${storyName(e.story)}${e.reading ? '' : ' (not in reading order)'}${e.label ? ` · id ${e.label}` : ''}`;
            button.dataset.reading = String(e.reading);
            button.addEventListener('click', () => reveal(e));
            li.append(button);
            if (!e.generated) {
                // A reference to it at the source caret; it gets an id first if it has none.
                const ref = document.createElement('button');
                ref.className = 'outline-ref';
                ref.textContent = 'Ref';
                ref.title = e.label
                    ? `Insert \\ref(${e.label}) at the source caret`
                    : 'Insert a reference at the source caret, writing an id on this first';
                ref.setAttribute('aria-label', `Reference ${entryLabel(e)}`);
                ref.addEventListener('click', () => referTo(e));
                li.append(ref);
            }
            list.append(li);
        }
        note.textContent = !outline.available
            ? 'Outline unavailable until the document declarations are valid.'
            : outline.entries.length
              ? ''
              : 'No headings or figures yet.';
    }
    /** A figure clicked on the page, by the story and index its paint names. */
    let figureFrame: Document | null = null;
    function followFigures(frame: Document | null) {
        if (frame === figureFrame || !frame) return;
        figureFrame = frame;
        frame.addEventListener('click', (event) => {
            /* Painted objects take no pointer events, so the place decides. */
            const painted = [...frame.querySelectorAll('[data-figure]')].find((figure) => {
                const box = figure.getBoundingClientRect();
                const { clientX: x, clientY: y } = event as MouseEvent;
                return x >= box.left && x <= box.right && y >= box.top && y <= box.bottom;
            });
            const [id, index] = (painted?.getAttribute('data-figure') ?? '').split(' ');
            const entry = outline.entries.filter((e) => e.kind === 'figure' && e.story === id)[
                Number(index)
            ];
            if (entry) reveal(entry);
        });
    }
    /** The innermost semantic owner under the current source selection. */
    function describe() {
        const at =
            ports.activePane === 'document' && nativeAt !== null
                ? nativeAt
                : ports.view.state.selection.main.from;
        const reference = outline.references.find((r) => within(r.source, at));
        const owner = outline.entries
            .filter((e) => within(e.source, at))
            .sort((a, b) => a.source[1] - a.source[0] - (b.source[1] - b.source[0]))[0];
        const target =
            reference && !reference.url
                ? (outline.entries.find((e) => e.label === reference.label) ?? null)
                : null;
        goto.hidden = !target;
        subject.textContent = reference
            ? reference.url
                ? `Link to ${ports.view.state.sliceDoc(...reference.target)}. External; opened from output only.`
                : target
                  ? `${reference.kind === 'ref' ? 'Reference' : 'Link'} to ${entryLabel(target)}`
                  : `${reference.kind === 'ref' ? 'Reference' : 'Link'} to missing id ${reference.label}`
            : owner
              ? `${owner.kind === 'figure' ? 'Figure' : owner.kind === 'table' ? 'Table' : `Heading level ${owner.level}`}: ${entryLabel(owner)}`
              : '';
        placement.textContent = owner
            ? `${owner.kind === 'heading' ? 'In' : 'Follows text in'} story ${storyName(owner.story)}${owner.reading ? '' : ', outside the reading order (no numbers, no outline entry in output)'}`
            : '';
        // A generated entry has no source of its own: Reveal goes to its call, nothing renames it.
        form.hidden = owner?.generated || (!owner?.label && owner?.kind !== 'figure');
        const next = owner?.label ?? '';
        if (selectedKey !== next) {
            selectedKey = next;
            input.value = next;
        }
        const figure =
            owner?.kind === 'figure'
                ? outline.entries.filter((e) => e.kind === 'figure').indexOf(owner)
                : -1;
        figureForm.hidden = figure < 0;
        {
            /* A field the user has edited keeps its text while this figure and its value are
             * unchanged (form_draft.ts). */
            selectedFigure = figure;
            const key = String(figure);
            writeField(figureWidth, key, owner?.width ?? '');
            writeField(figureHeight, key, owner?.height ?? '');
            writeField(figureAlt, key, owner?.alt ? JSON.parse(owner.alt) : '');
            // Unwritten, a figure stands above, at its column's start (LANGUAGE_12 §5).
            writeField(figureAnchor, key, owner?.anchor ?? 'above');
            writeField(figureAlign, key, owner?.align ?? 'start');
            // Unwritten, a figure spans no columns: its own column (LANGUAGE_12 §5).
            writeField(figureSpan, key, owner?.span ?? '');
        }
        // Numbering applies to every heading of the owner's level, or every figure (LANGUAGE_12 §8).
        // Tables number by `numbering:` on the table itself; no `for: \table` style yet.
        const counted =
            owner && !owner.generated && owner.kind !== 'table'
                ? {
                      element: owner.kind,
                      level: owner.kind === 'heading' ? owner.level : 0,
                  }
                : null;
        numberingForm.hidden = !counted;
        if (JSON.stringify(counted) !== JSON.stringify(numberingTarget)) {
            numberingTarget = counted;
            numberingChoice.value = '';
            numberingFormat.value = '';
            $('semantic-numbering-format-label').hidden = true;
            $('semantic-numbering-of').textContent = counted
                ? counted.element === 'heading'
                    ? `Numbering of level ${counted.level} headings`
                    : 'Numbering of figures'
                : 'Numbering';
        }
        goto.onclick = () => target && reveal(target, 'target');
    }
    numberingChoice.addEventListener('change', () => {
        $('semantic-numbering-format-label').hidden = numberingChoice.value !== 'format';
    });
    numberingForm.addEventListener('submit', (event) => {
        event.preventDefault();
        const current = ports.current;
        const value =
            numberingChoice.value === 'format' ? numberingFormat.value : numberingChoice.value;
        if (!current || !numberingTarget || !value) return;
        error.textContent = '';
        void ports
            .changePublishing(
                { kind: 'counter-style', ...numberingTarget, value },
                current.document,
                current.revision,
            )
            .catch(() => {
                error.textContent =
                    'Numbering refused: a format uses {n} (or {n:i}, {n:I}, {n:a}, {n:A}, {n:*}), {1} to {6} for the heading numbers, and no other braces. Source is unchanged.';
            });
    });
    form.addEventListener('submit', (event) => {
        event.preventDefault();
        const current = ports.current;
        if (!current || !input.value || input.value === selectedKey) return;
        error.textContent = '';
        void ports
            .changePublishing(
                selectedKey
                    ? { kind: 'label-rename', from: selectedKey, to: input.value }
                    : {
                          kind: 'figure-set',
                          figure: selectedFigure,
                          field: 'label',
                          value: input.value,
                      },
                current.document,
                current.revision,
            )
            .catch((reason: Error) => {
                // Another file's label in a book (LANGUAGE_12 §7): say so rather than blame the name.
                error.textContent = /In a book/.test(reason.message)
                    ? reason.message
                    : 'Rename refused: the new label must be a valid name not already declared or referenced. Source is unchanged.';
            });
    });
    figureForm.addEventListener('submit', (event) => {
        event.preventDefault();
        const current = ports.current;
        if (!current || selectedFigure < 0) return;
        const owner = outline.entries.filter((e) => e.kind === 'figure')[selectedFigure];
        const alt = owner.alt ? JSON.parse(owner.alt) : '';
        const changes = (
            [
                ['width', figureWidth.value, owner.width ?? ''],
                ['height', figureHeight.value, owner.height ?? ''],
                ['alt', figureAlt.value, alt],
                ['anchor', figureAnchor.value, owner.anchor ?? 'above'],
                ['align', figureAlign.value, owner.align ?? 'start'],
                ['span', figureSpan.value, owner.span ?? ''],
            ] as const
        ).filter(([, value, was]) => value !== was);
        error.textContent = '';
        void (async () => {
            // One property per Undo step; each write is its own checked source edit.
            for (const [field, value] of changes) {
                const live = ports.current!;
                await ports.changePublishing(
                    { kind: 'figure-set', figure: selectedFigure, field, value },
                    live.document,
                    live.revision,
                );
            }
        })().catch(() => {
            error.textContent =
                'Figure change refused: a size is one exact positive length such as 3in or 72pt (a bare image takes width or height, not both, and an artwork written directly takes none: it is its natural size); a figure is anchored above, at the top or bottom of its column, or in a margin, and aligned at the start, center or end (a margin note takes no align, span or caption); a span is all columns or 2 to 16 of them, and a written span is removed in Source. Source is unchanged.';
        });
    });
    const reasons: Record<string, string> = {
        'keep-with-next': 'moved so it stays with the next paragraph (keep-with-next)',
        orphans: 'moved so at least that many lines start the paragraph together (orphans)',
        widows: 'moved so at least that many lines end the paragraph together (widows)',
        'next-column': 'starts a new column because break-before says so',
        'next-frame': 'starts a new frame because break-before says so',
        'next-page': 'starts a new page because break-before says so',
        'next-left-page': 'starts the next left page because break-before says so',
        'next-right-page': 'starts the next right page because break-before says so',
        'region-full': 'the previous region had no room for this line',
        'region-ran-out': 'overset: the story ran past its last frame',
        'line-taller-than-region': 'overset: a line is taller than any text area of its pages',
        'flow-limit': 'overset: the paginate reached the most pages a page number can count',
        'search-exhausted': 'overset: the bounded paragraph search was exhausted',
    };
    /** Reveal a real source range; a link in an explanation grants nothing else. */
    function link(label: string, range: [number, number]) {
        const button = document.createElement('button');
        button.textContent = label;
        button.addEventListener('click', () => {
            ports.mode('split');
            ports.view.dispatch({
                selection: { anchor: range[0], head: range[1] },
                effects: EditorView.scrollIntoView(range[0], { y: 'center', x: 'start' }),
            });
            ports.activePane = 'source';
            ports.view.focus();
        });
        return button;
    }
    function explain(state: {
        events: {
            kind: string;
            reason: string;
            minimum: number;
            page: number | null;
            story: string;
            source: [number, number];
            cause?: [number, number];
        }[];
        paragraph?: {
            role: string;
            named: string;
            composition: {
                field: string;
                suppliers: { scope: string; source: [number, number] }[];
            }[];
            placement: { field: string; supplier: string; source?: [number, number] }[];
        };
    }) {
        const at =
            ports.activePane === 'document' && nativeAt !== null
                ? nativeAt
                : ports.view.state.selection.main.from;
        const events = state.events.filter((e) => within(e.source, at));
        whyResult.replaceChildren();
        const line = (text: string, ...links: HTMLElement[]) => {
            const p = document.createElement('p');
            p.textContent = text;
            p.append(...links);
            whyResult.append(p);
        };
        for (const e of events)
            line(
                `${e.page ? `Page ${e.page}: ` : ''}${reasons[e.reason] ?? e.reason}${e.minimum ? ` (${e.minimum} lines)` : ''}. `,
                ...(e.cause ? [link('Constraint source', e.cause)] : []),
            );
        if (!events.length)
            line('Nothing moved this paragraph: it continues where the previous text ended.');
        const paragraph = state.paragraph;
        if (paragraph) {
            if (paragraph.role || paragraph.named)
                line(
                    `${paragraph.role ? `Role ${paragraph.role}. ` : ''}${paragraph.named ? `Named style ${paragraph.named}.` : 'No named style.'}`,
                );
            for (const p of paragraph.placement)
                line(
                    `${p.field}: from ${p.supplier === 'role-default' ? 'the role default' : `style ${p.supplier}`}. `,
                    ...(p.source ? [link('Source', p.source)] : []),
                );
            for (const c of paragraph.composition)
                line(
                    `${c.field}: from ${c.suppliers.map((s) => s.scope).join(', overriding ')}. `,
                    link('Source', c.suppliers[0].source),
                );
        }
    }
    why.addEventListener('click', () => {
        const preview = ports.frame.contentWindow?.litrynPreview;
        const current = ports.current;
        error.textContent = '';
        if (!current || !ports.upToDate() || !preview) {
            error.textContent = 'Wait for current pages before asking why.';
            return;
        }
        const target = preview.commandSelection(preview.publication);
        void ports
            .queryExplanation(
                target,
                current.document,
                current.revision,
                preview.identity.publication,
            )
            .then((reply) => {
                if (reply.status || !reply.explanation) throw Error('refused');
                explain(JSON.parse(reply.explanation));
            })
            .catch(() => {
                error.textContent = 'No current publication can answer this yet.';
            });
    });
    /** Native carets answer through the checked reveal mapping, never from geometry. */
    function locateNative() {
        const preview = ports.frame.contentWindow?.litrynPreview;
        if (!preview || !ports.current || ports.activePane !== 'document' || locating) return;
        const wanted = currentKey() + ':' + ports.selectionKey();
        if (wanted === nativeKey) return;
        const edit = preview.commandSelection(preview.publication);
        const target = edit || preview.inspectionSelection(preview.publication);
        nativeKey = wanted;
        if (!target) {
            nativeAt = null;
            return;
        }
        locating = true;
        const { document, revision } = ports.current;
        void ports
            .querySourceAt(target, !edit, document, revision)
            .then((reply) => {
                nativeAt = reply.status || !reply.postSelection ? null : reply.postSelection.from;
                describe();
            })
            .catch(() => {
                nativeAt = null;
            })
            .finally(() => {
                locating = false;
            });
    }
    return {
        /** Reads the index once per source revision; never during pending input. */
        sync() {
            followFigures(
                globalThis.document?.querySelector?.<HTMLIFrameElement>('#native-frame')
                    ?.contentDocument ?? null,
            );
            if (
                !ports.current ||
                !ports.upToDate() ||
                ports.pending.length ||
                ports.sourceComposition
            )
                return;
            const wanted = currentKey();
            if (wanted === key) {
                locateNative();
                describe();
                return;
            }
            // A refused read waits for the next revision; every status change
            // must not query again, since each one holds the query turn others wait for.
            if (reading || wanted === refused) return;
            // The host has one query slot, and typed input in its continuation goes first;
            // the status after either ends asks again.
            if (ports.querying || ports.busy || ports.continuation.active) return;
            reading = true;
            const { document, revision } = ports.current;
            void ports
                .queryOutline(document, revision)
                .then((reply) => {
                    if (reply.status || !reply.outline) {
                        refused = wanted;
                        return;
                    }
                    if (currentKey() !== wanted) return;
                    outline = JSON.parse(reply.outline);
                    key = wanted;
                    render();
                    describe();
                })
                .catch(() => {
                    refused = wanted;
                })
                .finally(() => {
                    reading = false;
                });
        },
    };
}

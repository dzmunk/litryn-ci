import { EditorView } from '@codemirror/view';
import { $ } from './dom';
import { writeField } from './form_draft';
import type { ListOption, ReferenceTarget } from './commands/outline_commands';
import { elementTarget, storyName } from './protocol';
import type { EditorPorts } from './editor_ports';
import { Refusal, say } from './messages/say';

// Read-only navigation over the native semantic index. Ranges are revision-bound
// reveal positions: they grant no edit authority and nothing here inverts generated
// text. Every change goes through a checked native planner.
type OutlineEntry = {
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
type OutlineReference = {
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
    | 'showSource'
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
    | 'commands'
    | 'events'
>;
const within = (range: [number, number], at: number) => range[0] <= at && at <= range[1];
export function createOutlinePanel(ports: Ports) {
    // A page, frame, story or paginate a reference or link names (LANGUAGE §12).
    const elementOf = (label: string) => elementTarget(ports.current?.publishing, label);
    // A list's own numbering (LANGUAGE §8), written in the list round the caret, on the page or
    // in Source: one source change, one Undo step; "As its styles say" removes it.
    const listChoice = $<HTMLSelectElement>('list-numbering'),
        listFormat = $<HTMLInputElement>('list-numbering-format');
    listChoice.addEventListener('change', () => {
        $('list-numbering-format-label').hidden = listChoice.value !== 'format';
    });
    const listOption = async (option: ListOption) => {
        $('list-numbering-error').textContent = '';
        const outcome = await ports.commands.run('outline.list-option', option);
        if (outcome.kind === 'refused') $('list-numbering-error').textContent = outcome.reason;
    };
    // A bulleted list's own marker and marker gap (LANGUAGE §6), likewise; empty removes it.
    for (const [button, input, key] of [
        ['list-marker-apply', 'list-marker', 'marker'],
        ['list-marker-gap-apply', 'list-marker-gap', 'marker-gap'],
    ] as const)
        $(button).addEventListener('click', () => {
            void listOption({ key, value: $<HTMLInputElement>(input).value });
        });
    $('list-numbering-form').addEventListener('submit', (event) => {
        event.preventDefault();
        const value = listChoice.value === 'format' ? listFormat.value : listChoice.value;
        void listOption({ key: 'numbering', value });
    });
    const list = $('outline-list'),
        note = $('outline-note'),
        subject = $('semantic-subject'),
        placement = $('semantic-placement'),
        goto = $<HTMLButtonElement>('semantic-goto'),
        promote = $<HTMLButtonElement>('outline-promote'),
        demote = promote.nextElementSibling as HTMLButtonElement,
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
        locating = false,
        located = 0; // entries selected on the page: a caret's reading begun before is stale
    // A revision's generated entries are known once its pages are composed (after trust, too):
    // the publication is part of what was read.
    const currentKey = () =>
        ports.current
            ? ports.current.document +
              ':' +
              ports.current.revision +
              ':' +
              (ports.frame.contentWindow?.litrynPreview?.identity?.publication ?? '')
            : '';
    // The entry selected where the person works: on the page when it has the keyboard and a
    // place for it, else in Source. Source's selection follows either way: the entry's forms
    // below read it.
    function reveal(entry: OutlineEntry, kind: 'target' | 'select' = 'select') {
        if (!ports.current || !ports.upToDate()) {
            error.textContent = say('editor.still-updating');
            return;
        }
        error.textContent = kind === 'target' ? '' : error.textContent;
        select(entry.reveal);
        if (ports.activePane === 'document') {
            // The entry is the subject, not the caret the same click left in the page's text.
            located++;
            nativeKey = currentKey() + ':' + ports.selectionKey();
            nativeAt = entry.reveal[0];
            void ports.commands
                .run('outline.show', { from: entry.reveal[0], to: entry.reveal[1] })
                .then((outcome) => outcome.kind === 'refused' && inSource());
        } else inSource();
        describe();
    }
    const select = (range: readonly [number, number]) =>
        ports.view.dispatch({
            selection: { anchor: range[0], head: range[1] },
            effects: EditorView.scrollIntoView(range[0], { y: 'center', x: 'start' }),
        });
    // Source takes the keyboard (at `range`), unless the person moved to a field meanwhile.
    function inSource(range?: readonly [number, number]) {
        ports.showSource(true, false);
        if (range) select(range);
        ports.activePane = 'source';
        ports.events.emit('focus-source');
    }
    // What the forms describe: the page's caret while the page has the keyboard, else Source's.
    const subjectAt = () =>
        ports.activePane === 'document' && nativeAt !== null
            ? nativeAt
            : ports.view.state.selection.main.from;
    // A reference to the entry at the caret, on the page or in Source; it gets an id first if
    // it has none.
    async function referTo(entry: OutlineEntry) {
        const target: ReferenceTarget = {
            source: entry.source,
            label: entry.label,
            title: entry.title || entry.kind,
            taken: outline.entries.map((e) => e.label).filter(Boolean),
        };
        error.textContent = '';
        const outcome = await ports.commands.run('outline.reference', target);
        if (outcome.kind === 'refused') error.textContent = outcome.reason;
    }
    function entryLabel(e: OutlineEntry) {
        // Its label as its numbering writes it: "1.2", "Figure 3", "Plate IV".
        const kind =
            e.kind === 'figure' ? e.alt || 'Figure' : e.kind === 'table' ? 'Table' : 'Untitled';
        return [e.number, e.title || kind].filter(Boolean).join(' ');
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
                // A reference to it at the caret; it gets an id first if it has none.
                const ref = document.createElement('button');
                ref.className = 'outline-ref';
                ref.dataset.test = 'outline.reference';
                ref.textContent = 'Ref';
                ref.title = e.label
                    ? `Insert \\ref(${e.label}) at the caret`
                    : 'Insert a reference at the caret, writing an id on this first';
                ref.setAttribute('aria-label', `Reference ${entryLabel(e)}`);
                ref.addEventListener('click', () => void referTo(e));
                li.append(ref);
            }
            list.append(li);
        }
        note.textContent = !outline.available
            ? say('outline.unavailable')
            : outline.entries.length
              ? ''
              : say('outline.empty');
    }
    /** A figure clicked on the page, by the story and index its paint names. */
    let figureFrame: Document | null = null,
        clicked = '';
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
            // One clicked before the outline of the revision shown is read is shown once it is.
            clicked = painted?.getAttribute('data-figure') ?? '';
            if (key === currentKey()) showClicked();
        });
    }
    function showClicked() {
        const [id, index] = clicked.split(' ');
        clicked = '';
        const figures = outline.entries.filter((e) => e.kind === 'figure' && e.story === id);
        if (figures[Number(index)]) reveal(figures[Number(index)]);
    }
    /** The innermost semantic owner under the current source selection. */
    function describe() {
        const at = subjectAt();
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
                  : `${reference.kind === 'ref' ? 'Reference' : 'Link'} to ${elementOf(reference.label) ?? `missing id ${reference.label}`}`
            : owner
              ? `${owner.kind === 'figure' ? 'Figure' : owner.kind === 'table' ? 'Table' : `Heading level ${owner.level}`}: ${entryLabel(owner)}`
              : '';
        placement.textContent = owner
            ? `${owner.kind === 'heading' ? 'In' : 'Follows text in'} story ${storyName(owner.story)}${owner.reading ? '' : ', outside the reading order (no numbers, no outline entry in output)'}`
            : '';
        // Promote and Demote step the written heading under the caret, within levels 1 to 6.
        const level = owner?.kind === 'heading' && !owner.generated ? owner.level : 0;
        promote.disabled = level < 2;
        demote.disabled = !level || level > 5;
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
            // Unwritten, a figure stands above, at its column's start (LANGUAGE §5).
            writeField(figureAnchor, key, owner?.anchor ?? 'above');
            writeField(figureAlign, key, owner?.align ?? 'center');
            // Unwritten, a figure spans no columns: its own column (LANGUAGE §5).
            writeField(figureSpan, key, owner?.span ?? '');
        }
        // Numbering applies to every heading of the owner's level, or every figure (LANGUAGE §8).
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
                error.textContent = say('outline.numbering-refused', { n: '{n}' });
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
            .catch((reason: unknown) => {
                // Another file's label in a book (LANGUAGE §7): say so rather than blame the name.
                const book = say('refusals.tree-included');
                error.textContent =
                    reason instanceof Refusal && reason.message === book
                        ? book
                        : say('outline.rename-refused');
            });
    });
    figureForm.addEventListener('submit', (event) => {
        event.preventDefault();
        const current = ports.current;
        if (!current || selectedFigure < 0) return;
        const owner = outline.entries.filter((e) => e.kind === 'figure')[selectedFigure];
        const changes = (
            [
                ['width', figureWidth.value, owner.width ?? ''],
                ['height', figureHeight.value, owner.height ?? ''],
                ['alt', figureAlt.value, owner.alt ? JSON.parse(owner.alt) : ''],
                ['anchor', figureAnchor.value, owner.anchor ?? 'above'],
                ['align', figureAlign.value, owner.align ?? 'center'],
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
            error.textContent = say('outline.figure-refused');
        });
    });
    const reasons: Record<string, string> = {
        'keep-with-next': 'moved so it stays with the next paragraph (keep-with-next)',
        orphans: 'moved so at least that many lines start the paragraph together (orphans)',
        widows: 'moved so at least that many lines end the paragraph together (widows)',
        'keep-together': 'moved so its lines stand together in one column (keep-together)',
        'next-column': 'starts a new column because break-before says so',
        'next-frame': 'starts a new frame because break-before says so',
        'next-page': 'starts a new page because break-before says so',
        'next-left-page': 'starts the next left page because break-before says so',
        'next-right-page': 'starts the next right page because break-before says so',
        'region-full': 'the previous region had no room for this line',
        'region-ran-out': 'overset: the story ran past its last frame',
        'line-taller-than-region': 'overset: a line is taller than any text area of its pages',
        'flow-limit': 'overset: the paginate reached the most pages a page number can count',
    };
    /** Reveal a real source range; a link in an explanation grants nothing else. */
    function link(label: string, range: [number, number]) {
        const button = document.createElement('button');
        button.textContent = label;
        button.addEventListener('click', () => inSource(range));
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
        const at = subjectAt();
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
            error.textContent = say('editor.still-updating');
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
                error.textContent = say('outline.why-refused');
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
        const { document, revision } = ports.current,
            turn = located;
        void ports
            .querySourceAt(target, !edit, document, revision)
            .catch(() => null)
            .then((reply) => {
                if (turn !== located) return;
                nativeAt = reply?.status || !reply?.postSelection ? null : reply.postSelection.from;
                describe();
            })
            .finally(() => {
                locating = false;
            });
    }
    return {
        /** Reads the index once per source revision and publication; never during pending
         * input. */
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
                    showClicked();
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

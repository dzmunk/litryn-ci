import { EditorView } from '@codemirror/view';
import { $ } from './dom';
import { writeField } from './ui/kit/form_draft';
import type { ReferenceTarget } from './commands/outline_commands';
import { elementTarget, storyName } from './protocol';
import type { EditorPorts } from './editor_ports';
import { ChangeRefused } from './core/session_publishing';
import { figureChanges, figureShown } from './edits/figure_settings';
import { entryLabel, type Outline, type OutlineEntry } from './edits/outline_entries';
import { refusal, Refusal, say, shown } from './messages/say';
import { outlineReading, shownKey } from './ui/pages/outline_reading';
import type { OutlineTree } from './ui/pages/outline_tree';
import { whenShown } from './ui/kit/dom';
import { loadPart } from './state/code_parts';

// Native outline ranges only reveal their source revision. Only checked planners edit it.
export type OutlinePorts = Pick<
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
    | 'store'
>;
const within = (range: [number, number], at: number) => range[0] <= at && at <= range[1];
export function createOutlinePanel(ports: OutlinePorts) {
    // A page, frame, story or paginate a reference or link names (LANGUAGE §12).
    const elementOf = (id: string) => elementTarget(ports.store.get().model.publishing?.graph, id);
    const note = $('outline-note'),
        subject = $('semantic-subject'),
        placement = $('semantic-placement'),
        goto = $<HTMLButtonElement>('semantic-goto'),
        promote = $<HTMLButtonElement>('outline-promote'),
        demote = promote.nextElementSibling as HTMLButtonElement,
        form = $<HTMLFormElement>('semantic-label-form'),
        input = $<HTMLInputElement>('semantic-label'),
        figureForm = $<HTMLFormElement>('semantic-figure-form'),
        figureFields = {
            width: $<HTMLInputElement>('figure-width'),
            height: $<HTMLInputElement>('figure-height'),
            alt: $<HTMLInputElement>('figure-alt'),
            anchor: $<HTMLSelectElement>('figure-anchor'),
            align: $<HTMLSelectElement>('figure-align'),
            span: $<HTMLSelectElement>('figure-span'),
        },
        numberingForm = $<HTMLFormElement>('semantic-numbering-form'),
        numberingChoice = $<HTMLSelectElement>('semantic-numbering'),
        numberingFormat = $<HTMLInputElement>('semantic-numbering-format'),
        why = $<HTMLButtonElement>('semantic-why'),
        whyResult = $('semantic-why-result'),
        error = $('semantic-error');
    // The tree loads when the Outline first shows: a first view on another tab never fetches it.
    let list: OutlineTree | null = null;
    const mountTree = async () => {
        const { outlineTree } = await loadPart(() => import('./ui/pages/outline_tree'));
        list = outlineTree({
            choose: (i) => void reveal(outline.entries[i]!),
            reveal: (i) => void reveal(outline.entries[i]!, false),
            refer: (i) => void referTo(outline.entries[i]!),
        });
        note.before(list.element);
        // Until an outline is read there is nothing to show, and the source view may not be made.
        if (!reading.read()) return;
        render();
        describe();
    };
    whenShown($('outline-panel'), mountTree);
    let outline: Outline = { available: false, entries: [], references: [] };
    const reading = outlineReading(ports, (read) => {
        outline = read;
        render();
        describe();
        showClicked();
    });
    let selectedKey = '',
        selectedFigure = -1,
        // The headings of one level, or the figures, whose `for:` style numbering is written.
        numberingTarget: { element: 'heading' | 'figure'; level: number } | null = null,
        nativeKey = '',
        nativeAt: number | null = null,
        locating = false,
        located = 0, // entries selected on the page: a caret's reading begun before is stale
        pressed = 0; // entries pressed: one that still waits gives way to the next
    const refuse = (why: unknown) => void (error.textContent = shown(why));
    // The entry selected where the person works: on the page when it has the keyboard and a
    // place for it, else in Source. Source's selection follows either way: the entry's forms
    // below read it. Pressed while a change is on its way, it is selected once that has landed.
    async function reveal(entry: OutlineEntry, page = ports.activePane === 'document') {
        const turn = ++pressed,
            find = reading.finds(entry);
        let at = null as readonly [number, number] | null;
        error.textContent = '';
        async function found() {
            const now = await find();
            if (turn !== pressed) return (at = null);
            at = now.reveal;
            if (page) {
                // The entry is the subject, not the caret the same click left in the page's text.
                select(at);
                located++;
                nativeKey = shownKey(ports) + ':' + ports.selectionKey();
                nativeAt = at[0];
            } else inSource(at);
            describe();
            return at;
        }
        if (!page) return void (await found().catch(refuse));
        const outcome = await ports.commands.run('outline.show', found);
        if (outcome.kind !== 'refused' || turn !== pressed) return;
        if (at) inSource(at);
        else error.textContent = outcome.reason;
    }
    const select = (range: readonly [number, number]) =>
        ports.view.dispatch({
            selection: { anchor: range[0], head: range[1] },
            effects: EditorView.scrollIntoView(range[0], { y: 'center', x: 'start' }),
        });
    // Source takes the keyboard at `range`, unless the person moved to a field meanwhile.
    function inSource(range: readonly [number, number]) {
        ports.showSource(true, false);
        select(range);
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
        const find = reading.finds(entry);
        const target = async (): Promise<ReferenceTarget> => {
            const { source, label, title, kind } = await find();
            const taken = outline.entries.map((e) => e.label).filter(Boolean);
            return { source, label, title: title || kind, taken };
        };
        error.textContent = '';
        const outcome = await ports.commands.run('outline.reference', target);
        if (outcome.kind === 'refused') error.textContent = outcome.reason;
    }
    function render() {
        list?.show(outline.entries.map((e) => ({ ...e, label: entryLabel(e) })));
        note.textContent = !outline.available
            ? say('outline.unavailable')
            : outline.entries.length
              ? ''
              : say('outline.empty');
    }
    /** A figure clicked on the page, by its story and index, shown once the page is up to date. */
    let clicked = '';
    function showClicked() {
        const [id, index] = clicked.split(' ');
        clicked = '';
        const figures = outline.entries.filter(
            (e) => e.kind === 'figure' && !e.pictureless && e.story === id,
        );
        if (figures[Number(index)]) void reveal(figures[Number(index)]!);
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
        list?.highlight(owner ? outline.entries.indexOf(owner) : null);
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
        figureForm.hidden = figure < 0 || !!owner?.pictureless;
        {
            /* A field the user has edited keeps its text while this figure and its value are
             * unchanged (form_draft.ts). */
            selectedFigure = figure;
            const values = figureShown(owner ?? {});
            for (const field of Object.keys(values) as (keyof typeof values)[])
                writeField(figureFields[field], String(figure), values[field]);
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
        goto.onclick = () => target && void reveal(target);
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
        const { width, height, alt, anchor, align, span } = figureFields;
        const changes = figureChanges(owner, {
            width: width.value,
            height: height.value,
            alt: alt.value,
            anchor: anchor.value,
            align: align.value,
            span: span.value,
        });
        error.textContent = '';
        void (async () => {
            // One property per Undo step; each write is its own checked source edit.
            for (const change of changes) {
                const live = ports.current!;
                await ports.changePublishing(
                    { kind: 'figure-set', figure: selectedFigure, ...change },
                    live.document,
                    live.revision,
                );
            }
        })().catch((reason: unknown) => {
            error.textContent =
                reason instanceof Refusal && !(reason instanceof ChangeRefused)
                    ? reason.message
                    : say('outline.figure-refused');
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
    async function explained() {
        await reading.settled();
        const preview = ports.frame.contentWindow!.litrynPreview!;
        const { document, revision } = ports.current!;
        const reply = await ports
            .queryExplanation(
                preview.commandSelection(preview.publication),
                document,
                revision,
                preview.identity.publication,
            )
            .catch(() => null);
        if (!reply || reply.status || !reply.explanation) throw refusal('outline.why-refused');
        explain(JSON.parse(reply.explanation));
    }
    why.addEventListener('click', () => {
        error.textContent = '';
        void explained().catch(refuse);
    });
    /** Native carets answer through the checked reveal mapping, never from geometry. */
    function locateNative() {
        const preview = ports.frame.contentWindow?.litrynPreview;
        if (!preview || !ports.current || ports.activePane !== 'document' || locating) return;
        const wanted = shownKey(ports) + ':' + ports.selectionKey();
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
        /** A figure clicked on the page (`story index`, outline_mount.ts), or none (`clicked`). */
        figureClicked(figure: string) {
            clicked = figure;
            if (reading.current()) showClicked();
        },
        /** Follows the caret on the outline shown, or reads that of what the page shows now. */
        sync() {
            if (!reading.current()) return reading.sync();
            if (clicked) showClicked();
            locateNative();
            describe();
        },
    };
}

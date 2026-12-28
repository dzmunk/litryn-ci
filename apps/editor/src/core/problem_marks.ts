// The problem marks over the page (LANGUAGE "Problems and their stand-ins"): each problem standing
// in is boxed in the problem colour on the page's own mark layer, never in output. While the
// person types, a mark touching the caret (the page's, or Source's) waits for the editor's typing
// rest (core/typing_rest.ts), which a caret move or a pointer press gives at once; the others show
// at once, and the stand-in itself composes at once. A problem no text stands in for (a left-out
// object, a paragraph set without what it could not take) is marked by the box its record gives.
// Clicking a mark offers its problems as the Problems list shows them, with what acts on each.
import type { ChangeSpec, Text } from '@codemirror/state';
import type { DeclaredCommand } from '../edits/command_schema';
import type { MarkBox } from '../native_bridge';
import type { Problem } from '../protocol';
import type { ProblemActions } from '../ui/shell/problem_item';
import { foundIn, loadProblemTexts } from './problem_names';
import type { TypingRest } from './typing_rest';

/** The view a mark's problems are offered in (ui/canvas/problem_popover.ts). */
export interface ProblemOffer {
    /** Offers `problems` at client point (`left`, `top`) of the editor's window; the ones offered
     * there already, with more to offer, again. */
    show(problems: readonly Problem[], acts: ProblemActions, left: number, top: number): void;
    close(): void;
    /** Whether a node lies in the offer, where a pointer press keeps it open. */
    contains(node: Node | null): boolean;
}

interface ProblemMarksDeps {
    frame(): HTMLIFrameElement;
    /** The editor's one typing rest: marks at the caret wait for it. */
    rest: TypingRest;
    /** The current publication's problems, errors and warnings. */
    problems(): readonly Problem[];
    /** Whether the pages show the current revision, the one `problems` and `source` hold. */
    upToDate(): boolean;
    source: {
        doc(): Text;
        text(): string;
        /** The text's atoms, three numbers each (unit, first byte, length): each a unit standing
         * for its bytes. */
        atoms(): readonly number[];
        selection(): { from: number; to: number };
        edit(changes: ChangeSpec, caret: number | undefined, userEvent: string): void;
    };
    /** Whether Source has the keyboard. */
    sourceFocused(): boolean;
    /** Shows a range of the source in Source. */
    revealSource(from: number, to: number): void;
    /** Moves the page's own object whose call starts at a place back onto its page. */
    ontoPage(from: number): void;
    /** The commands the document and its libraries declare, for close names; `redraw` runs once
     * they are known where they are not yet. */
    declared(redraw: () => void): readonly DeclaredCommand[];
    /** The session's document and revision (`document:revision`), or null with no publication:
     * what an offer of their problems is bound to. */
    revision(): string | null;
    /** Whether the page's marks stand for the source: the pages show the current publication and
     * no page input waits, as a click on a mark needs. */
    marksCurrent(): boolean;
    loadOffer(): Promise<ProblemOffer>;
    report(error: unknown): void;
}

export interface ProblemMarks {
    /** Draws the current publication's marks, holding those at the caret while typing; a
     * publication's once. */
    draw(): void;
    /** The page's mark at UTF-8 range `invocation` was clicked at client point (`x`, `y`) of the
     * page's window: its problems and their fixes are offered there. */
    open(invocation: readonly [number, number], x: number, y: number): Promise<void>;
}

/** The problems a mark over the source's byte range `invocation` stands for. */
function marked(deps: ProblemMarksDeps, text: string, invocation: readonly [number, number]) {
    const atoms = deps.source.atoms(),
        from = utf16Offset(text, invocation[0], atoms),
        to = utf16Offset(text, invocation[0] + invocation[1], atoms);
    return deps
        .problems()
        .filter((p) => p.code < 4000 && p.from <= to && p.to >= from)
        .sort((a, b) => a.from - b.from || a.code - b.code);
}

/** Whether `problems` lists `problem`: its code, range and note. */
const listed = (problems: readonly Problem[], problem: Problem) =>
    problems.some(
        (p) =>
            p.code === problem.code &&
            p.from === problem.from &&
            p.to === problem.to &&
            (p.note ?? '') === (problem.note ?? ''),
    );

/** The UTF-8 offset of each UTF-16 offset in `offsets` within `text`, as encoding `text` up to it
 * gives, in one pass over `text` in the offsets' order: a surrogate pair counts its four bytes three
 * at its first unit and one at its second, so an offset between them counts the lone first unit's
 * replacement character, and a lone surrogate counts three. The unit of each of `atoms` (unit,
 * first byte, length; core/source_atoms.ts) counts its own bytes. An offset past the end is the
 * end. */
export function utf8Offsets(
    text: string,
    offsets: readonly number[],
    atoms: readonly number[] = [],
): Map<number, number> {
    const sorted = [...new Set(offsets)].sort((a, b) => a - b),
        out = new Map<number, number>();
    let i = 0,
        bytes = 0,
        atom = 0;
    for (const at of sorted) {
        const end = Math.min(at, text.length);
        for (; i < end; i++) {
            const unit = text.charCodeAt(i);
            // An atom's unit stands for its own bytes.
            if (atom < atoms.length && atoms[atom] === i) {
                bytes += atoms[atom + 2];
                atom += 3;
                continue;
            }
            bytes +=
                unit < 0x80
                    ? 1
                    : unit < 0x800
                      ? 2
                      : unit >= 0xdc00 && unit < 0xe000 && i > 0 && isHigh(text.charCodeAt(i - 1))
                        ? 1
                        : 3;
        }
        out.set(at, bytes);
    }
    return out;
}

const isHigh = (unit: number) => unit >= 0xd800 && unit < 0xdc00;

/** The UTF-16 offset in `text` of the byte offset `byte` (the page's source ranges), as `utf8Offsets`
 * counts. */
export function utf16Offset(text: string, byte: number, atoms: readonly number[] = []) {
    let bytes = 0,
        i = 0,
        atom = 0;
    while (i < text.length && bytes < byte) {
        // An atom's unit stands for its own bytes.
        if (atom < atoms.length && atoms[atom] === i) {
            bytes += atoms[atom + 2];
            atom += 3;
            i++;
            continue;
        }
        const point = text.codePointAt(i)!;
        bytes += point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
        i += point > 0xffff ? 2 : 1;
    }
    return i;
}

/** The boxes of `problems` no text stands in for, each with its source's byte range: `text`'s
 * UTF-8, each of its `atoms` (core/source_atoms.ts) its own bytes. */
export function markBoxes(
    problems: readonly Problem[],
    text: string,
    atoms: readonly number[] = [],
): MarkBox[] {
    const marked = problems.filter((p) => p.mark && p.code < 4000),
        utf8 = utf8Offsets(
            text,
            marked.flatMap((p) => [p.from, p.to]),
            atoms,
        );
    return marked.map((p) => {
        const start = utf8.get(p.from)!;
        return { ...p.mark!, invocation: [start, utf8.get(p.to)! - start] as [number, number] };
    });
}

/** Listen for presses and Escape once per document, including the preview. */
function watch(
    watched: WeakSet<Document>,
    doc: Document,
    pressed: (event: Event) => void,
    cancel: () => void,
) {
    if (watched.has(doc)) return;
    watched.add(doc);
    // Retire the last offer before the preview handles this press and opens a new one.
    doc.addEventListener('pointerdown', pressed, true);
    doc.addEventListener('keydown', (event) => {
        if (event.key === 'Escape' && !event.isComposing) cancel();
    });
}

/** What acts on the problems a mark offers, found in the source now: each closes the offer
 * first. */
function marksActions(
    deps: ProblemMarksDeps,
    current: () => boolean,
    close: () => void,
): Omit<ProblemActions, 'declared'> {
    const doc = deps.source.doc();
    return {
        ...foundIn(doc),
        current: () => current() && deps.source.doc() === doc,
        show(problem) {
            close();
            deps.revealSource(problem.from, problem.to);
        },
        fix(fix) {
            close();
            deps.source.edit(fix.change, fix.caret, 'input.fix');
        },
        ontoPage(from) {
            close();
            deps.ontoPage(from);
        },
    };
}

// Loading a mark's controls may outlast the press, or even the document. Bind the request and
// every action on its result to the document and revision it was made on and to the problems it
// offers: another publication of that revision (a completion, a render, project files changed)
// leaves it open while each of them is still listed, and one that clears any closes it.
function markOffers(deps: ProblemMarksDeps) {
    let offer: ProblemOffer | undefined;
    let loading: Promise<ProblemOffer> | undefined;
    let active: (() => boolean) | undefined;
    function close() {
        active = undefined;
        offer?.close();
    }
    async function open(invocation: readonly [number, number], x: number, y: number) {
        close();
        const revision = deps.revision();
        if (revision === null || !deps.marksCurrent()) return;
        let shown: readonly Problem[] = [];
        const current = (): boolean =>
            active === current &&
            deps.revision() === revision &&
            shown.every((problem) => listed(deps.problems(), problem));
        active = current;
        try {
            offer ??= await (loading ??= deps.loadOffer());
            await loadProblemTexts().catch(() => undefined); // said by their codes without them
            if (!current()) return;
            const acts = marksActions(deps, current, close);
            shown = marked(deps, acts.text, invocation);
            if (!shown.length) return close();
            const frame = deps.frame().getBoundingClientRect(),
                left = Math.round(frame.left + x),
                top = Math.round(frame.top + y + 12);
            const draw = () => {
                const declared = deps.declared(draw);
                if (current()) offer!.show(shown, { ...acts, declared }, left, top);
            };
            draw();
        } catch (error) {
            loading = undefined;
            if (current()) {
                close();
                deps.report(error);
            }
        }
    }
    return {
        open,
        close,
        outside(target: Node | null) {
            if (active && !offer?.contains(target)) close();
        },
        refresh() {
            if (active && !active()) close();
        },
    };
}

export function createProblemMarks(deps: ProblemMarksDeps): ProblemMarks {
    const offers = markOffers(deps);
    // The publication drawn, and the boxes drawn on it once its problems were the current ones.
    let drawn = '',
        boxesFor = '',
        boxes: MarkBox[] = [];
    const watched = new WeakSet<Document>();
    deps.rest.onRest(() => draw(true));
    // A pointer press moves the caret: typing rests at once.
    const pressed = (event: Event) => {
        if (deps.rest.typing) deps.rest.typed('move');
        offers.outside(event.target as Node | null);
    };
    // Source's caret as a byte offset, which the page's ranges use: only while Source has the
    // keyboard, and asked only when a mark could touch it.
    const sourceCaret = () => {
        if (!deps.sourceFocused()) return null;
        const head = deps.source.selection().to;
        return utf8Offsets(deps.source.text(), [head], deps.source.atoms()).get(head)!;
    };
    // A publication's marks are drawn once, again once its problems are the current ones (whose
    // boxes it then draws), and again when typing rests.
    function draw(again = false) {
        const frame = deps.frame(),
            win = frame.contentWindow;
        // The editor's presses, watched from its first publication on.
        offers.refresh();
        watch(watched, frame.ownerDocument, pressed, offers.close);
        const preview = win?.litrynPreview;
        if (!win || !preview?.problemMarks) return;
        const publication = preview.publication,
            fresh = drawn !== publication,
            known = deps.upToDate() && boxesFor !== publication;
        if (!again && !fresh && !known) return;
        if (fresh) boxes = [];
        if (known) {
            boxes = markBoxes(deps.problems(), deps.source.text(), deps.source.atoms());
            boxesFor = publication;
        }
        drawn = publication;
        // The page's presses reach its own document.
        watch(watched, win.document, pressed, offers.close);
        preview.problemMarks(publication, deps.rest.typing, sourceCaret, boxes);
    }
    return {
        draw: () => draw(),
        open: offers.open,
    };
}

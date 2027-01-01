// A document's problems, however many it has (EDITOR_APP "Problems"): drawn in blocks near the
// view, each asked about as it comes there. Every other block is an empty list as high as its rows
// were, or as those of the first drawn were, so the whole scrolls as if it were drawn. While the
// source changes the rows stand, and act on nothing until their problems are told again.
import type { Problem, ProblemDetails } from '../../protocol';
import { make } from '../kit/dom';
import { keyedRows } from '../kit/steady';
import { type ProblemActions, problemItem, refreshItem } from './problem_item';

/** How many problems are drawn together. */
const BLOCK = 32;

/** What acts on the problems listed, and says what more there is to say of each. */
export interface ListActions extends ProblemActions {
    details(problems: readonly Problem[]): Promise<readonly ProblemDetails[]>;
}

interface Listed {
    readonly problem: Problem;
    readonly details: ProblemDetails;
    readonly acts: ProblemActions;
}
interface Block {
    readonly list: HTMLUListElement;
    readonly draw: (rows: readonly Listed[]) => void;
    rows: readonly Listed[];
    near: boolean;
}

/** A block's rows in `list`, each kept as long as its problem is there. */
const rowsIn = (list: HTMLUListElement) =>
    keyedRows<Listed>(list, {
        key: ({ problem }) => String(problem.key),
        make: ({ problem, details, acts }) => problemItem(problem, details, acts),
        refresh: (row, _was, { problem, details, acts }) =>
            refreshItem(row, problem, details, acts),
    });

/** How high each problem of a list that is not drawn is taken to be (problem_item.css). */
const HEIGHT = '--problem-height';
const setHeight = ({ style }: HTMLElement, height: number) =>
    style.setProperty(HEIGHT, `${height}px`);

export class ProblemList {
    private problems: readonly Problem[] = [];
    private acts: ListActions | null = null;
    private readonly blocks: Block[] = [];
    private readonly byList = new WeakMap<Element, Block>();
    private readonly watch: IntersectionObserver;
    /** Nothing of the list is drawn since it came into view. */
    private unseen = true;
    /** What waits until something is. */
    private drawn = () => {};

    /** Lists problems in `host`, which `scroller` scrolls. */
    constructor(
        private readonly host: HTMLElement,
        scroller: HTMLElement,
    ) {
        this.watch = new IntersectionObserver((seen) => this.seen(seen), {
            root: scroller,
            rootMargin: '100% 0px',
        });
    }

    /** Lists `problems`, which `acts` acts on. Those shown stay, as they were last told of, until
     * they are again. Done once those in view are drawn; until then `host` says that it is listing
     * (`data-listing`), for what stands with it moves while they come. */
    show(problems: readonly Problem[], acts: ListActions): Promise<void> {
        this.problems = problems;
        this.acts = acts;
        const count = Math.ceil(problems.length / BLOCK),
            known = new Map(this.blocks.flatMap(({ rows }) => rows.map((r) => [r.problem.key, r])));
        for (const { list } of this.blocks.splice(count)) {
            this.watch.unobserve(list);
            list.remove();
        }
        while (this.blocks.length < count) this.add();
        this.blocks
            .at(-1)
            ?.list.style.setProperty('--problems', String(problems.length - (count - 1) * BLOCK));
        const near = this.blocks.filter((block) => block.near);
        for (const block of near)
            this.draw(
                block,
                this.of(block).flatMap((problem) => {
                    const was = known.get(problem.key);
                    return was ? [{ problem, details: was.details, acts }] : [];
                }),
            );
        void this.describe(near);
        if (this.mark()) return new Promise((drawn) => (this.drawn = drawn));
        return Promise.resolve();
    }

    /** Says on `host` whether it is listing. */
    private mark() {
        return this.host.toggleAttribute('data-listing', this.unseen && this.blocks.length > 0);
    }

    private add() {
        const list = make('ul', 'problem-item__list');
        this.blocks.at(-1)?.list.style.setProperty('--problems', String(BLOCK));
        const block = { list, draw: rowsIn(list), rows: [], near: false };
        this.blocks.push(block);
        this.byList.set(list, block);
        this.host.append(list);
        this.watch.observe(list);
    }

    /** The problems `block` lists. */
    private of(block: Block) {
        const from = this.blocks.indexOf(block) * BLOCK;
        return this.problems.slice(from, from + BLOCK);
    }

    private draw(block: Block, rows: readonly Listed[]) {
        block.rows = rows;
        block.draw(rows);
        // Taken from the first drawn only: another guess would move what is in view.
        if (!rows.length || this.host.style.getPropertyValue(HEIGHT)) return;
        const { height } = block.list.getBoundingClientRect();
        if (height) setHeight(this.host, height / rows.length);
    }

    /** Draws `blocks` once what there is to say of their problems is told. */
    private async describe(blocks: readonly Block[]) {
        const { problems, acts } = this,
            asked = blocks.map((block) => this.of(block));
        if (!acts || !blocks.length) return;
        // Without an answer (the source changes, the host is gone) the rows stand as they are.
        const told = await acts.details(asked.flat()).catch(() => null);
        if (problems !== this.problems || acts !== this.acts) return;
        let at = 0;
        blocks.forEach((block, i) => {
            if (!told) return;
            const rows = asked[i]!.map((problem) => ({ problem, details: told[at++]!, acts }));
            if (block.near) this.draw(block, rows);
        });
        if (!blocks.some(({ near }) => near)) return;
        this.unseen = false;
        this.mark();
        this.drawn();
    }

    private seen(entries: readonly IntersectionObserverEntry[]) {
        const come: Block[] = [];
        for (const { target, isIntersecting, boundingClientRect } of entries) {
            const block = this.byList.get(target)!;
            // One that has the keyboard stays, wherever it stands.
            block.near = isIntersecting || target.contains(document.activeElement);
            if (isIntersecting) come.push(block);
            else if (!block.near && block.rows.length) this.leave(block, boundingClientRect.height);
        }
        void this.describe(come);
    }

    /** `block` keeps the height it had, unless the whole list is out of sight. */
    private leave(block: Block, height: number) {
        if (height) setHeight(block.list, height / block.rows.length);
        else this.unseen = true;
        this.draw(block, []);
        this.mark();
    }
}

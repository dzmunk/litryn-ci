// Objects written in text as the page's Properties and toolbar read them, and a shell to show them
// in: a shape standing free, one drawing its default outline, a visual command's call and an image
// in their lines, a figure, a line. `ran` records what a field asks for.
import { createEvents } from '../state/events';
import { initialState, type Outcome, type TextObject } from '../state/slices';
import { createStore } from '../state/store';
import type { KitChoice } from '../ui/kit/dropdown';
import type { UiContext } from '../ui/shell/context';

export const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
// A frame drawn, then a turn: what a change of focus waits for (an inert part loses it then).
export const drawn = () =>
    new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve, 0)));

export const rect: TextObject = {
    story: 'body',
    figure: 0,
    page: 0,
    command: 'rectangle',
    free: true,
    inLine: false,
    align: 'center',
    sized: true,
    outlined: false,
    source: [0, 60],
    options: [
        ['anchor', 'free', 12],
        ['x', '9pt', 21],
        ['width', '1in', 30],
        ['fill', 'rust', 40],
        ['stroke', '#c80010', 50],
    ],
};
// As it is drawn: no paint, its default outline in force.
export const plain: TextObject = { ...rect, figure: 2, outlined: true, options: [] };
// A visual command's call in its line, which takes no option of its own but where it stands.
export const call: TextObject = {
    ...rect,
    figure: 1,
    command: 'beacon',
    free: false,
    inLine: true,
    sized: false,
    options: [],
};

export const figure: TextObject = {
    ...rect,
    figure: 6,
    command: 'figure',
    free: false,
    options: [['align', 'end', 14]],
    picture: {
        command: 'image',
        options: [
            ['width', '2in', 40],
            ['alt', '"The river"', 50],
        ],
    },
};

// An image in its line: one length sizes it, and its text says what it shows.
export const image: TextObject = {
    ...rect,
    figure: 7,
    command: 'image',
    free: false,
    inLine: true,
    options: [
        ['width', '2in', 20],
        ['alt', '"A \\"tug\\""', 30],
    ],
};

// A line standing free: it runs to its end, and has no width or height of its own.
export const line: TextObject = {
    ...rect,
    figure: 3,
    command: 'line',
    options: [
        ['anchor', 'free', 6],
        ['x', '72pt', 15],
        ['y', '9pt', 24],
        ['to', '(x: 144pt, y: 36pt)', 33],
    ],
};

// One with right angles and a label.
export const turned: TextObject = {
    ...line,
    figure: 4,
    labelled: true,
    options: [
        ['to', '(x: 144pt, y: 36pt)', 33],
        ['route', 'elbow', 60],
        ['label-at', '20%', 75],
    ],
};

/** Document 1 at revision 4, those objects read under its publication p. */
function opened() {
    const state = initialState();
    const key = { document: '1', revision: '4', publication: 'p' };
    const styles = [{ id: '#document' }, { id: 'small' }];
    const values = [{ id: 'rust', spelled: '#b45028' }];
    return createStore({
        ...state,
        session: { ...state.session, document: '1', revision: '4' },
        publication: { ...state.publication, id: 'p' },
        model: {
            ...state.model,
            publishing: {
                key,
                graph: { outcome: 0, values, styles, pages: [{ id: '@page1' }] } as never,
            },
            textObjects: { key, objects: [rect, call, plain, figure, image, line, turned] },
        },
    });
}

export function setup(answer: Outcome) {
    const { store, writers } = opened();
    const { selection } = writers;
    const ran: unknown[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push([id, arg]);
                await settle();
                return answer;
            },
            spec: (id: string) => ({ label: id }),
            title: (id: string) => id,
            present: (id: string) => ({ label: id, shortcut: '', disabled: '', title: id }),
        },
    } as unknown as UiContext;
    const select = (o: TextObject) =>
        selection.set({
            subject: {
                kind: 'in-text',
                key: `${o.story} ${o.figure}`,
                what: o.command,
                page: 1,
                publication: 'p',
            },
        });
    return { ui, ran, select, writers };
}

export const field = (root: HTMLElement, test: string) =>
    root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
export const control = (root: HTMLElement, test: string) =>
    field(root, test).querySelector<HTMLInputElement | KitChoice>(
        'input, textarea, .kit-dropdown__trigger',
    )!;

/** The options written so far, each `name: value` as sent. */
export const sent = (ran: unknown[]) =>
    ran.map((each) => {
        const [, { key, name, value }] = each as [string, Record<string, string>];
        return `${key} ${name}: ${value}`;
    });

// The status bar: the problems light and count, the page between Previous and Next Page, the
// caret's place in the source (while the Source pane is open), the tool's hint, then the engine
// when it needs attention, Local recovery where the browser owns the page, Fit Page and the zoom.
// The save state stands beside the document's name in the menu bar. Each item is a button only where it does something. The encoding, the line ending and
// the document's kind are in File › Document Info…. Texts the legacy owners still write while
// they type or render (page, caret position, a flow or capacity warning, progress) are spans they
// reach by id until the store holds them; everything else renders from the store.
import './status_bar.css';
import type { EditorState } from '../../state/slices';
import { button } from '../kit/button';
import { type Hooked, hooked, make } from '../kit/dom';
import { type UiContext, runCommand } from './context';
import { dismissOnAction } from './notice';
import { createZoom } from './zoom';

interface StatusBarComponent {
    readonly root: HTMLElement;
    /** Where Local recovery's item stands, in a tab whose page the browser owns. */
    readonly recovery: HTMLElement;
    destroy(): void;
}

/** A span a legacy owner writes by its id. */
function written(options: Hooked & { id: string; className?: string }) {
    const span = hooked(make('span', options.className ?? 'status-bar__item'), options.test);
    span.id = options.id;
    span.setAttribute('role', 'status');
    return span;
}
/** A span this bar writes. */
const item = (options: Hooked, className = 'status-bar__item') =>
    hooked(make('span', className), options.test);

const plural = (n: number, word: string) => `${n} ${word}${n === 1 ? '' : 's'}`;
function problemsText({ errors, warnings }: EditorState['session']['problems']) {
    if (!errors && !warnings) return 'No problems';
    return [errors && plural(errors, 'problem'), warnings && plural(warnings, 'warning')]
        .filter(Boolean)
        .join(' · ');
}

// What the tool in force does with the pointer and keys, as its gestures implement them; the
// words between ** are the keys and gestures, set bold.
const HINTS: Record<string, string> = {
    text: '**Click** to place the caret. **Drag** to select. **Double-click** selects a word, **Ctrl+click** a sentence.',
    select: '**Drag** to move. **Arrows** nudge, **Shift** by an eighth of an inch, **Alt** resizes. **Double-click** a frame to type in it.',
    crop: '**Drag** inside to move the picture, an **edge** to crop, a **corner** to scale. **Escape** cancels.',
};
const DRAW_HINT = '**Drag** on a page to draw.';
// An object in text chosen with the Text tool (EDITOR_APP "Objects in text"): its handle's
// gestures and keys (in_text_keys.ts).
const IN_TEXT_HINTS = {
    line: '**Drag** to move it to another place in the text. **Delete** removes it, **Escape** goes back to the text.',
    free: '**Drag** to move it, a **grip** to size it. **Arrows** nudge it, **Alt+arrows** size it. **Delete** removes it, **Escape** goes back to the text.',
};

/** The object in text chosen: whether it stands free or in its text ('' none chosen). */
function chosenInText({ selection: { subject }, model }: EditorState): '' | 'free' | 'line' {
    if (subject.kind !== 'in-text') return '';
    const o = model.textObjects?.objects.find((t) => `${t.story} ${t.figure}` === subject.key);
    return o?.free ? 'free' : 'line';
}

/** The tool's hint, shown for the tool in force; with the Text tool, for the object in text
 * chosen while one is. */
function toolHint(ui: UiContext) {
    const hint = item({ test: 'status.hint' }, 'status-bar__item status-bar__hint');
    let tool = 'text',
        chosen: '' | 'free' | 'line' = '';
    const show = () => {
        const text = tool === 'text' && chosen ? IN_TEXT_HINTS[chosen] : (HINTS[tool] ?? DRAW_HINT);
        hint.replaceChildren(
            ...text
                .split('**')
                .map((part, k) => (k % 2 ? make('b', '', part) : document.createTextNode(part))),
        );
    };
    show();
    const stops = [
        ui.events.on('tool-shown', (next) => ((tool = next), show())),
        ui.store.watch(chosenInText, (next) => ((chosen = next), show())),
    ];
    return { hint, stop: () => stops.forEach((stop) => stop()) };
}
/** The engine's state is shown only when it asks for attention; its text stays for readers. */
const ordinary = (s: EditorState['session']) =>
    s.connection === 'connected' && !s.disconnected && !s.history.truncated;
function sessionText(s: EditorState['session']) {
    if (s.connection === 'unavailable') return 'Connection unavailable';
    if (s.connection === 'connecting' && !s.document) return 'Connecting';
    return (
        (s.disconnected ? 'Disconnected draft — text retained' : 'In-memory document') +
        (s.history.truncated ? ' · Older Undo steps discarded' : '')
    );
}

function engine(ui: UiContext) {
    const root = make('span', 'status-bar__engine');
    const state = item({ test: 'session.state' });
    const activity = item({ test: 'preview.activity' }, 'status-bar__activity');
    const progress = written({
        id: 'preview-progress',
        test: 'preview.progress',
        className: 'status-bar__progress',
    });
    progress.setAttribute('aria-label', 'Updating document');
    progress.hidden = true;
    progress.append(make('span', '', 'Updating'));
    activity.append(progress);
    const actions = item({ test: 'session.actions' }, 'status-bar__actions');
    actions.hidden = true;
    actions.append(
        button({
            label: 'Retry Connection',
            variant: 'quiet',
            test: 'session.reconnect',
            onClick: () => runCommand(ui, 'session.reconnect'),
        }),
        button({
            label: 'Take Over',
            variant: 'quiet',
            test: 'session.takeover',
            onClick: () => runCommand(ui, 'session.takeover'),
        }),
    );
    root.append(state, activity, actions);
    return { root, state, actions };
}

/** The problems light: red with errors, amber with warnings only, green with none. */
function problemsLight(problems: HTMLElement) {
    const light = make('span', 'status-bar__light');
    light.setAttribute('aria-hidden', 'true');
    problems.prepend(light);
    return light;
}
const level = ({ errors, warnings }: EditorState['session']['problems']) =>
    errors ? 'error' : warnings ? 'warning' : 'none';

/** Previous Page, the page, Next Page; shown while there are pages. The keyboard stays put. */
function pageStepper(ui: UiContext, page: HTMLElement) {
    const root = make('span', 'status-bar__page');
    const quiet = { iconOnly: true, variant: 'quiet' } as const;
    const previous = button({
        ...quiet,
        label: 'Previous Page',
        icon: 'chevLeft',
        test: 'status.previous-page',
    });
    const next = button({
        ...quiet,
        label: 'Next Page',
        icon: 'chevRight',
        test: 'status.next-page',
    });
    for (const [control, id] of [
        [previous, 'view.previous-page'],
        [next, 'view.next-page'],
    ] as const) {
        control.addEventListener('pointerdown', (event) => event.preventDefault());
        control.addEventListener('click', () => runCommand(ui, id));
    }
    root.append(previous, page, next);
    return root;
}

/** The pages' state, for readers: the stale banner over the canvas shows it when it matters. */
const pagesState = () =>
    written({
        id: 'preview-state',
        test: 'preview.state',
        className: 'status-bar__item status-bar__unseen',
    });

/** Fit Page beside the zoom; the keyboard stays where it was. */
function fitPageButton(ui: UiContext) {
    const fit = button({
        label: 'Fit page',
        icon: 'fit',
        iconOnly: true,
        variant: 'quiet',
        test: 'view.fit-page',
        onClick: () => runCommand(ui, 'view.fit-page'),
    });
    fit.addEventListener('pointerdown', (event) => event.preventDefault());
    return fit;
}

export function createStatusBar(ui: UiContext): StatusBarComponent {
    const root = make('footer', 'status-bar');
    root.setAttribute('role', 'contentinfo');
    const problems = button({
        label: 'Problems',
        variant: 'quiet',
        test: 'problems.toggle',
        onClick: () => runCommand(ui, 'window.problems'),
    });
    problems.classList.add('status-bar__problems');
    const light = problemsLight(problems);
    const page = written({ id: 'page-state', test: 'status.page' });
    const position = written({ id: 'source-position', test: 'status.source-position' });
    position.textContent = 'Ln 1, Col 1';
    const composition = written({ id: 'composition-view', test: 'typography.view' });
    const capacity = written({ id: 'capacity-status', test: 'status.capacity' });
    // The one message line: a confirmation here, a refusal beside its place (shell/notice.ts).
    const notice = written({
        id: 'notice',
        test: 'status.notice',
        className: 'status-bar__item status-bar__notice',
    });
    notice.hidden = true;
    dismissOnAction(notice);
    const fill = make('span', 'status-bar__fill');
    const live = engine(ui);
    const zoom = createZoom(ui);
    const fitPage = fitPageButton(ui);
    const pages = pagesState();
    const tool = toolHint(ui);
    root.append(problems, pageStepper(ui, page), position, composition, capacity, tool.hint);
    root.append(notice, fill, pages);
    const recovery = make('span', 'status-bar__recovery');
    root.append(live.root, recovery, fitPage, zoom.root);
    const text = (element: HTMLElement, value: string) => {
        if (element.textContent !== value) element.textContent = value;
    };
    const label = problems.querySelector('.kit-button__label') as HTMLElement;
    const unwatch = [
        ui.store.watch(
            (s) => s.session,
            (s) => {
                text(label, problemsText(s.problems));
                light.dataset.level = level(s.problems);
                text(live.state, sessionText(s));
                live.state.hidden = ordinary(s);
                live.actions.hidden = s.connection !== 'unavailable';
            },
        ),
        ui.store.watch(
            (s) => s.workspace.sourcePane,
            (open) => (position.hidden = !open),
        ),
        zoom.destroy,
        tool.stop,
    ];
    return { root, recovery, destroy: () => unwatch.forEach((stop) => stop()) };
}

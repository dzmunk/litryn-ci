// The status bar: problems, the page, the caret's place in the source, the
// encoding, then the engine, the zoom and the save state. Each item is a button only where it
// does something. Texts the legacy owners still write while they type or render (page, caret
// position, composition, capacity, progress) are spans they reach by id until the
// store holds them; everything else renders from the store.
import './status_bar.css';
import type { EditorState } from '../../state/slices';
import { button } from '../kit/button';
import { type Hooked, hooked, make } from '../kit/dom';
import { type UiContext, runCommand } from './context';
import { dismissOnAction } from './notice';
import { createZoom } from './zoom';

interface StatusBarComponent {
    readonly root: HTMLElement;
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
    return `Problems${errors ? ` (${errors})` : ''}${warnings ? ` · ${plural(warnings, 'warning')}` : ''}`;
}
function saveText(s: EditorState['session']) {
    if (s.pending) return 'Unsaved changes';
    if (s.saved) return 'Saved';
    return s.exported ? 'Exported copy · no linked file' : 'Unsaved changes';
}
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
    const page = written({ id: 'page-state', test: 'status.page' });
    const position = written({ id: 'source-position', test: 'status.source-position' });
    position.textContent = 'Ln 1, Col 1';
    const encoding = item({ test: 'status.encoding' });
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
    const saved = item({ test: 'status.save-state' });
    saved.setAttribute('role', 'status');
    root.append(problems, page, position, encoding, composition, capacity, notice, fill);
    root.append(live.root, zoom.root, saved);
    const text = (element: HTMLElement, value: string) => {
        if (element.textContent !== value) element.textContent = value;
    };
    const label = problems.querySelector('.kit-button__label') as HTMLElement;
    const unwatch = [
        ui.store.watch(
            (s) => s.session,
            (s) => {
                text(label, problemsText(s.problems));
                text(encoding, s.encoding);
                text(saved, s.document ? saveText(s) : 'Connecting…');
                text(live.state, sessionText(s));
                live.actions.hidden = s.connection !== 'unavailable';
            },
        ),
        zoom.destroy,
    ];
    return { root, destroy: () => unwatch.forEach((stop) => stop()) };
}

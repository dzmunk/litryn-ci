// Local recovery's status bar item and panel: the item says whether copies are kept and when the
// last was ("Recovery copy 17:04"), and opens the panel under the workspace: the choice to keep
// copies in this tab, its state line, and each kept copy with Restore, Download and Discard. Local
// recovery itself is a core service the root hands over as a `RecoveryPort`.
import './recovery_panel.css';
import { fault, say, shown } from '../../messages/say';
import { button } from '../kit/button';
import { make, uid } from '../kit/dom';

/** One kept copy as the panel lists it. */
export interface RecoveryRow {
    readonly id: string;
    readonly label: string;
    readonly restorable: boolean;
    readonly downloadable: boolean;
}

/** What the panel asks of local recovery. */
interface RecoveryPort<Row extends RecoveryRow> {
    readonly enabled: boolean;
    enable(on: boolean): void;
    retry(): void;
    copies(): Promise<Row[]>;
    restore(copy: Row): Promise<void>;
    download(copy: Row): void;
    discard(copy: Row): Promise<void>;
}

/** A kept copy's row: its label, then Restore, Download and Discard. */
function row<Row extends RecoveryRow>(
    recovery: RecoveryPort<Row>,
    copy: Row,
    report: (text: string) => void,
) {
    const element = make('div', 'recovery-panel__record');
    element.dataset.recoveryId = copy.id;
    element.append(make('span', 'recovery-panel__label', copy.label));
    const action = (name: string, run: () => Promise<void>, disabled: boolean) => {
        const b = button({ label: name, disabled });
        b.addEventListener('click', () => {
            b.disabled = true;
            void run()
                .catch((error) => report(shown(error)))
                .finally(() => (b.disabled = disabled));
        });
        element.append(b);
    };
    action('Restore', () => recovery.restore(copy), !copy.restorable);
    action('Download recovery copy', async () => recovery.download(copy), !copy.downloadable);
    action('Discard', () => recovery.discard(copy), false);
    return element;
}

/** The status bar's item: off, on, or the time of the last copy kept; it opens `panel`. */
function recoveryItem(panel: HTMLElement) {
    const item = button({ label: 'Recovery off', variant: 'quiet', test: 'recovery.item' });
    panel.id = uid('recovery');
    item.setAttribute('aria-controls', panel.id);
    item.setAttribute('aria-expanded', 'false');
    item.addEventListener('click', () => {
        panel.hidden = !panel.hidden;
        item.setAttribute('aria-expanded', String(!panel.hidden));
    });
    const label = item.querySelector('.kit-button__label') as HTMLElement;
    let kept: Date | null = null;
    return {
        item,
        show(on: boolean, status: string) {
            if (status === say('recovery.kept') || status === say('recovery.kept-source'))
                kept = new Date();
            const at = kept?.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
            label.textContent = !on ? 'Recovery off' : at ? `Recovery copy ${at}` : 'Recovery on';
            item.title = status;
        },
    };
}

export function createRecoveryPanel<Row extends RecoveryRow>(recovery: RecoveryPort<Row>) {
    const root = make('section', 'recovery-panel');
    root.dataset.test = 'recovery.panel';
    root.setAttribute('aria-label', 'Local recovery');
    root.hidden = true;
    const state = recoveryItem(root);
    const choice = make('input');
    choice.type = 'checkbox';
    choice.dataset.test = 'recovery.enabled';
    const label = make('label');
    label.append(choice, ' Keep local recovery copies for this tab');
    const status = make('p', 'recovery-panel__status', say('dialogs.recovery-off'));
    status.dataset.test = 'recovery.status';
    status.setAttribute('role', 'status');
    status.setAttribute('aria-live', 'polite');
    const rows = make('div', 'recovery-panel__records');
    rows.dataset.test = 'recovery.records';
    let generation = 0;
    const report = (text: string) => {
        if (status.textContent !== text) status.textContent = text;
        state.show(recovery.enabled, text);
    };
    async function refresh() {
        const asked = ++generation;
        choice.checked = recovery.enabled;
        state.show(recovery.enabled, status.textContent ?? '');
        try {
            const copies = await recovery.copies();
            if (asked !== generation) return;
            rows.replaceChildren(...copies.map((copy) => row(recovery, copy, report)));
            if (!copies.length) rows.textContent = say('dialogs.recovery-none');
        } catch (error) {
            fault(error);
            report(say('dialogs.recovery-unavailable'));
        }
    }
    choice.addEventListener('change', () => recovery.enable(choice.checked));
    const again = button({ label: 'Refresh copies', test: 'recovery.refresh' });
    again.addEventListener('click', () => {
        recovery.retry();
        void refresh();
    });
    root.append(make('p', undefined, say('dialogs.recovery-about')));
    root.append(label, status, again, rows);
    void refresh();
    // `report` shows the service's state line; `refresh` follows its choice and kept copies.
    return { root, item: state.item, report, refresh };
}
export type RecoveryPanel = ReturnType<typeof createRecoveryPanel>;

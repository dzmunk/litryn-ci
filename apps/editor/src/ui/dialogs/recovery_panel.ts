// Local recovery's panel, under the workspace, which its status bar item opens
// (ui/shell/recovery_item.ts) and loads when first opened: the choice to keep copies in this tab,
// its state line, and each kept copy with Restore, Download and Discard. Local recovery itself is
// a core service the root hands over as a `RecoveryPort`.
import recoveryCss from './recovery_panel.css?text';
import { fault, say, shown } from '../../messages/say';
import { adoptSheet } from '../kit/adopt_sheet';
import { button } from '../kit/button';
import { make } from '../kit/dom';

// The panel's stylesheet comes with this part, adopted before the panel is built.
adoptSheet(recoveryCss);

/** One kept copy as the panel lists it. */
export interface RecoveryRow {
    readonly id: string;
    readonly label: string;
    readonly restorable: boolean;
    readonly downloadable: boolean;
}

/** What the panel asks of local recovery. */
export interface RecoveryPort<Row extends RecoveryRow> {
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
    const damaged = say(copy.downloadable ? 'recovery.damaged' : 'recovery.unreadable');
    const action = (label: string, run: () => Promise<void>, can = true) => {
        const b = button({ label, disabled: can ? '' : damaged });
        b.addEventListener('click', () => {
            b.setLoading(true);
            void run()
                .catch((error) => report(shown(error)))
                .finally(() => b.setLoading(false));
        });
        element.append(b);
    };
    action('Restore', () => recovery.restore(copy), copy.restorable);
    action('Download recovery copy', async () => recovery.download(copy), copy.downloadable);
    action('Discard', () => recovery.discard(copy));
    return element;
}

/** The panel; `item` is the status bar's, which says what the panel's state line says. */
export function createRecoveryPanel<Row extends RecoveryRow>(
    recovery: RecoveryPort<Row>,
    item: { show(on: boolean, status: string): void },
) {
    const root = make('section', 'recovery-panel');
    root.dataset.test = 'recovery.panel';
    root.setAttribute('aria-label', 'Local recovery');
    root.hidden = true;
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
        item.show(recovery.enabled, text);
    };
    async function refresh() {
        const asked = ++generation;
        choice.checked = recovery.enabled;
        item.show(recovery.enabled, status.textContent ?? '');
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
    return { root, report, refresh };
}
export type RecoveryPanel = ReturnType<typeof createRecoveryPanel>;

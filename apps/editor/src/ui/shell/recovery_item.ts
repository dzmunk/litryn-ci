// Local recovery's status bar item, in a tab whose page the browser owns: it says whether copies
// are kept and when the last was ("Recovery copy 17:04"), and opens the panel, which loads when
// first opened (ui/dialogs/recovery_panel.ts).
import { say } from '../../messages/say';
import type { RecoveryPanel, RecoveryPort, RecoveryRow } from '../dialogs/recovery_panel';
import { button } from '../kit/button';
import { uid } from '../kit/dom';
import { tooltip } from '../kit/tooltip';
import { heldPart, loadPart } from '../../state/code_parts';

/** Puts the item in `bar`; the panel takes `slot`'s place when first opened. */
export function mountRecoveryItem<Row extends RecoveryRow>(
    recovery: RecoveryPort<Row>,
    slot: HTMLElement,
    bar: HTMLElement,
) {
    const item = button({ label: 'Recovery off', variant: 'quiet', test: 'recovery.item' });
    item.setAttribute('aria-expanded', 'false');
    const label = item.querySelector('.kit-button__label') as HTMLElement;
    let kept: Date | null = null;
    let said = '';
    const state = {
        show(on: boolean, status: string) {
            if (status === say('recovery.kept') || status === say('recovery.kept-source'))
                kept = new Date();
            const at = kept?.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
            label.textContent = !on ? 'Recovery off' : at ? `Recovery copy ${at}` : 'Recovery on';
            tooltip(item, status);
        },
    };
    let panel: RecoveryPanel | null = null;
    const part = () => loadPart(() => import('../dialogs/recovery_panel'));
    const load = heldPart(() =>
        part().then(({ createRecoveryPanel }) => {
            panel = createRecoveryPanel(recovery, state);
            panel.root.id = uid('recovery');
            slot.replaceWith(panel.root);
            item.setAttribute('aria-controls', panel.root.id);
            if (said) panel.report(said);
            return panel;
        }),
    );
    item.addEventListener('click', () => {
        void load().then(({ root }) => {
            root.hidden = !root.hidden;
            item.setAttribute('aria-expanded', String(!root.hidden));
        });
    });
    bar.append(item);
    return {
        /** The service's state line. */
        report(text: string) {
            said = text;
            state.show(recovery.enabled, text);
            panel?.report(text);
        },
        /** The choice or the kept copies changed. */
        changed() {
            state.show(recovery.enabled, said);
            void panel?.refresh();
        },
    };
}
